#pragma once

#include "console/bus/address_space.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace psx
{

inline constexpr std::uint64_t gpu_term_addr = 0x00FFFFFFFFFFFFFFULL;
inline constexpr std::uint64_t gpu_len_mask = 0xFF00000000000000ULL;
inline constexpr unsigned gpu_len_shift = 56U;
inline constexpr std::size_t gpu_tag_words = sizeof(std::uint64_t) / sizeof(std::uint32_t);
inline constexpr std::uint32_t gpu_line_terminator = 0x55555555U;

inline std::uint64_t GpuLoadTag(const void* p) noexcept
{
    std::uint64_t tag = 0U;
    std::memcpy(&tag, p, sizeof(tag));
    return tag;
}

inline void GpuStoreTag(void* p, std::uint64_t tag) noexcept
{
    std::memcpy(p, &tag, sizeof(tag));
}

inline std::uint32_t* GpuPayloadWords(void* p) noexcept
{
    return static_cast<std::uint32_t*>(p) + gpu_tag_words;
}

inline const std::uint32_t* GpuPayloadWords(const void* p) noexcept
{
    return static_cast<const std::uint32_t*>(p) + gpu_tag_words;
}

inline std::uint64_t GpuEncodePtr(const void* p) noexcept
{
    if (p == nullptr)
    {
        return gpu_term_addr;
    }
    return EncodeGpuTagAddress(p);
}

inline void* GpuDecodePtr(std::uint64_t addr) noexcept
{
    return DecodeGpuTagAddress(addr);
}

inline void GpuSetLen(void* p, std::uint32_t len) noexcept
{
    GpuStoreTag(p, (GpuLoadTag(p) & gpu_term_addr) |
                       (static_cast<std::uint64_t>(len) << gpu_len_shift));
}

inline void GpuSetAddr(void* p, std::uint64_t addr) noexcept
{
    GpuStoreTag(p, (GpuLoadTag(p) & gpu_len_mask) | (addr & gpu_term_addr));
}

inline void GpuSetCode(void* p, std::uint8_t code) noexcept
{
    std::uint32_t* const word = GpuPayloadWords(p);
    *word = (*word & 0x00FFFFFFU) | (static_cast<std::uint32_t>(code) << 24U);
}

inline std::uint8_t GpuGetCode(const void* p) noexcept
{
    return static_cast<std::uint8_t>((GpuPayloadWords(p)[0] >> 24U) & 0xFFU);
}

inline void GpuSetPrim(void* p, std::uint32_t len, std::uint8_t code) noexcept
{
    GpuSetLen(p, len);
    GpuSetCode(p, code);
}

inline void GpuSetLine(void* p, std::uint32_t len, std::uint8_t code) noexcept
{
    GpuSetPrim(p, len, code);
    GpuPayloadWords(p)[len - 1U] = gpu_line_terminator;
}

}
