#include "base/log.h"

#include "base/fs.h"
#include "base/raii.h"

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <format>
#include <mutex>
#include <string_view>

namespace core
{
namespace
{

std::atomic<int> s_level{static_cast<int>(LogLevel::Info)};
std::atomic<bool> s_stderr{true};
std::mutex s_log_mutex;
UniqueFile s_log_file;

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

void WriteLine(std::FILE* out, LogLevel level, std::string_view category, std::string_view message)
{
    std::fprintf(out, "[%s] %-7.*s %.*s\n", LevelTag(level), static_cast<int>(category.size()),
                 category.data(), static_cast<int>(message.size()), message.data());
}

}

void Log::SetLevel(Level level) noexcept
{
    s_level.store(static_cast<int>(level), std::memory_order_relaxed);
}

Log::Level Log::GetLevel() noexcept
{
    return static_cast<Level>(s_level.load(std::memory_order_relaxed));
}

bool Log::ShouldLog(Level level, std::string_view) noexcept
{
    const int cur = s_level.load(std::memory_order_relaxed);
    return cur >= 0 && static_cast<int>(level) <= cur;
}

void Log::SetStderr(bool on) noexcept
{
    s_stderr.store(on, std::memory_order_relaxed);
}

bool Log::Open(const char* file)
{
    return OpenPathRaw(file);
}

bool Log::OpenPathRaw(const char* path)
{
    if (path == nullptr || path[0] == '\0')
    {
        const std::scoped_lock lock(s_log_mutex);
        s_log_file.reset();
        return false;
    }
    const std::filesystem::path file(path);
    const std::scoped_lock lock(s_log_mutex);
    s_log_file.reset();
    if (!EnsureParentDir(file))
    {
        return false;
    }
    s_log_file = OpenFile(file, "wb");
    return static_cast<bool>(s_log_file);
}

#ifdef _WIN32
bool Log::OpenPathRaw(const wchar_t* path)
{
    if (path == nullptr || path[0] == L'\0')
    {
        const std::scoped_lock lock(s_log_mutex);
        s_log_file.reset();
        return false;
    }
    const std::filesystem::path file(path);
    const std::scoped_lock lock(s_log_mutex);
    s_log_file.reset();
    if (!EnsureParentDir(file))
    {
        return false;
    }
    s_log_file = OpenFile(file, "wb");
    return static_cast<bool>(s_log_file);
}
#endif

void Log::Flush()
{
    const std::scoped_lock lock(s_log_mutex);
    if (s_log_file)
    {
        std::fflush(s_log_file.get());
    }
    if (s_stderr.load(std::memory_order_relaxed))
    {
        std::fflush(stderr);
    }
}

void Log::Close()
{
    const std::scoped_lock lock(s_log_mutex);
    if (s_log_file)
    {
        std::fflush(s_log_file.get());
        s_log_file.reset();
    }
}

void Log::Write(Level level, std::string_view category, std::string_view message)
{
    if (!ShouldLog(level, category))
    {
        return;
    }
    const std::scoped_lock lock(s_log_mutex);
    if (s_log_file)
    {
        WriteLine(s_log_file.get(), level, category, message);
        if (level == LogLevel::Error)
        {
            std::fflush(s_log_file.get());
        }
    }
    if (s_stderr.load(std::memory_order_relaxed))
    {
        WriteLine(stderr, level, category, message);
    }
}

void Log::VWrite(Level level, std::string_view category, std::string_view format,
                 std::format_args args)
{
    Write(level, category, std::vformat(format, args));
}

}
