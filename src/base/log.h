#pragma once

#include "base/log_core.h"

#include <format>
#include <string_view>
#include <utility>

namespace core
{

struct Log : LogCore
{
    using LogCore::Open;

    template <typename Path>
        requires requires(const Path& p) { p.c_str(); }
    static bool Open(const Path& file)
    {
        return OpenPathRaw(file.c_str());
    }

    static void VWrite(Level level, std::string_view category, std::string_view format,
                       std::format_args args);

    template <typename... Args>
    static void WriteFormatted(Level level, std::string_view category,
                               std::format_string<Args...> format, Args&&... args)
    {
        VWrite(level, category, format.get(), std::make_format_args(args...));
    }

    template <typename... Args>
    static void Print(Level level, std::string_view category, std::format_string<Args...> format,
                      Args&&... args)
    {
        if (ShouldLog(level, category))
        {
            VWrite(level, category, format.get(), std::make_format_args(args...));
        }
    }

    template <typename... Args>
    static void Error(std::string_view category, std::format_string<Args...> format, Args&&... args)
    {
        Print(Level::Error, category, format, std::forward<Args>(args)...);
    }

    template <typename... Args>
    static void Warn(std::string_view category, std::format_string<Args...> format, Args&&... args)
    {
        Print(Level::Warn, category, format, std::forward<Args>(args)...);
    }

    template <typename... Args>
    static void Info(std::string_view category, std::format_string<Args...> format, Args&&... args)
    {
        Print(Level::Info, category, format, std::forward<Args>(args)...);
    }

    template <typename... Args>
    static void Debug(std::string_view category, std::format_string<Args...> format, Args&&... args)
    {
        Print(Level::Debug, category, format, std::forward<Args>(args)...);
    }

    template <typename... Args>
    static void Trace(std::string_view category, std::format_string<Args...> format, Args&&... args)
    {
        Print(Level::Trace, category, format, std::forward<Args>(args)...);
    }
};

}

#define BOF3_LOG(level, channel, ...)                                                              \
    do                                                                                             \
    {                                                                                              \
        if (::core::Log::ShouldLog((level), (channel)))                                            \
        {                                                                                          \
            ::core::Log::WriteFormatted((level), (channel), __VA_ARGS__);                          \
        }                                                                                          \
    } while (false)

#define BOF3_LOG_ERROR(channel, ...) BOF3_LOG(::core::LogLevel::Error, (channel), __VA_ARGS__)
#define BOF3_LOG_WARN(channel, ...) BOF3_LOG(::core::LogLevel::Warn, (channel), __VA_ARGS__)
#define BOF3_LOG_INFO(channel, ...) BOF3_LOG(::core::LogLevel::Info, (channel), __VA_ARGS__)
#define BOF3_LOG_DEBUG(channel, ...) BOF3_LOG(::core::LogLevel::Debug, (channel), __VA_ARGS__)
#define BOF3_LOG_TRACE(channel, ...) BOF3_LOG(::core::LogLevel::Trace, (channel), __VA_ARGS__)
