#pragma once

#include <array>
#include <cstdint>

namespace psx
{

namespace PadBit // NOLINT(readability-identifier-naming)
{
inline constexpr std::uint16_t kSelect = 1U << 0U;
inline constexpr std::uint16_t kL3 = 1U << 1U;
inline constexpr std::uint16_t kR3 = 1U << 2U;
inline constexpr std::uint16_t kStart = 1U << 3U;
inline constexpr std::uint16_t kUp = 1U << 4U;
inline constexpr std::uint16_t kRight = 1U << 5U;
inline constexpr std::uint16_t kDown = 1U << 6U;
inline constexpr std::uint16_t kLeft = 1U << 7U;
inline constexpr std::uint16_t kL2 = 1U << 8U;
inline constexpr std::uint16_t kR2 = 1U << 9U;
inline constexpr std::uint16_t kL1 = 1U << 10U;
inline constexpr std::uint16_t kR1 = 1U << 11U;
inline constexpr std::uint16_t kTriangle = 1U << 12U;
inline constexpr std::uint16_t kCircle = 1U << 13U;
inline constexpr std::uint16_t kCross = 1U << 14U;
inline constexpr std::uint16_t kSquare = 1U << 15U;
}

struct DefaultPadBinding
{
    std::uint16_t bit;
    const char* key;
};

inline constexpr std::array<DefaultPadBinding, 16> kDefaultPadBindings = {{
    {PadBit::kUp, "Up"},
    {PadBit::kDown, "Down"},
    {PadBit::kLeft, "Left"},
    {PadBit::kRight, "Right"},
    {PadBit::kCross, "Z"},
    {PadBit::kCircle, "X"},
    {PadBit::kSquare, "A"},
    {PadBit::kTriangle, "S"},
    {PadBit::kL1, "Q"},
    {PadBit::kR1, "W"},
    {PadBit::kL2, "1"},
    {PadBit::kR2, "2"},
    {PadBit::kL3, "3"},
    {PadBit::kR3, "4"},
    {PadBit::kStart, "Return"},
    {PadBit::kSelect, "Backspace"},
}};

}
