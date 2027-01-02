#pragma once

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace psx
{
inline constexpr std::uint32_t raw_sector_size = 2352;
inline constexpr std::uint32_t sector_size = 2048;
inline constexpr std::uint32_t xa_sector_size = 2336;

struct DiscFile
{
    std::uint32_t lba;
    std::uint32_t size;
};

class DiscSource
{
public:
    DiscSource() = default;
    DiscSource(const DiscSource&) = delete;
    DiscSource& operator=(const DiscSource&) = delete;
    virtual ~DiscSource() = default;

    virtual std::optional<DiscFile> Find(std::string_view path) = 0;

    virtual std::span<const std::uint8_t>
    SectorView(std::uint32_t lba, std::span<std::uint8_t, raw_sector_size> scratch) = 0;

    virtual bool ReadSector(std::uint32_t lba, std::uint8_t* raw)
    {
        if (raw == nullptr)
        {
            return false;
        }
        const auto view =
            SectorView(lba, std::span<std::uint8_t, raw_sector_size>(raw, raw_sector_size));
        if (view.size() < raw_sector_size)
        {
            return false;
        }
        if (view.data() != raw)
        {
            std::memcpy(raw, view.data(), raw_sector_size);
        }
        return true;
    }

    virtual void BindSlotLbas(std::span<const std::uint32_t>) {}

    [[nodiscard]] virtual std::uint32_t TotalSectors() const { return 0U; }

    std::optional<std::vector<std::uint8_t>> ReadFile(std::string_view path);
};

[[nodiscard]] std::vector<std::string_view> ParseCueFileRefs(std::string_view text);

std::unique_ptr<DiscSource> OpenCueImage(const std::filesystem::path& cue);

std::unique_ptr<DiscSource> OpenBinImage(const std::filesystem::path& bin);

bool HoldsExtractedDisc(const std::filesystem::path& folder, std::string_view boot_exe);

std::unique_ptr<DiscSource> OpenExtractedTree(const std::filesystem::path& root,
                                              std::string_view boot_exe);

std::unique_ptr<DiscSource> LocateDisc(std::span<const std::filesystem::path> candidates,
                                       std::string_view boot_exe);

void ComposeSector(std::uint32_t lba, std::span<const std::uint8_t> payload, std::uint8_t* raw);

std::string NormalizeDiscPath(std::string_view path);
[[nodiscard]] std::optional<std::string> SerialInSystemCnf(std::string_view text);

struct DiscVerifyResult
{
    bool ok = false;
    std::optional<std::string> found_serial;
    std::string reason;
};

[[nodiscard]] DiscVerifyResult VerifyDisc(DiscSource& disc, std::string_view expected_serial,
                                          std::string_view boot_exe);

}
