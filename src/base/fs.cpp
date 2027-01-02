#include "base/fs.h"

#include "base/log.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <format>
#include <limits>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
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
  #include <unistd.h>
#endif

namespace core
{
namespace
{

std::atomic<std::uint64_t> atomic_tmp_seq{0U};
std::mutex log_mutex;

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

std::expected<void, std::string> EnsureParentDir(const std::filesystem::path& file_path)
{
    const std::filesystem::path parent = file_path.parent_path();
    if (parent.empty())
    {
        return {};
    }
    std::error_code ec;
    std::filesystem::create_directories(parent, ec);
    if (ec)
    {
        return std::unexpected("cannot create directory \"" + parent.string() +
                               "\": " + ec.message());
    }
    return {};
}

std::expected<void, std::string> ReplaceFileAtomic(const std::filesystem::path& from,
                                                   const std::filesystem::path& to)
{
#if defined(_WIN32)
    if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ==
        0)
    {
        return std::unexpected("cannot rename \"" + from.string() + "\" to \"" + to.string() +
                               "\"");
    }
    return {};
#else
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    if (ec)
    {
        return std::unexpected("cannot rename \"" + from.string() + "\" to \"" + to.string() +
                               "\": " + ec.message());
    }
    return {};
#endif
}

std::expected<void, std::string> WriteAllToPath(const std::filesystem::path& path,
                                                std::span<const std::uint8_t> data)
{
    UniqueFile file = OpenFile(path, "wb");
    if (!file)
    {
        return std::unexpected("cannot open \"" + path.string() + "\" for writing");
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
        return std::unexpected("write failed for \"" + path.string() + "\"");
    }
    if (!sync_ok)
    {
        return std::unexpected("sync failed for \"" + path.string() + "\"");
    }
    if (!close_ok)
    {
        return std::unexpected("close failed for \"" + path.string() + "\"");
    }
    return {};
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

std::expected<std::vector<std::uint8_t>, std::string>
ReadFileBytes(const std::filesystem::path& file_path)
{
    std::error_code ec;
    if (std::filesystem::is_directory(file_path, ec))
    {
        return std::unexpected("cannot read directory \"" + file_path.string() + "\"");
    }
    const auto raw_size = std::filesystem::file_size(file_path, ec);
    if (ec)
    {
        return std::unexpected("cannot open \"" + file_path.string() + "\" for reading");
    }
    if (raw_size > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()))
    {
        return std::unexpected("file \"" + file_path.string() +
                               "\" is too large to read into memory");
    }
    const auto size = static_cast<std::size_t>(raw_size);
    UniqueFile file = OpenFile(file_path, "rb");
    if (!file)
    {
        return std::unexpected("cannot open \"" + file_path.string() + "\" for reading");
    }
    std::vector<std::uint8_t> bytes(size);
    const std::size_t got = size > 0U ? std::fread(bytes.data(), 1U, size, file.get()) : 0U;
    if (got != size)
    {
        return std::unexpected("short read on \"" + file_path.string() + "\"");
    }
    return bytes;
}

std::expected<void, std::string> WriteFileAtomic(const std::filesystem::path& file_path,
                                                 std::span<const std::uint8_t> data)
{
    if (auto parent = EnsureParentDir(file_path); !parent)
    {
        return parent;
    }
    std::filesystem::path tmp_path = file_path;
    const std::uint64_t seq = atomic_tmp_seq.fetch_add(1U, std::memory_order_relaxed);
    tmp_path += std::format(".tmp.{}", seq);
    auto written = WriteAllToPath(tmp_path, data);
    if (written)
    {
        written = ReplaceFileAtomic(tmp_path, file_path);
    }
    if (!written)
    {
        std::error_code remove_ec;
        std::filesystem::remove(tmp_path, remove_ec);
        return written;
    }
    return {};
}

void Log::Write(LogLevel level, std::string_view category, std::string_view message)
{
    const std::scoped_lock lock(log_mutex);
    std::fprintf(stderr, "[%s] %-7.*s %.*s\n", LevelTag(level), static_cast<int>(category.size()),
                 category.data(), static_cast<int>(message.size()), message.data());
}

void Log::Flush()
{
    const std::scoped_lock lock(log_mutex);
    std::fflush(stderr);
}

}
