#pragma once

#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace core
{

template <std::unsigned_integral T, bool BigEndian>
[[nodiscard]] constexpr T ReadInt(const std::uint8_t* bytes) noexcept
{
    if consteval
    {
        constexpr unsigned bits_per_byte = 8U;
        T value = 0;
        for (std::size_t i = 0; i < sizeof(T); ++i)
        {
            const unsigned shift =
                static_cast<unsigned>((BigEndian ? (sizeof(T) - 1 - i) : i) * bits_per_byte);
            value = static_cast<T>(value | (static_cast<T>(bytes[i]) << shift));
        }
        return value;
    }
    else
    {
        T value = 0;
        std::memcpy(&value, bytes, sizeof(T));
        if constexpr ((std::endian::native == std::endian::little) == BigEndian)
        {
            value = std::byteswap(value);
        }
        return value;
    }
}

template <std::unsigned_integral T, bool BigEndian>
constexpr void WriteInt(std::uint8_t* out, T value) noexcept
{
    if consteval
    {
        constexpr unsigned bits_per_byte = 8U;
        constexpr T byte_mask = 0xFFU;
        for (std::size_t i = 0; i < sizeof(T); ++i)
        {
            const unsigned shift =
                static_cast<unsigned>((BigEndian ? (sizeof(T) - 1 - i) : i) * bits_per_byte);
            out[i] = static_cast<std::uint8_t>((value >> shift) & byte_mask);
        }
    }
    else
    {
        if constexpr ((std::endian::native == std::endian::little) == BigEndian)
        {
            value = std::byteswap(value);
        }
        std::memcpy(out, &value, sizeof(T));
    }
}

[[nodiscard]] constexpr std::uint16_t ReadLe16(const std::uint8_t* bytes) noexcept
{
    return ReadInt<std::uint16_t, false>(bytes);
}

[[nodiscard]] constexpr std::uint32_t ReadLe32(const std::uint8_t* bytes) noexcept
{
    return ReadInt<std::uint32_t, false>(bytes);
}

[[nodiscard]] constexpr std::uint64_t ReadLe64(const std::uint8_t* bytes) noexcept
{
    return ReadInt<std::uint64_t, false>(bytes);
}

[[nodiscard]] constexpr std::uint16_t ReadBe16(const std::uint8_t* bytes) noexcept
{
    return ReadInt<std::uint16_t, true>(bytes);
}

[[nodiscard]] constexpr std::uint32_t ReadBe32(const std::uint8_t* bytes) noexcept
{
    return ReadInt<std::uint32_t, true>(bytes);
}

constexpr void WriteLe16(std::uint8_t* out, std::uint16_t value) noexcept
{
    WriteInt<std::uint16_t, false>(out, value);
}

constexpr void WriteLe32(std::uint8_t* out, std::uint32_t value) noexcept
{
    WriteInt<std::uint32_t, false>(out, value);
}

}
