#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace psx
{

inline constexpr std::uint32_t kDecimalBase = 10;
inline constexpr unsigned kBcdHighShift = 4U;
inline constexpr std::uint32_t kBcdLowMask = 0x0FU;

// Canonical CD-ROM Mode-2 / XA sector layout constants shared across console/cdrom.
inline constexpr std::uint32_t kFramesPerSecond = 75U;
inline constexpr std::uint32_t kSecondsPerMinute = 60U;
inline constexpr std::uint32_t kLeadInFrames = 150U;
inline constexpr std::uint8_t kMode2 = 2U;
inline constexpr std::size_t kXaFileOffset = 16U;
inline constexpr std::size_t kXaChannelOffset = 17U;
inline constexpr std::size_t kXaSubmodeOffset = 18U;
inline constexpr std::size_t kXaUserOffset = 24U;
inline constexpr std::uint8_t kXaSubmodeAudio = 0x04U;

[[nodiscard]] inline constexpr std::uint8_t ToBcd(std::uint32_t value) noexcept
{
    return static_cast<std::uint8_t>(((value / kDecimalBase) << kBcdHighShift) |
                                     (value % kDecimalBase));
}

[[nodiscard]] inline constexpr std::uint32_t FromBcd(std::uint8_t bcd) noexcept
{
    return (static_cast<std::uint32_t>(bcd >> kBcdHighShift) * kDecimalBase) +
           static_cast<std::uint32_t>(bcd & kBcdLowMask);
}

inline constexpr void WriteMsf(std::uint32_t lba, std::uint8_t* dst) noexcept
{
    const std::uint32_t frames = lba + kLeadInFrames;
    dst[0] = ToBcd(frames / (kSecondsPerMinute * kFramesPerSecond));
    dst[1] = ToBcd((frames / kFramesPerSecond) % kSecondsPerMinute);
    dst[2] = ToBcd(frames % kFramesPerSecond);
}

[[nodiscard]] inline std::size_t NormalizeDiscPathInto(std::string_view path, char* out,
                                                       std::size_t cap) noexcept
{
    if (const std::size_t version = path.find(';'); version != std::string_view::npos)
    {
        path = path.substr(0, version);
    }
    while (!path.empty() && (path.front() == '/' || path.front() == '\\'))
    {
        path.remove_prefix(1U);
    }
    const std::size_t len = std::min(path.size(), cap);
    for (std::size_t i = 0U; i < len; ++i)
    {
        const char c = path[i];
        out[i] =
            c == '\\' ? '/' : ((c >= 'a' && c <= 'z') ? static_cast<char>(c - ('a' - 'A')) : c);
    }
    return len;
}

}
