#pragma once

#include <cstdint>
#include <string_view>

namespace core
{

enum class LogLevel : std::int8_t
{
    Off = -1,
    Error = 0,
    Warn = 1,
    Info = 2,
    Debug = 3,
    Trace = 4,
};

struct LogCore
{
    using Level = LogLevel;

    static void SetLevel(Level level) noexcept;
    [[nodiscard]] static Level GetLevel() noexcept;
    [[nodiscard]] static bool ShouldLog(Level level, std::string_view channel = {}) noexcept;
    static void SetStderr(bool on) noexcept;
    static bool Open(const char* file);
    static void Flush();
    static void Close();
    static void Write(Level level, std::string_view category, std::string_view message);

protected:
    static bool OpenPathRaw(const char* path);
#ifdef _WIN32
    static bool OpenPathRaw(const wchar_t* path);
#endif
};

}
