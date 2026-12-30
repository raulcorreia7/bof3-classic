#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace core
{
namespace detail
{

inline constexpr bool IsAsciiSpace(char ch) noexcept
{
    return ch == ' ' || (ch >= '\t' && ch <= '\r');
}

inline constexpr char ToLowerAsciiChar(char ch) noexcept
{
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch + ('a' - 'A')) : ch;
}

}

inline std::string_view TrimAscii(std::string_view text) noexcept
{
    while (!text.empty() && detail::IsAsciiSpace(text.front()))
    {
        text.remove_prefix(1);
    }
    while (!text.empty() && detail::IsAsciiSpace(text.back()))
    {
        text.remove_suffix(1);
    }
    return text;
}

inline std::string LowerAscii(std::string_view text)
{
    std::string out(text);
    for (char& ch : out)
    {
        ch = detail::ToLowerAsciiChar(ch);
    }
    return out;
}

inline bool EqualsIgnoreCaseAscii(std::string_view a, std::string_view b) noexcept
{
    return std::ranges::equal(
        a, b, [](char x, char y) noexcept
        { return detail::ToLowerAsciiChar(x) == detail::ToLowerAsciiChar(y); });
}

inline bool StartsWithIgnoreCaseAscii(std::string_view text, std::string_view prefix) noexcept
{
    return text.size() >= prefix.size() &&
           EqualsIgnoreCaseAscii(text.substr(0, prefix.size()), prefix);
}

inline std::vector<std::string_view> SplitTrimmed(std::string_view text, char delimiter,
                                                  bool skip_empty = true)
{
    std::vector<std::string_view> parts;
    if (TrimAscii(text).empty())
    {
        return parts;
    }
    for (;;)
    {
        const std::size_t pos = text.find(delimiter);
        const std::string_view part = TrimAscii(text.substr(0, pos));
        if (!part.empty() || !skip_empty)
        {
            parts.push_back(part);
        }
        if (pos == std::string_view::npos)
        {
            break;
        }
        text.remove_prefix(pos + 1);
    }
    return parts;
}

}
