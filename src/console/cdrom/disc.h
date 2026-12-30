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
inline constexpr std::uint32_t kRawSectorSize = 2352;
inline constexpr std::uint32_t kSectorSize = 2048;
inline constexpr std::uint32_t kXaSectorSize = 2336;

struct DiscFile
{
    std::uint32_t lba;
    std::uint32_t size;
};

class IDiscSource
{
public:
    IDiscSource() = default;
    IDiscSource(const IDiscSource&) = delete;
    IDiscSource& operator=(const IDiscSource&) = delete;
    virtual ~IDiscSource() = default;

    virtual std::optional<DiscFile> Find(std::string_view path) = 0;

    virtual std::span<const std::uint8_t>
    SectorView(std::uint32_t lba, std::span<std::uint8_t, kRawSectorSize> scratch) = 0;

    virtual bool ReadSector(std::uint32_t lba, std::uint8_t* raw)
    {
        if (raw == nullptr)
        {
            return false;
        }
        const auto view =
            SectorView(lba, std::span<std::uint8_t, kRawSectorSize>(raw, kRawSectorSize));
        if (view.size() < kRawSectorSize)
        {
            return false;
        }
        if (view.data() != raw)
        {
            std::memcpy(raw, view.data(), kRawSectorSize);
        }
        return true;
    }

    virtual void BindSlotLbas(std::span<const std::uint32_t>) {}

    [[nodiscard]] virtual std::filesystem::path Cue() const { return {}; }

    [[nodiscard]] virtual std::uint32_t TotalSectors() const { return 0U; }

    [[nodiscard]] virtual std::string Describe() const = 0;

    std::optional<std::vector<std::uint8_t>> ReadFile(std::string_view path);
};

std::unique_ptr<IDiscSource> OpenCueImage(const std::filesystem::path& cue);

std::unique_ptr<IDiscSource> OpenBinImage(const std::filesystem::path& bin);

bool HoldsExtractedDisc(const std::filesystem::path& folder, std::string_view boot_exe);

std::unique_ptr<IDiscSource> OpenExtractedTree(const std::filesystem::path& root,
                                               std::string_view boot_exe);

std::unique_ptr<IDiscSource> LocateDisc(std::span<const std::filesystem::path> candidates,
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

[[nodiscard]] DiscVerifyResult VerifyDisc(IDiscSource& disc, std::string_view expected_serial,
                                          std::string_view boot_exe);

}
