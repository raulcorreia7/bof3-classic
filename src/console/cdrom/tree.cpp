#include "base/fs.h"
#include "base/log.h"
#include "console/cdrom/bcd.h"
#include "console/cdrom/disc.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

namespace psx
{
namespace
{

struct TreeFile
{
    std::string path;
    std::uint32_t lba = 0;
    std::uint32_t size = 0;
};

std::uint32_t SectorUnit(const TreeFile& file) noexcept
{
    return (file.path.ends_with(".STR") && file.size % xa_sector_size == 0U) ? xa_sector_size
                                                                             : sector_size;
}

std::uint32_t SectorCount(const TreeFile& file) noexcept
{
    const std::uint32_t unit = SectorUnit(file);
    return std::max<std::uint32_t>(1U, (file.size + unit - 1U) / unit);
}

bool IsDiscContentPath(std::string_view path)
{
    const auto slashes = static_cast<std::size_t>(std::ranges::count(path, '/'));
    if (path.starts_with("BIN/") && slashes == 2)
    {
        return path.ends_with(".EMI") || path.ends_with(".STR") || path.ends_with(".XA");
    }
    if (path.starts_with("LOGO/") && slashes == 1)
    {
        return path.ends_with(".STR") || path.ends_with(".EXE");
    }
    return false;
}

std::pair<std::string_view, std::string_view> SplitDirAndName(std::string_view path)
{
    const std::size_t slash = path.rfind('/');
    return slash == std::string_view::npos
               ? std::pair<std::string_view, std::string_view>{{}, path}
               : std::pair{path.substr(0, slash), path.substr(slash + 1)};
}

std::uint32_t FileSize(const std::filesystem::path& path)
{
    std::error_code ec;
    const auto bytes = std::filesystem::file_size(path, ec);
    return ec ? 0U : static_cast<std::uint32_t>(bytes);
}

struct IndexedFile
{
    std::filesystem::path disk_path;
    std::uint32_t size = 0;
};

using FileIndex = std::map<std::string, IndexedFile, std::less<>>;

FileIndex IndexFiles(const std::filesystem::path& root)
{
    FileIndex index;
    std::error_code ec;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root, ec))
    {
        if (entry.is_regular_file(ec))
        {
            const std::string relative = entry.path().lexically_relative(root).generic_string();
            index.emplace(NormalizeDiscPath(relative),
                          IndexedFile{.disk_path = entry.path(), .size = FileSize(entry.path())});
        }
    }
    return index;
}

std::vector<std::string> CollectSubfiles(const FileIndex& index)
{
    std::vector<std::string> subfiles;
    for (const auto& [path, _] : index)
    {
        if (IsDiscContentPath(path))
        {
            subfiles.push_back(path);
        }
    }
    if (subfiles.empty())
    {
        for (const auto& [path, _] : index)
        {
            if (path.find('/') != std::string::npos)
            {
                subfiles.push_back(path);
            }
        }
    }
    std::ranges::sort(subfiles, [](const std::string& a, const std::string& b)
                      { return SplitDirAndName(a) < SplitDirAndName(b); });
    return subfiles;
}

class FileDisc final : public DiscSource
{
public:
    FileDisc(const std::filesystem::path& root, std::string_view boot_exe)
        : index_(IndexFiles(root)), boot_exe_(NormalizeDiscPath(boot_exe))
    {
        std::uint32_t next_lba = 0;
        files_.reserve(index_.size());
        for (const auto& [path, info] : index_)
        {
            TreeFile entry{.path = path, .lba = next_lba, .size = info.size};
            next_lba += SectorCount(entry);
            files_.push_back(std::move(entry));
        }
        RebuildPathIndex();
    }

    void BindSlotLbas(std::span<const std::uint32_t> slot_lbas) override
    {
        if (slot_lbas.empty())
        {
            return;
        }
        if (slot_lbas.size() < 2)
        {
            core::Log::Warn(
                "disc", "extracted tree slot table has {} entry (need at least 2 for root files)",
                slot_lbas.size());
            return;
        }
        const std::vector<std::string> subfiles = CollectSubfiles(index_);
        const std::size_t sub_slots = slot_lbas.size() - 2;
        const std::size_t sub_limit = std::min(subfiles.size(), sub_slots);
        if (subfiles.size() != sub_slots)
        {
            core::Log::Warn("disc",
                            "extracted tree has {} subfiles for {} slot LBAs; binding the first {}",
                            subfiles.size(), sub_slots, sub_limit);
        }
        std::vector<TreeFile> bound;
        bound.reserve(sub_limit + 2);
        for (std::size_t i = 0; i < sub_limit; ++i)
        {
            bound.push_back(
                {.path = subfiles[i], .lba = slot_lbas[i], .size = index_.at(subfiles[i]).size});
        }
        BindRoot(bound, index_, "SYSTEM.CNF", slot_lbas[slot_lbas.size() - 2]);
        if (!boot_exe_.empty())
        {
            BindRoot(bound, index_, boot_exe_, slot_lbas[slot_lbas.size() - 1]);
        }
        std::ranges::sort(bound, {}, &TreeFile::lba);
        files_ = std::move(bound);
        RebuildPathIndex();
    }

