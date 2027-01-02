#include "base/endian.h"
#include "base/fs.h"
#include "base/strings.h"
#include "console/cdrom/bcd.h"
#include "console/cdrom/disc.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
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
constexpr std::uint32_t volume_descriptor_lba = 16;
constexpr std::uint32_t record_name = 33;
constexpr std::size_t iso_name_buffer_bytes = 256U;

using RawSector = std::array<std::uint8_t, raw_sector_size>;

std::optional<DiscFile> RecordExtent(const std::uint8_t* record,
                                     std::uint32_t total_sectors) noexcept
{
    const DiscFile file{.lba = core::ReadLe32(record + 2U), .size = core::ReadLe32(record + 10U)};
    if (file.lba >= total_sectors ||
        file.size > std::uint64_t{total_sectors - file.lba} * sector_size)
    {
        return std::nullopt;
    }
    return file;
}

bool ValidRecord(const std::uint8_t* record, std::uint32_t remaining)
{
    const auto length = record[0];
    return length <= remaining && length > record_name && record[32U] <= length - record_name;
}

std::string_view RecordNameInto(const std::uint8_t* record,
                                std::array<char, iso_name_buffer_bytes>& buf) noexcept
{
    const std::string_view raw(reinterpret_cast<const char*>(record + record_name), record[32U]);
    return {buf.data(), NormalizeDiscPathInto(raw, buf.data(), buf.size())};
}

class CueImage final : public DiscSource
{
public:
    CueImage(core::UniqueFile track, std::uint32_t total_sectors, bool cooked_iso)
        : track_(std::move(track)), total_sectors_(total_sectors), cooked_iso_(cooked_iso)
    {
    }

    bool Initialize()
    {
        constexpr std::array<std::uint8_t, 7> primary_descriptor = {1, 'C', 'D', '0', '0', '1', 1};
        RawSector scratch{};
        const auto raw = SectorView(volume_descriptor_lba, scratch);
        if (raw.empty() || (!cooked_iso_ && raw[15U] != mode2) ||
            std::memcmp(raw.data() + xa_user_offset, primary_descriptor.data(),
                        primary_descriptor.size()) != 0)
        {
            return false;
        }
        const auto* root = raw.data() + xa_user_offset + 156U;
        root_dir_ = RecordExtent(root, total_sectors_);
        return ValidRecord(root, sector_size - 156U) && root_dir_ && root_dir_->size != 0U;
    }

    std::optional<DiscFile> Find(std::string_view path) override
    {
        const std::string key = NormalizeDiscPath(path);
        if (const auto cached = find_cache_.find(key); cached != find_cache_.end())
        {
            return cached->second;
        }
        std::optional<DiscFile> at = root_dir_;
        std::string_view rest = key;
        while (at && !rest.empty())
        {
            const std::size_t slash = rest.find('/');
            at = FindInDirectory(*at, rest.substr(0, slash));
            rest = slash == std::string_view::npos ? std::string_view{} : rest.substr(slash + 1U);
        }
        if (find_cache_.size() < 64U)
        {
            find_cache_.emplace(key, at);
        }
        return at;
    }

    std::span<const std::uint8_t>
    SectorView(std::uint32_t lba, std::span<std::uint8_t, raw_sector_size> scratch) override
    {
        if (lba >= total_sectors_)
        {
            return {};
        }
        if (!cooked_iso_)
        {
            return ReadRange(lba, raw_sector_size, scratch.data());
        }
        std::array<std::uint8_t, sector_size> payload{};
        const auto view = ReadRange(lba, sector_size, payload.data());
        if (view.empty())
        {
            return {};
        }
        ComposeSector(lba, view, scratch.data());
        return scratch;
    }

    [[nodiscard]] std::uint32_t TotalSectors() const override { return total_sectors_; }

private:
    std::span<const std::uint8_t> ReadRange(std::uint32_t lba, std::size_t unit, std::uint8_t* dst)
    {
        const std::int64_t offset =
            static_cast<std::int64_t>(lba) * static_cast<std::int64_t>(unit);
        if (!core::SeekFile(track_.get(), offset) || std::fread(dst, unit, 1U, track_.get()) != 1U)
        {
            return {};
        }
        return {dst, unit};
    }

