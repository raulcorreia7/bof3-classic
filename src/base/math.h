#pragma once

#include <concepts>
#include <type_traits>

namespace core
{

template <typename T>
    requires std::integral<T> || std::floating_point<T>
[[nodiscard]] constexpr T Clamp(T value, T lo, T hi) noexcept
{
    return value < lo ? lo : (hi < value ? hi : value);
}

template <typename T, typename U>
    requires std::integral<T> && std::integral<U>
[[nodiscard]] constexpr std::common_type_t<T, U> DivRoundNearest(T value, U divisor) noexcept
{
    using R = std::common_type_t<T, U>;
    const R v = static_cast<R>(value);
    const R d = static_cast<R>(divisor);
    return static_cast<R>((v + d / 2) / d);
}

}