    std::optional<DiscFile> Find(std::string_view path) override
    {
        const auto it = path_to_file_.find(NormalizeDiscPath(path));
        if (it == path_to_file_.end())
        {
            return std::nullopt;
        }
        const TreeFile& file = files_[it->second];
        const std::uint32_t size = SectorUnit(file) == xa_sector_size
                                       ? (file.size / xa_sector_size * sector_size)
                                       : file.size;
        return DiscFile{.lba = file.lba, .size = size};
    }

    std::span<const std::uint8_t>
    SectorView(std::uint32_t lba, std::span<std::uint8_t, raw_sector_size> scratch) override
    {
        const auto next = std::ranges::upper_bound(files_, lba, {}, &TreeFile::lba);
        if (next == files_.begin())
        {
            return {};
        }
        const TreeFile& file = *std::prev(next);
        const std::uint32_t unit = SectorUnit(file);
        const std::uint64_t offset = static_cast<std::uint64_t>(lba - file.lba) * unit;
        if (offset >= file.size)
        {
            return {};
        }
        std::array<std::uint8_t, xa_sector_size> payload{};
        const auto want =
            static_cast<std::size_t>(std::min<std::uint64_t>(file.size - offset, unit));
        const std::size_t got = ReadAt(file.path, offset, std::span(payload).first(want));
        if (got == 0U)
        {
            return {};
        }
        ComposeSector(lba, std::span<const std::uint8_t>(payload.data(), got), scratch.data());
        return scratch;
    }

    [[nodiscard]] std::uint32_t TotalSectors() const override
    {
        std::uint32_t end_lba = 0U;
        for (const TreeFile& file : files_)
        {
            end_lba = std::max(end_lba, file.lba + SectorCount(file));
        }
        return end_lba;
    }

private:
    std::size_t ReadAt(std::string_view path, std::uint64_t offset, std::span<std::uint8_t> out)
    {
        if (cached_path_ != path || !cached_file_)
        {
            const auto found = index_.find(path);
            if (found == index_.end())
            {
                return 0U;
            }
            cached_file_ = core::OpenFile(found->second.disk_path, "rb");
            if (!cached_file_)
            {
                cached_path_.clear();
                return 0U;
            }
            cached_path_ = path;
        }
        if (!core::SeekFile(cached_file_.get(), static_cast<std::int64_t>(offset)))
        {
            return 0U;
        }
        return std::fread(out.data(), 1U, out.size(), cached_file_.get());
    }

    static void BindRoot(std::vector<TreeFile>& bound, const FileIndex& index,
                         std::string_view path, std::uint32_t lba)
    {
        if (const auto found = index.find(path); found != index.end())
        {
            bound.push_back({.path = std::string(path), .lba = lba, .size = found->second.size});
        }
    }

    void RebuildPathIndex()
    {
        path_to_file_.clear();
        path_to_file_.reserve(files_.size());
        for (std::size_t i = 0; i < files_.size(); ++i)
        {
            path_to_file_.emplace(files_[i].path, i);
        }
    }

    FileIndex index_;
    std::string cached_path_;
    core::UniqueFile cached_file_;
    std::string boot_exe_;
    std::vector<TreeFile> files_;
    std::unordered_map<std::string, std::size_t> path_to_file_;
};

}

bool HoldsExtractedDisc(const std::filesystem::path& folder, std::string_view boot_exe)
{
    const std::string want_exe = NormalizeDiscPath(boot_exe);
    if (want_exe.empty())
    {
        return false;
    }
    bool has_cnf = false;
    bool has_exe = false;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(folder, ec))
    {
        const std::string name = NormalizeDiscPath(entry.path().filename().string());
        has_cnf = has_cnf || name == "SYSTEM.CNF";
        has_exe = has_exe || name == want_exe;
    }
    return has_cnf && has_exe;
}

std::unique_ptr<DiscSource> OpenExtractedTree(const std::filesystem::path& root,
                                              std::string_view boot_exe)
{
    return std::make_unique<FileDisc>(root, boot_exe);
}

void ComposeSector(std::uint32_t lba, std::span<const std::uint8_t> payload, std::uint8_t* raw)
{
    constexpr std::array<std::uint8_t, 12> sync = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                                                   0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
    std::memset(raw, 0, raw_sector_size);
    std::memcpy(raw, sync.data(), sync.size());
    WriteMsf(lba, raw + 12U);
    raw[15U] = mode2;
    if (payload.size() == xa_sector_size)
    {
        std::memcpy(raw + xa_file_offset, payload.data(), xa_sector_size);
        return;
    }
    constexpr std::array<std::uint8_t, 8> subheader = {0, 0, 0x08, 0, 0, 0, 0x08, 0};
    std::memcpy(raw + xa_file_offset, subheader.data(), subheader.size());
    std::memcpy(raw + xa_user_offset, payload.data(),
                std::min<std::size_t>(payload.size(), sector_size));
}

}
