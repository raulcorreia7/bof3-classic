#include "base/fs.h"

#include "base/log.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <limits>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#if defined(_WIN32)
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
#else
  #include <stdio.h> // NOLINT(modernize-deprecated-headers)
  #include <sys/types.h>
  #include <unistd.h>
#endif

namespace core
{
namespace
{

void SetError(std::string* error_out, std::string message)
{
    if (error_out != nullptr)
    {
        *error_out = std::move(message);
    }
}

std::atomic<std::uint64_t> s_atomic_tmp_seq{0U};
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
    }
    return "INFO ";
}

bool EnsureParentDir(const std::filesystem::path& file_path, std::string* error_out)
{
    const std::filesystem::path parent = file_path.parent_path();
    if (parent.empty())
    {
        return true;
    }
    std::error_code ec;
    std::filesystem::create_directories(parent, ec);
    if (ec)
    {
        SetError(error_out, "cannot create directory \"" + parent.string() + "\": " + ec.message());
        return false;
    }
    return true;
}

bool ReplaceFileAtomic(const std::filesystem::path& from, const std::filesystem::path& to,
                       std::string* error_out)
{
#if defined(_WIN32)
    if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ==
        0)
    {
        SetError(error_out, "cannot rename \"" + from.string() + "\" to \"" + to.string() + "\"");
        return false;
    }
    return true;
#else
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    if (ec)
    {
        SetError(error_out, "cannot rename \"" + from.string() + "\" to \"" + to.string() +
                                "\": " + ec.message());
        return false;
    }
    return true;
#endif
}

bool WriteAllToPath(const std::filesystem::path& path, std::span<const std::uint8_t> data,
                    std::string* error_out)
{
    UniqueFile file = OpenFile(path, "wb");
    if (!file)
    {
        SetError(error_out, "cannot open \"" + path.string() + "\" for writing");
        return false;
    }
    const bool write_ok =
        data.empty() || std::fwrite(data.data(), 1U, data.size(), file.get()) == data.size();
    const bool flush_ok = std::fflush(file.get()) == 0;
#if !defined(_WIN32)
    const bool sync_ok = !write_ok || !flush_ok || ::fsync(::fileno(file.get())) == 0;
#else
    constexpr bool sync_ok = true;
#endif
    const bool close_ok = std::fclose(file.release()) == 0;
    if (!write_ok || !flush_ok)
    {
        SetError(error_out, "write failed for \"" + path.string() + "\"");
        return false;
    }
    if (!sync_ok)
    {
        SetError(error_out, "sync failed for \"" + path.string() + "\"");
        return false;
    }
    if (!close_ok)
    {
        SetError(error_out, "close failed for \"" + path.string() + "\"");
        return false;
    }
    return true;
}

}

UniqueFile OpenFile(const std::filesystem::path& file_path, const char* mode)
{
    if (mode == nullptr)
    {
        return {};
    }
#if defined(_WIN32)
    std::wstring wmode;
    for (const char* p = mode; *p != '\0'; ++p)
    {
        wmode.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*p)));
    }
    return UniqueFile(_wfopen(file_path.c_str(), wmode.c_str()));
#else
    return UniqueFile(std::fopen(file_path.c_str(), mode));
#endif
}

bool SeekFile(std::FILE* file, std::int64_t offset)
{
    if (file == nullptr || offset < 0)
    {
        return false;
    }
#if defined(_WIN32)
    return _fseeki64(file, offset, SEEK_SET) == 0;
#else
    return fseeko(file, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
}

std::optional<std::vector<std::uint8_t>> ReadFileBytes(const std::filesystem::path& file_path,
                                                       std::string* error_out)
{
    std::error_code ec;
    if (std::filesystem::is_directory(file_path, ec))
    {
        SetError(error_out, "cannot read directory \"" + file_path.string() + "\"");
        return std::nullopt;
    }
    const auto raw_size = std::filesystem::file_size(file_path, ec);
    if (ec)
    {
        SetError(error_out, "cannot open \"" + file_path.string() + "\" for reading");
        return std::nullopt;
    }
    if (raw_size > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()))
    {
        SetError(error_out, "file \"" + file_path.string() + "\" is too large to read into memory");
        return std::nullopt;
    }
    const auto size = static_cast<std::size_t>(raw_size);
    UniqueFile file = OpenFile(file_path, "rb");
    if (!file)
    {
        SetError(error_out, "cannot open \"" + file_path.string() + "\" for reading");
        return std::nullopt;
    }
    std::vector<std::uint8_t> bytes(size);
    const std::size_t got = size > 0U ? std::fread(bytes.data(), 1U, size, file.get()) : 0U;
    if (got != size)
    {
        SetError(error_out, "short read on \"" + file_path.string() + "\"");
        return std::nullopt;
    }
    return bytes;
}

bool WriteFileAtomic(const std::filesystem::path& file_path, std::span<const std::uint8_t> data,
                     std::string* error_out)
{
    if (!EnsureParentDir(file_path, error_out))
    {
        return false;
    }
    std::filesystem::path tmp_path = file_path;
    const std::uint64_t seq = s_atomic_tmp_seq.fetch_add(1U, std::memory_order_relaxed);
    tmp_path += std::format(".tmp.{}", seq);
    if (!WriteAllToPath(tmp_path, data, error_out) ||
        !ReplaceFileAtomic(tmp_path, file_path, error_out))
    {
        std::error_code remove_ec;
        std::filesystem::remove(tmp_path, remove_ec);
        return false;
    }
    return true;
}

void Log::Write(LogLevel level, std::string_view category, std::string_view message)
{
    const std::scoped_lock lock(s_log_mutex);
    std::fprintf(stderr, "[%s] %-7.*s %.*s\n", LevelTag(level), static_cast<int>(category.size()),
                 category.data(), static_cast<int>(message.size()), message.data());
}

void Log::Flush()
{
    const std::scoped_lock lock(s_log_mutex);
    std::fflush(stderr);
}

}
