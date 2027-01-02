#pragma once

#include <cstdint>

namespace psx
{

namespace pad_bit
{
inline constexpr std::uint16_t select = 1U << 0U;
inline constexpr std::uint16_t l3 = 1U << 1U;
inline constexpr std::uint16_t r3 = 1U << 2U;
inline constexpr std::uint16_t start = 1U << 3U;
inline constexpr std::uint16_t up = 1U << 4U;
inline constexpr std::uint16_t right = 1U << 5U;
inline constexpr std::uint16_t down = 1U << 6U;
inline constexpr std::uint16_t left = 1U << 7U;
inline constexpr std::uint16_t l2 = 1U << 8U;
inline constexpr std::uint16_t r2 = 1U << 9U;
inline constexpr std::uint16_t l1 = 1U << 10U;
inline constexpr std::uint16_t r1 = 1U << 11U;
inline constexpr std::uint16_t triangle = 1U << 12U;
inline constexpr std::uint16_t circle = 1U << 13U;
inline constexpr std::uint16_t cross = 1U << 14U;
inline constexpr std::uint16_t square = 1U << 15U;
}

[[nodiscard]] constexpr std::uint16_t SwapConfirmCancel(std::uint16_t mask) noexcept
{
    constexpr auto pair = pad_bit::cross | pad_bit::triangle;
    const auto pressed = mask & pair;
    return pressed == 0 || pressed == pair ? mask : static_cast<std::uint16_t>(mask ^ pair);
}

}
