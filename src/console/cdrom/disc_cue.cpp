#include "base/endian.h"
#include "base/fs.h"
#include "base/raii.h"
#include "base/strings.h"
#include "console/cdrom/disc.h"

#include <algorithm>
#include <array>
#include <cctype>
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

namespace psx
{
namespace
{
constexpr std::uint32_t kVolumeDescriptorLba = 16;
constexpr std::uint32_t kModeOffset = 15;
constexpr std::uint8_t kCueMode2 = 2;
constexpr std::uint32_t kCueDataOffset = 24;
constexpr std::array<std::uint8_t, 7> kPrimaryDescriptor = {1, 'C', 'D', '0', '0', '1', 1};
constexpr std::uint32_t kRootRecordOffset = 156;

constexpr std::uint32_t kRecordLba = 2;
constexpr std::uint32_t kRecordSize = 10;
constexpr std::uint32_t kRecordNameLength = 32;
constexpr std::uint32_t kRecordName = 33;
constexpr std::string_view kFilePrefix = "FILE ";
constexpr std::size_t kMaxFindCacheEntries = 64U;
constexpr std::size_t kIsoNameBufferBytes = 256U;

using File = core::UniqueFile;
using RawSector = std::array<std::uint8_t, kRawSectorSize>;

std::optional<DiscFile> RecordExtent(const std::uint8_t* record,
                                     std::uint32_t total_sectors) noexcept
{
    const DiscFile file{.lba = core::ReadLe32(record + kRecordLba),
                        .size = core::ReadLe32(record + kRecordSize)};
    if (file.lba >= total_sectors ||
        file.size > std::uint64_t{total_sectors - file.lba} * kSectorSize)
    {
        return std::nullopt;
    }
    return file;
}

bool ValidRecord(const std::uint8_t* record, std::uint32_t remaining)
{
    const auto length = record[0];
    return length <= remaining && length > kRecordName &&
           record[kRecordNameLength] <= length - kRecordName;
}

std::string_view RecordNameInto(const std::uint8_t* record,
                                std::array<char, kIsoNameBufferBytes>& buf) noexcept
{
    std::string_view path(reinterpret_cast<const char*>(record + kRecordName),
                          record[kRecordNameLength]);
    if (const std::size_t version = path.find(';'); version != std::string_view::npos)
    {
        path = path.substr(0, version);
    }
    while (!path.empty() && (path.front() == '/' || path.front() == '\\'))
    {
        path.remove_prefix(1U);
    }
    const std::size_t len = std::min(path.size(), buf.size());
    for (std::size_t i = 0; i < len; ++i)
    {
        const char c = path[i];
        buf[i] = c == '\\' ? '/' : static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return {buf.data(), len};
}

class CCueImage final : public IDiscSource
{
public:
    CCueImage(std::filesystem::path image, core::MappedFile mapped, File track,
              std::uint32_t total_sectors, bool cooked_iso)
        : m_image(std::move(image)), m_mapped(std::move(mapped)), m_track(std::move(track)),
          m_total_sectors(total_sectors), m_cooked_iso(cooked_iso)
    {
    }

    bool Initialize()
    {
        RawSector scratch{};
        const auto raw = SectorView(kVolumeDescriptorLba, scratch);
        if (raw.empty() || (!m_cooked_iso && raw[kModeOffset] != kCueMode2) ||
            std::memcmp(raw.data() + kCueDataOffset, kPrimaryDescriptor.data(),
                        kPrimaryDescriptor.size()) != 0)
        {
            return false;
        }
        const auto* root = raw.data() + kCueDataOffset + kRootRecordOffset;
        m_root_dir = RecordExtent(root, m_total_sectors);
        return ValidRecord(root, kSectorSize - kRootRecordOffset) && m_root_dir &&
               m_root_dir->size != 0U;
    }

    std::optional<DiscFile> Find(std::string_view path) override
    {
        const std::string key = NormalizeDiscPath(path);
        if (const auto cached = m_find_cache.find(key); cached != m_find_cache.end())
        {
            return cached->second;
        }

        std::optional<DiscFile> at = m_root_dir;
        std::string_view rest = key;
        while (at && !rest.empty())
        {
            const std::size_t slash = rest.find('/');
            at = FindInDirectory(*at, rest.substr(0, slash));
            rest = slash == std::string_view::npos ? std::string_view{} : rest.substr(slash + 1U);
        }
        if (m_find_cache.size() < kMaxFindCacheEntries)
        {
            m_find_cache.emplace(key, at);
        }
        return at;
    }

    std::span<const std::uint8_t>
    SectorView(std::uint32_t lba, std::span<std::uint8_t, kRawSectorSize> scratch) override
    {
        if (lba >= m_total_sectors)
        {
            return {};
        }
        if (m_cooked_iso)
        {
            std::array<std::uint8_t, kSectorSize> payload{};
            std::span<const std::uint8_t> view;
            if (m_mapped.IsOpen())
            {
                const std::size_t offset =
                    static_cast<std::size_t>(lba) * static_cast<std::size_t>(kSectorSize);
                view = {m_mapped.Data() + offset, kSectorSize};
            }
            else
            {
                const std::int64_t offset =
                    static_cast<std::int64_t>(lba) * static_cast<std::int64_t>(kSectorSize);
                if (!core::SeekFile(m_track.get(), offset) ||
                    std::fread(payload.data(), kSectorSize, 1U, m_track.get()) != 1U)
                {
                    return {};
                }
                view = payload;
            }
            ComposeSector(lba, view, scratch.data());
            return scratch;
        }
        if (m_mapped.IsOpen())
        {
            const std::size_t offset =
                static_cast<std::size_t>(lba) * static_cast<std::size_t>(kRawSectorSize);
            return {m_mapped.Data() + offset, kRawSectorSize};
        }
        const std::int64_t offset =
            static_cast<std::int64_t>(lba) * static_cast<std::int64_t>(kRawSectorSize);
        if (!core::SeekFile(m_track.get(), offset))
        {
            return {};
        }
        if (std::fread(scratch.data(), kRawSectorSize, 1U, m_track.get()) != 1U)
        {
            return {};
        }
        return scratch;
    }

    bool ReadSector(std::uint32_t lba, std::uint8_t* raw) override
    {
        if (raw == nullptr)
        {
            return false;
        }
        const std::span<std::uint8_t, kRawSectorSize> out(raw, kRawSectorSize);
        const std::span<const std::uint8_t> view = SectorView(lba, out);
        if (view.empty())
        {
            return false;
        }
        if (view.data() != raw)
        {
            std::memcpy(raw, view.data(), kRawSectorSize);
        }
        return true;
    }

    [[nodiscard]] std::filesystem::path Cue() const override { return m_image; }

    [[nodiscard]] std::uint32_t TotalSectors() const override { return m_total_sectors; }

    [[nodiscard]] std::string Describe() const override { return "disc image " + m_image.string(); }

private:
    std::optional<DiscFile> FindInDirectory(const DiscFile& directory, std::string_view name)
    {
        RawSector scratch{};
        std::array<char, kIsoNameBufferBytes> name_buf{};
        auto remaining = directory.size;
        for (auto lba = directory.lba; remaining != 0U; ++lba)
        {
            const auto raw = SectorView(lba, scratch);
            if (raw.empty())
            {
                return std::nullopt;
            }

            const auto bytes = std::min(remaining, kSectorSize);
            remaining -= bytes;
            const std::uint8_t* records = raw.data() + kCueDataOffset;
            for (std::uint32_t pos = 0; pos < bytes && records[pos] != 0; pos += records[pos])
            {
                if (!ValidRecord(records + pos, bytes - pos))
                {
                    return std::nullopt;
                }
                if (RecordNameInto(records + pos, name_buf) == name)
                {
                    return RecordExtent(records + pos, m_total_sectors);
                }
            }
        }
        return std::nullopt;
    }

    std::filesystem::path m_image;
    core::MappedFile m_mapped;
    File m_track;
    std::uint32_t m_total_sectors = 0;
    bool m_cooked_iso = false;
    std::optional<DiscFile> m_root_dir;
    std::unordered_map<std::string, std::optional<DiscFile>> m_find_cache;
};

std::optional<std::filesystem::path> FirstTrackFile(const std::filesystem::path& cue)
{
    const auto bytes = core::ReadFileBytes(cue);
    if (!bytes)
    {
        return std::nullopt;
    }
    const std::string text(bytes->begin(), bytes->end());
    for (const std::string_view line : core::SplitTrimmed(text, '\n'))
    {
        if (!core::StartsWithIgnoreCaseAscii(line, kFilePrefix))
        {
            continue;
        }
        const std::size_t open = line.find('"');
        const std::size_t close =
            open == std::string_view::npos ? std::string_view::npos : line.find('"', open + 1);
        if (close == std::string_view::npos)
        {
            return std::nullopt;
        }
        return cue.parent_path() / std::string(line.substr(open + 1, close - open - 1));
    }
    return std::nullopt;
}

std::unique_ptr<IDiscSource> OpenTrackWithSectorSize(const std::filesystem::path& image,
                                                     const std::filesystem::path& bin,
                                                     std::uint64_t bytes, std::uint32_t sector_size,
                                                     bool cooked_iso)
{
    const auto sectors = bytes / sector_size;
    if (bytes % sector_size != 0U || sectors <= kVolumeDescriptorLba ||
        sectors > std::numeric_limits<std::uint32_t>::max())
    {
        return nullptr;
    }

    core::MappedFile mapped = core::MappedFile::Open(bin, true);
    File track;
    if (mapped.IsOpen() && mapped.Size() != bytes)
    {
        return nullptr;
    }
    if (!mapped.IsOpen())
    {
        track = core::OpenFile(bin, "rb");
        if (!track)
        {
            return nullptr;
        }
    }
    auto disc = std::make_unique<CCueImage>(image, std::move(mapped), std::move(track),
                                            static_cast<std::uint32_t>(sectors), cooked_iso);
    if (!disc->Initialize())
    {
        return nullptr;
    }
    return disc;
}

std::unique_ptr<IDiscSource> OpenTrack(const std::filesystem::path& image,
                                       const std::filesystem::path& bin, bool allow_cooked_iso)
{
    std::error_code ec;
    const auto bytes = std::filesystem::file_size(bin, ec);
    if (ec)
    {
        return nullptr;
    }
    if (auto raw = OpenTrackWithSectorSize(image, bin, bytes, kRawSectorSize, false))
    {
        return raw;
    }
    if (allow_cooked_iso)
    {
        return OpenTrackWithSectorSize(image, bin, bytes, kSectorSize, true);
    }
    return nullptr;
}

}

std::unique_ptr<IDiscSource> OpenCueImage(const std::filesystem::path& cue)
{
    const auto bin = FirstTrackFile(cue);
    return bin ? OpenTrack(cue, *bin, false) : nullptr;
}

std::unique_ptr<IDiscSource> OpenBinImage(const std::filesystem::path& bin)
{
    return OpenTrack(bin, bin, true);
}

}
