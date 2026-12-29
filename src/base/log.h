#pragma once

#include <format>
#include <string_view>
#include <utility>

namespace core
{

enum class LogLevel : int
{
    Off = -1,
    Error = 0,
    Warn = 1,
    Info = 2,
    Debug = 3,
    Trace = 4,
};

struct Log
{
    static void Write(LogLevel level, std::string_view category, std::string_view message);
    static void Flush();
    static void Close();

    template <typename... Args>
    static void Error(std::string_view category, std::format_string<Args...> format, Args&&... args)
    {
        Write(LogLevel::Error, category, std::format(format, std::forward<Args>(args)...));
    }

    template <typename... Args>
    static void Warn(std::string_view category, std::format_string<Args...> format, Args&&... args)
    {
        Write(LogLevel::Warn, category, std::format(format, std::forward<Args>(args)...));
    }

    template <typename... Args>
    static void Info(std::string_view category, std::format_string<Args...> format, Args&&... args)
    {
        Write(LogLevel::Info, category, std::format(format, std::forward<Args>(args)...));
    }

    template <typename... Args>
    static void Debug(std::string_view category, std::format_string<Args...> format, Args&&... args)
    {
        Write(LogLevel::Debug, category, std::format(format, std::forward<Args>(args)...));
    }

    template <typename... Args>
    static void Trace(std::string_view category, std::format_string<Args...> format, Args&&... args)
    {
        Write(LogLevel::Trace, category, std::format(format, std::forward<Args>(args)...));
    }
};

} // namespace core