    std::optional<DiscFile> FindInDirectory(const DiscFile& directory, std::string_view name)
    {
        RawSector scratch{};
        std::array<char, iso_name_buffer_bytes> name_buf{};
        auto remaining = directory.size;
        for (auto lba = directory.lba; remaining != 0U; ++lba)
        {
            const auto raw = SectorView(lba, scratch);
            if (raw.empty())
            {
                return std::nullopt;
            }
            const auto bytes = std::min(remaining, sector_size);
            remaining -= bytes;
            const std::uint8_t* records = raw.data() + xa_user_offset;
            for (std::uint32_t pos = 0; pos < bytes && records[pos] != 0; pos += records[pos])
            {
                if (!ValidRecord(records + pos, bytes - pos))
                {
                    return std::nullopt;
                }
                if (RecordNameInto(records + pos, name_buf) == name)
                {
                    return RecordExtent(records + pos, total_sectors_);
                }
            }
        }
        return std::nullopt;
    }

    core::UniqueFile track_;
    std::uint32_t total_sectors_ = 0;
    bool cooked_iso_ = false;
    std::optional<DiscFile> root_dir_;
    std::unordered_map<std::string, std::optional<DiscFile>> find_cache_;
};

std::optional<std::filesystem::path> FirstTrackFile(const std::filesystem::path& cue)
{
    const auto bytes = core::ReadFileBytes(cue);
    if (!bytes)
    {
        return std::nullopt;
    }
    const auto refs =
        ParseCueFileRefs({reinterpret_cast<const char*>(bytes->data()), bytes->size()});
    if (refs.empty())
    {
        return std::nullopt;
    }
    return cue.parent_path() / refs.front();
}

std::unique_ptr<DiscSource> OpenTrackWithSectorSize(const std::filesystem::path& bin,
                                                    std::uint64_t bytes, std::uint32_t sector_size,
                                                    bool cooked_iso)
{
    const auto sectors = bytes / sector_size;
    if (bytes % sector_size != 0U || sectors <= volume_descriptor_lba ||
        sectors > std::numeric_limits<std::uint32_t>::max())
    {
        return nullptr;
    }
    core::UniqueFile track = core::OpenFile(bin, "rb");
    if (!track)
    {
        return nullptr;
    }
    auto disc = std::make_unique<CueImage>(std::move(track), static_cast<std::uint32_t>(sectors),
                                           cooked_iso);
    return disc->Initialize() ? std::move(disc) : nullptr;
}

std::unique_ptr<DiscSource> OpenTrack(const std::filesystem::path& bin, bool allow_cooked_iso)
{
    std::error_code ec;
    const auto bytes = std::filesystem::file_size(bin, ec);
    if (ec)
    {
        return nullptr;
    }
    if (auto raw = OpenTrackWithSectorSize(bin, bytes, raw_sector_size, false))
    {
        return raw;
    }
    return allow_cooked_iso ? OpenTrackWithSectorSize(bin, bytes, sector_size, true) : nullptr;
}

std::string_view ParseCueFileLine(std::string_view line) noexcept
{
    if (line.size() < 5U || !core::StartsWithIgnoreCaseAscii(line, "FILE") ||
        (line[4] != ' ' && line[4] != '\t'))
    {
        return {};
    }
    const std::string_view rest = core::TrimAscii(line.substr(4U));
    if (rest.starts_with('"'))
    {
        const std::size_t close = rest.find('"', 1U);
        return (close == std::string_view::npos || close <= 1U) ? std::string_view{}
                                                                : rest.substr(1U, close - 1U);
    }
    const std::size_t sp = rest.find_first_of(" \t");
    return sp == std::string_view::npos ? rest : rest.substr(0U, sp);
}

}

std::vector<std::string_view> ParseCueFileRefs(std::string_view text)
{
    if (text.starts_with("\xEF\xBB\xBF"))
    {
        text.remove_prefix(3U);
    }
    std::vector<std::string_view> refs;
    for (const std::string_view line : core::SplitTrimmed(text, '\n'))
    {
        if (const std::string_view ref = ParseCueFileLine(line); !ref.empty())
        {
            refs.push_back(ref);
        }
    }
    return refs;
}

std::unique_ptr<DiscSource> OpenCueImage(const std::filesystem::path& cue)
{
    const auto bin = FirstTrackFile(cue);
    return bin ? OpenTrack(*bin, false) : nullptr;
}

std::unique_ptr<DiscSource> OpenBinImage(const std::filesystem::path& bin)
{
    return OpenTrack(bin, true);
}

}
