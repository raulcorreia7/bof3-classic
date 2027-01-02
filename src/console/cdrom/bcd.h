#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace psx
{

inline constexpr std::uint32_t decimal_base = 10;
inline constexpr unsigned bcd_high_shift = 4U;
inline constexpr std::uint32_t bcd_low_mask = 0x0FU;

// Canonical CD-ROM Mode-2 / XA sector layout constants shared across console/cdrom.
inline constexpr std::uint32_t frames_per_second = 75U;
inline constexpr std::uint32_t seconds_per_minute = 60U;
inline constexpr std::uint32_t lead_in_frames = 150U;
inline constexpr std::uint8_t mode2 = 2U;
inline constexpr std::size_t xa_file_offset = 16U;
inline constexpr std::size_t xa_channel_offset = 17U;
inline constexpr std::size_t xa_submode_offset = 18U;
inline constexpr std::size_t xa_user_offset = 24U;
inline constexpr std::uint8_t xa_submode_audio = 0x04U;

[[nodiscard]] inline constexpr std::uint8_t ToBcd(std::uint32_t value) noexcept
{
    return static_cast<std::uint8_t>(((value / decimal_base) << bcd_high_shift) |
                                     (value % decimal_base));
}

[[nodiscard]] inline constexpr std::uint32_t FromBcd(std::uint8_t bcd) noexcept
{
    return (static_cast<std::uint32_t>(bcd >> bcd_high_shift) * decimal_base) +
           static_cast<std::uint32_t>(bcd & bcd_low_mask);
}

inline constexpr void WriteMsf(std::uint32_t lba, std::uint8_t* dst) noexcept
{
    const std::uint32_t frames = lba + lead_in_frames;
    dst[0] = ToBcd(frames / (seconds_per_minute * frames_per_second));
    dst[1] = ToBcd((frames / frames_per_second) % seconds_per_minute);
    dst[2] = ToBcd(frames % frames_per_second);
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
