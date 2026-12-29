#include "base/log.h"

#include <cstdio>
#include <mutex>
#include <string_view>

namespace core
{
namespace
{

std::mutex s_log_mutex;

const char* LevelTag(LogLevel level) noexcept
{
    switch (level)
    {
    case LogLevel::Error:
        return "ERROR";
    case LogLevel::Warn:
        return "WARN ";
    case LogLevel::Info:
        return "INFO ";
    case LogLevel::Debug:
        return "DEBUG";
    case LogLevel::Trace:
        return "TRACE";
    case LogLevel::Off:
        return "OFF  ";
    }
    return "INFO ";
}

} // namespace

void Log::Write(LogLevel level, std::string_view category, std::string_view message)
{
    if (level == LogLevel::Off || static_cast<int>(level) > static_cast<int>(LogLevel::Info))
    {
        return;
    }
    const std::scoped_lock lock(s_log_mutex);
    std::fprintf(stderr, "[%s] %-7.*s %.*s\n", LevelTag(level), static_cast<int>(category.size()),
                 category.data(), static_cast<int>(message.size()), message.data());
}

void Log::Flush()
{
    const std::scoped_lock lock(s_log_mutex);
    std::fflush(stderr);
}

void Log::Close()
{
    Flush();
}

} // namespace core
