#include "base/endian.h"
#include "base/raii.h"
#include "base/strings.h"

#include "platform/android/disc_import_abi.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <zconf.h>
#include <zlib.h>

#if defined(_WIN32)
  #include <fcntl.h>
  #include <io.h>
#else
  #include <fcntl.h>
  #include <stdio.h>
  #include <unistd.h>
#endif

namespace
{
namespace fs = std::filesystem;

constexpr std::string_view kDiscDir = "disc";
constexpr std::string_view kStagingDir = "disc-import";
constexpr std::string_view kBackupDir = "disc-backup";
constexpr std::string_view kZipTempDir = "disc-zip-tmp";

constexpr std::size_t kMaxZipEntries = 256U;
constexpr std::uint64_t kMaxZipBytes = 2ULL * 1024ULL * 1024ULL * 1024ULL;
constexpr std::size_t kMaxCueBytes = 1024U * 1024U;
constexpr int kMaxScanDepth = 3;
constexpr std::uint64_t kProgressStepBytes = 512ULL * 1024ULL;
constexpr std::size_t kIoBufferBytes = 128U * 1024U;
constexpr std::size_t kZipBufferBytes = 64U * 1024U;
constexpr std::size_t kSha1DigestBytes = 20U;

constexpr std::uint32_t kSigLocalHeader = 0x04034B50U;
constexpr std::uint32_t kSigCentralHeader = 0x02014B50U;
constexpr std::uint32_t kSigEocd = 0x06054B50U;

struct RedumpTrack
{
    std::string_view name;
    std::uint64_t size;
    std::string_view sha1_hex;
};

// Pinned Redump US (SLUS-00422) disc manifest from config/disc.toml.
constexpr std::array<RedumpTrack, 3> kRedumpTracks = {{
    {.name = "Breath of Fire III (USA).cue",
     .size = 218ULL,
     .sha1_hex = "046ea122a7720d758492ddc2545eb9e78d788461"},
    {.name = "Breath of Fire III (USA) (Track 1).bin",
     .size = 442938048ULL,
     .sha1_hex = "5745d9dde965ed0ec673ba071deb762355fa3e1a"},
    {.name = "Breath of Fire III (USA) (Track 2).bin",
     .size = 37396800ULL,
     .sha1_hex = "d9f92af296360772e62caa4cb276de3fa74f5538"},
}};

constexpr std::array<std::string_view, 4> kSingleImageExts = {".iso", ".img", ".bin", ".bfs"};

struct Sha1State
{
    std::array<std::uint32_t, 5> h = {0x67452301U, 0xEFCDAB89U, 0x98BADCFEU, 0x10325476U,
                                      0xC3D2E1F0U};
    std::array<std::uint8_t, 64> block{};
    std::size_t block_len = 0U;
    std::uint64_t total_bytes = 0U;

    void ProcessBlock(const std::uint8_t* data) noexcept
    {
        std::array<std::uint32_t, 80> w{};
        for (std::size_t i = 0; i < 16U; ++i)
        {
            const std::size_t o = i * 4U;
            w[i] = (static_cast<std::uint32_t>(data[o]) << 24U) |
                   (static_cast<std::uint32_t>(data[o + 1U]) << 16U) |
                   (static_cast<std::uint32_t>(data[o + 2U]) << 8U) |
                   static_cast<std::uint32_t>(data[o + 3U]);
        }
        for (std::size_t i = 16U; i < 80U; ++i)
        {
            w[i] = std::rotl(w[i - 3U] ^ w[i - 8U] ^ w[i - 14U] ^ w[i - 16U], 1);
        }
        std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (std::size_t i = 0; i < 80U; ++i)
        {
            std::uint32_t f = 0U, k = 0U;
            if (i < 20U)
            {
                f = (b & c) | ((~b) & d);
                k = 0x5A827999U;
            }
            else if (i < 40U)
            {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1U;
            }
            else if (i < 60U)
            {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDCU;
            }
            else
            {
                f = b ^ c ^ d;
                k = 0xCA62C1D6U;
            }
            const std::uint32_t temp = std::rotl(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = std::rotl(b, 30);
            b = a;
            a = temp;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
    }

    void Update(std::span<const std::uint8_t> bytes) noexcept
    {
        total_bytes += bytes.size();
        while (!bytes.empty())
        {
            const std::size_t copy = std::min(bytes.size(), block.size() - block_len);
            std::memcpy(block.data() + block_len, bytes.data(), copy);
            block_len += copy;
            bytes = bytes.subspan(copy);
            if (block_len == block.size())
            {
                ProcessBlock(block.data());
                block_len = 0U;
            }
        }
    }

    [[nodiscard]] std::array<std::uint8_t, kSha1DigestBytes> Finalize() noexcept
    {
        const std::uint64_t bit_len = total_bytes * 8ULL;
        std::uint8_t pad = 0x80U;
        Update({&pad, 1U});
        pad = 0x00U;
        while (block_len != 56U)
        {
            Update({&pad, 1U});
        }
        std::array<std::uint8_t, 8> len_bytes{};
        for (std::size_t i = 0; i < 8U; ++i)
        {
            len_bytes[7U - i] = static_cast<std::uint8_t>((bit_len >> (i * 8U)) & 0xFFU);
        }
        Update(len_bytes);
        std::array<std::uint8_t, kSha1DigestBytes> digest{};
        for (std::size_t i = 0; i < h.size(); ++i)
        {
            const std::size_t o = i * 4U;
            digest[o] = static_cast<std::uint8_t>((h[i] >> 24U) & 0xFFU);
            digest[o + 1U] = static_cast<std::uint8_t>((h[i] >> 16U) & 0xFFU);
            digest[o + 2U] = static_cast<std::uint8_t>((h[i] >> 8U) & 0xFFU);
            digest[o + 3U] = static_cast<std::uint8_t>(h[i] & 0xFFU);
        }
        return digest;
    }
};

std::optional<std::array<std::uint8_t, kSha1DigestBytes>>
ParseHexSha1(std::string_view hex) noexcept
{
    if (hex.size() != kSha1DigestBytes * 2U)
    {
        return std::nullopt;
    }
    auto nibble = [](char ch) noexcept -> int
    {
        if (ch >= '0' && ch <= '9')
        {
            return ch - '0';
        }
        if (ch >= 'a' && ch <= 'f')
        {
            return 10 + (ch - 'a');
        }
        if (ch >= 'A' && ch <= 'F')
        {
            return 10 + (ch - 'A');
        }
        return -1;
    };
    std::array<std::uint8_t, kSha1DigestBytes> out{};
    for (std::size_t i = 0; i < kSha1DigestBytes; ++i)
    {
        const int hi = nibble(hex[i * 2U]);
        const int lo = nibble(hex[(i * 2U) + 1U]);
        if (hi < 0 || lo < 0)
        {
            return std::nullopt;
        }
        out[i] = static_cast<std::uint8_t>((hi << 4) | lo);
    }
    return out;
}

void CopyCString(char* dst, std::size_t dst_len, std::string_view value) noexcept
{
    if (dst == nullptr || dst_len == 0U)
    {
        return;
    }
    const std::size_t n = std::min(value.size(), dst_len - 1U);
    if (n > 0U)
    {
        std::memcpy(dst, value.data(), n);
    }
    dst[n] = '\0';
}

void SetError(char* err_buf, std::size_t err_buf_len, std::string_view msg) noexcept
{
    CopyCString(err_buf, err_buf_len, msg);
}

std::string FormatMb(std::uint64_t bytes)
{
    constexpr std::uint64_t kOneMb = 1024ULL * 1024ULL;
    return bytes < kOneMb ? std::format("{} B", bytes)
                          : std::format("{} MB", (bytes + (kOneMb / 2ULL)) / kOneMb);
}

std::uint64_t TotalRedumpBytes() noexcept
{
    std::uint64_t total = 0ULL;
    for (const RedumpTrack& track : kRedumpTracks)
    {
        total += track.size;
    }
    return total;
}

bool EndsWithIgnoreCase(std::string_view text, std::string_view suffix) noexcept
{
    return text.size() >= suffix.size() &&
           core::EqualsIgnoreCaseAscii(text.substr(text.size() - suffix.size()), suffix);
}

bool IsCueFile(std::string_view name) noexcept
{
    return EndsWithIgnoreCase(name, ".cue");
}

bool IsZipFile(std::string_view name) noexcept
{
    return EndsWithIgnoreCase(name, ".zip");
}

int SingleImageRank(std::string_view name) noexcept
{
    for (std::size_t i = 0; i < kSingleImageExts.size(); ++i)
    {
        if (EndsWithIgnoreCase(name, kSingleImageExts[i]))
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

bool IsSupportedSingleImage(std::string_view name) noexcept
{
    return SingleImageRank(name) >= 0;
}

std::string_view SingleImageFormat(std::string_view name) noexcept
{
    if (EndsWithIgnoreCase(name, ".iso"))
    {
        return "ISO";
    }
    if (EndsWithIgnoreCase(name, ".img"))
    {
        return "IMG";
    }
    return EndsWithIgnoreCase(name, ".bfs") ? "BFS" : "BIN";
}

bool IsCancelled(const bof3_android_disc_callbacks* cb) noexcept
{
    return cb != nullptr && cb->is_cancelled != nullptr && cb->is_cancelled(cb->user_data) != 0;
}

void ReportProgress(const bof3_android_disc_callbacks* cb, int index, int count,
                    const std::string& label, std::uint64_t done, std::uint64_t total) noexcept
{
    if (cb != nullptr && cb->on_progress != nullptr)
    {
        cb->on_progress(cb->user_data, index, count, label.c_str(), done, total);
    }
}

void RemoveTree(const fs::path& path) noexcept
{
    std::error_code ec;
    fs::remove_all(path, ec);
}

int OpenReadFd(const fs::path& path) noexcept
{
#if defined(_WIN32)
    return _open(path.string().c_str(), _O_RDONLY | _O_BINARY);
#else
    return ::open(path.string().c_str(), O_RDONLY);
#endif
}

void CloseFd(int fd) noexcept
{
    if (fd < 0)
    {
        return;
    }
#if defined(_WIN32)
    (void)_close(fd);
#else
    (void)::close(fd);
#endif
}

std::int64_t SeekFdPos(int fd, std::uint64_t offset) noexcept
{
    if (offset > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
    {
        return -1;
    }
#if defined(_WIN32)
    return _lseeki64(fd, static_cast<std::int64_t>(offset), SEEK_SET);
#else
    return ::lseek(fd, static_cast<off_t>(offset), SEEK_SET);
#endif
}

bool SeekFdStart(int fd) noexcept
{
    return SeekFdPos(fd, 0ULL) >= 0;
}

std::int64_t ReadFd(int fd, std::uint8_t* dst, std::size_t count) noexcept
{
    while (true)
    {
#if defined(_WIN32)
        const auto chunk =
            static_cast<unsigned>(std::min<std::size_t>(count, std::numeric_limits<int>::max()));
        const int n = _read(fd, dst, chunk);
#else
        const ssize_t n = ::read(fd, dst, count);
#endif
        if (n < 0 && errno == EINTR)
        {
            continue;
        }
        return static_cast<std::int64_t>(n);
    }
}

bool ReadExactFd(int fd, std::uint8_t* dst, std::size_t count) noexcept
{
    std::size_t got = 0U;
    while (got < count)
    {
        const std::int64_t n = ReadFd(fd, dst + got, count - got);
        if (n <= 0)
        {
            return false;
        }
        got += static_cast<std::size_t>(n);
    }
    return true;
}

std::optional<std::uint64_t> FileSizeFd(int fd) noexcept
{
#if defined(_WIN32)
    const std::int64_t end = _lseeki64(fd, 0, SEEK_END);
#else
    const off_t end = ::lseek(fd, 0, SEEK_END);
#endif
    return end < 0 ? std::nullopt : std::optional<std::uint64_t>(static_cast<std::uint64_t>(end));
}

bool SyncAndCloseFile(core::UniqueFile& file) noexcept
{
    if (!file)
    {
        return false;
    }
    const bool flush_ok = std::fflush(file.get()) == 0;
#if !defined(_WIN32)
    const bool sync_ok = ::fsync(::fileno(file.get())) == 0;
#else
    const bool sync_ok = _commit(_fileno(file.get())) == 0;
#endif
    file.reset();
    return flush_ok && sync_ok;
}

std::optional<std::vector<std::string>> SplitSafeRelParts(std::string_view raw_name,
                                                          bool reject_abs)
{
    std::string normalized(core::TrimAscii(raw_name));
    if (normalized.empty() || normalized.find('\0') != std::string::npos)
    {
        return std::nullopt;
    }
    std::ranges::replace(normalized, '\\', '/');
    const bool win_drive = normalized.size() >= 2U &&
                           std::isalpha(static_cast<unsigned char>(normalized[0])) != 0 &&
                           normalized[1] == ':';
    if (win_drive || (reject_abs && normalized.starts_with('/')))
    {
        return std::nullopt;
    }
    std::vector<std::string> parts;
    for (std::size_t start = 0U; start <= normalized.size();)
    {
        const std::size_t slash = normalized.find('/', start);
        const std::string_view part =
            slash == std::string_view::npos
                ? std::string_view(normalized).substr(start)
                : std::string_view(normalized).substr(start, slash - start);
        if (part == "..")
        {
            return std::nullopt;
        }
        if (!part.empty() && part != ".")
        {
            parts.emplace_back(part);
        }
        if (slash == std::string_view::npos)
        {
            break;
        }
        start = slash + 1U;
    }
    return parts;
}

std::optional<std::string> SafeCueLeafName(std::string_view raw_ref)
{
    const auto parts = SplitSafeRelParts(raw_ref, false);
    if (!parts || parts->empty())
    {
        return std::nullopt;
    }
    const std::string_view leaf = core::TrimAscii(parts->back());
    return (leaf.empty() || leaf == "." || leaf == "..") ? std::nullopt
                                                         : std::optional<std::string>(leaf);
}

std::optional<std::string> ValidateZipEntryPath(std::string_view raw_name, std::string& err)
{
    const auto parts = SplitSafeRelParts(raw_name, true);
    if (!parts)
    {
        err = raw_name.empty() ? "Unsafe archive entry name."
                               : std::format("Rejected unsafe path in zip archive: {}", raw_name);
        return std::nullopt;
    }
    std::string rel;
    for (std::size_t i = 0; i < parts->size(); ++i)
    {
        if (i > 0U)
        {
            rel += '/';
        }
        rel += (*parts)[i];
    }
    return rel;
}

std::vector<std::string> ParseCueTrackFilesFromText(std::string_view cue_content)
{
    std::vector<std::string> out;
    std::unordered_set<std::string> seen_lower;
    if (cue_content.starts_with("\xEF\xBB\xBF"))
    {
        cue_content.remove_prefix(3U);
    }
    for (std::size_t pos = 0U; pos < cue_content.size();)
    {
        const std::size_t eol = cue_content.find('\n', pos);
        const std::string_view raw_line = eol == std::string_view::npos
                                              ? cue_content.substr(pos)
                                              : cue_content.substr(pos, eol - pos);
        pos = eol == std::string_view::npos ? cue_content.size() : eol + 1U;
        const std::string_view line = core::TrimAscii(raw_line);
        if (line.size() < 5U || !core::StartsWithIgnoreCaseAscii(line, "FILE") ||
            (line[4] != ' ' && line[4] != '\t'))
        {
            continue;
        }
        const std::string_view rest = core::TrimAscii(line.substr(4U));
        std::string_view raw_ref;
        if (rest.starts_with('"'))
        {
            const std::size_t end_quote = rest.find('"', 1U);
            if (end_quote == std::string_view::npos || end_quote <= 1U)
            {
                continue;
            }
            raw_ref = rest.substr(1U, end_quote - 1U);
        }
        else
        {
            const std::size_t space = rest.find_first_of(" \t");
            raw_ref = space == std::string_view::npos ? rest : rest.substr(0U, space);
        }
        if (const auto leaf = SafeCueLeafName(raw_ref);
            leaf && seen_lower.insert(core::LowerAscii(*leaf)).second)
        {
            out.push_back(*leaf);
        }
    }
    return out;
}

template <typename ReadFn>
std::optional<std::vector<std::uint8_t>> ReadBounded(ReadFn&& read_fn, std::size_t max_bytes,
                                                     std::string_view label, std::string& err)
{
    std::vector<std::uint8_t> out;
    std::array<std::uint8_t, 8192> buf{};
    while (true)
    {
        const std::int64_t n = read_fn(buf.data(), buf.size());
        if (n < 0)
        {
            err = std::format("Cannot read {}", label);
            return std::nullopt;
        }
        if (n == 0)
        {
            break;
        }
        const auto got = static_cast<std::size_t>(n);
        if (out.size() + got > max_bytes)
        {
            err = std::format("File is too large: {}", label);
            return std::nullopt;
        }
        out.insert(out.end(), buf.data(), buf.data() + got);
    }
    return out;
}

std::optional<std::vector<std::uint8_t>> ReadBoundedFd(int fd, std::size_t max_bytes,
                                                       std::string_view label, std::string& err)
{
    (void)SeekFdStart(fd);
    return ReadBounded([fd](std::uint8_t* dst, std::size_t cap) { return ReadFd(fd, dst, cap); },
                       max_bytes, label, err);
}

std::optional<std::vector<std::uint8_t>> ReadBoundedFile(const fs::path& path,
                                                         std::size_t max_bytes, std::string& err)
{
    core::UniqueFile file(std::fopen(path.string().c_str(), "rb"));
    if (!file)
    {
        err = std::format("Cannot open {}", path.filename().string());
        return std::nullopt;
    }
    return ReadBounded(
        [&file](std::uint8_t* dst, std::size_t cap) -> std::int64_t
        {
            const std::size_t n = std::fread(dst, 1U, cap, file.get());
            if (n == 0U && std::ferror(file.get()) != 0)
            {
                return -1;
            }
            return static_cast<std::int64_t>(n);
        },
        max_bytes, path.filename().string(), err);
}

template <typename ReadFn>
bool StreamCopy(ReadFn&& read_fn, std::FILE* out, std::uint64_t max_bytes, std::uint64_t size_limit,
                Sha1State* sha1, int index, int count, const std::string& label,
                std::uint64_t base_done, std::uint64_t total_bytes,
                const bof3_android_disc_callbacks* cb, std::string_view cancel_msg,
                std::uint64_t& out_copied, std::string& err)
{
    std::vector<std::uint8_t> buf(kIoBufferBytes);
    std::uint64_t done = 0ULL;
    std::uint64_t next_report = 0ULL;
    ReportProgress(cb, index, count, label, base_done, total_bytes);
    while (size_limit == 0ULL || done < size_limit)
    {
        if (IsCancelled(cb))
        {
            err = std::string(cancel_msg);
            return false;
        }
        const std::size_t want =
            size_limit > 0ULL
                ? static_cast<std::size_t>(std::min<std::uint64_t>(size_limit - done, buf.size()))
                : buf.size();
        const std::int64_t n = read_fn(buf.data(), want);
        if (n < 0)
        {
            err = std::format("Read failed for {}", label);
            return false;
        }
        if (n == 0)
        {
            break;
        }
        const auto got = static_cast<std::size_t>(n);
        if (max_bytes > 0ULL && done + got > max_bytes)
        {
            err = "Archive exceeds maximum supported size.";
            return false;
        }
        if (sha1 != nullptr)
        {
            sha1->Update({buf.data(), got});
        }
        if (out != nullptr && std::fwrite(buf.data(), 1U, got, out) != got)
        {
            err = std::format("Write failed for {}", label);
            return false;
        }
        done += got;
        if (done >= next_report || (size_limit > 0ULL && done == size_limit))
        {
            const std::uint64_t prog_total = total_bytes > 0ULL ? total_bytes : done;
            ReportProgress(cb, index, count, label, base_done + done, prog_total);
            next_report = done + kProgressStepBytes;
        }
    }
    out_copied = done;
    return true;
}

std::unordered_map<std::string, fs::path> IndexDirectoryFiles(const fs::path& dir)
{
    std::unordered_map<std::string, fs::path> map;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir, ec))
    {
        if (ec)
        {
            break;
        }
        std::error_code file_ec;
        if (entry.is_regular_file(file_ec))
        {
            map.emplace(core::LowerAscii(entry.path().filename().string()), entry.path());
        }
    }
    return map;
}

std::optional<fs::path> FindPrimaryDiscFile(const fs::path& dir)
{
    std::error_code ec;
    if (!fs::is_directory(dir, ec))
    {
        return std::nullopt;
    }
    std::vector<fs::path> cues, images;
    for (const auto& entry : fs::directory_iterator(dir, ec))
    {
        if (ec)
        {
            break;
        }
        std::error_code file_ec;
        if (!entry.is_regular_file(file_ec))
        {
            continue;
        }
        const std::string name = entry.path().filename().string();
        if (IsCueFile(name))
        {
            cues.push_back(entry.path());
        }
        else if (IsSupportedSingleImage(name))
        {
            images.push_back(entry.path());
        }
    }
    if (!cues.empty())
    {
        std::ranges::sort(cues,
                          [](const fs::path& a, const fs::path& b)
                          {
                              return core::LowerAscii(a.filename().string()) <
                                     core::LowerAscii(b.filename().string());
                          });
        for (const fs::path& cue : cues)
        {
            if (core::EqualsIgnoreCaseAscii(cue.filename().string(), kRedumpTracks[0].name))
            {
                return cue;
            }
        }
        return cues.front();
    }
    if (!images.empty())
    {
        std::ranges::sort(images,
                          [](const fs::path& a, const fs::path& b)
                          {
                              const std::string an = a.filename().string();
                              const std::string bn = b.filename().string();
                              const int ar = SingleImageRank(an);
                              const int br = SingleImageRank(bn);
                              return ar != br ? ar < br
                                              : core::LowerAscii(an) < core::LowerAscii(bn);
                          });
        return images.front();
    }
    return std::nullopt;
}

bool VerifyRedumpStream(const RedumpTrack& track, int fd, std::FILE* out, int index, int count,
                        std::uint64_t base_done, std::uint64_t total_bytes,
                        const bof3_android_disc_callbacks* cb, std::string& err)
{
    const auto expected_hash = ParseHexSha1(track.sha1_hex);
    if (!expected_hash)
    {
        err = "Internal Redump manifest error.";
        return false;
    }
    (void)SeekFdStart(fd);
    Sha1State sha1;
    std::uint64_t read_total = 0ULL;
    const std::string label(track.name);
    if (!StreamCopy([fd](std::uint8_t* dst, std::size_t cap) { return ReadFd(fd, dst, cap); }, out,
                    0ULL, track.size, &sha1, index, count, label, base_done, total_bytes, cb,
                    "Import cancelled.", read_total, err))
    {
        return false;
    }
    if (read_total != track.size)
    {
        err = std::format("Wrong size for {} (expected {} bytes, got {} bytes).", track.name,
                          track.size, read_total);
        return false;
    }
    std::uint8_t extra = 0U;
    if (ReadFd(fd, &extra, 1U) > 0)
    {
        err = std::format("Wrong size for {} (file is larger than expected {} bytes).", track.name,
                          track.size);
        return false;
    }
    if (sha1.Finalize() != *expected_hash)
    {
        err = std::format("Checksum mismatch for {}. Please select the Redump US disc image.",
                          track.name);
        return false;
    }
    return true;
}

bool VerifySingleFile(const fs::path& path, int index, int count, std::uint64_t base_done,
                      std::uint64_t total_bytes, const bof3_android_disc_callbacks* cb,
                      std::string& err)
{
    std::error_code ec;
    const std::uint64_t size = fs::is_regular_file(path, ec) ? fs::file_size(path, ec) : 0ULL;
    if (ec || size == 0ULL)
    {
        err = std::format("Disc file is missing or empty: {}", path.filename().string());
        return false;
    }
    core::UniqueFile file(std::fopen(path.string().c_str(), "rb"));
    if (!file)
    {
        err = std::format("Cannot open {}", path.filename().string());
        return false;
    }
    std::uint64_t read_total = 0ULL;
    const std::string label = path.filename().string();
    const bool ok = StreamCopy(
        [&file](std::uint8_t* dst, std::size_t cap) -> std::int64_t
        {
            const std::size_t n = std::fread(dst, 1U, cap, file.get());
            if (n == 0U && std::ferror(file.get()) != 0)
            {
                return -1;
            }
            return static_cast<std::int64_t>(n);
        },
        nullptr, 0ULL, 0ULL, nullptr, index, count, label, base_done, total_bytes, cb,
        "Verification cancelled.", read_total, err);
    if (!ok)
    {
        return false;
    }
    if (read_total == 0ULL)
    {
        err = std::format("Disc file is empty: {}", label);
        return false;
    }
    return true;
}

bool CopyFdNonEmpty(int fd, const fs::path& dest, int index, int count, const std::string& label,
                    const bof3_android_disc_callbacks* cb, std::string& err)
{
    (void)SeekFdStart(fd);
    core::UniqueFile out(std::fopen(dest.string().c_str(), "wb"));
    if (!out)
    {
        err = std::format("Cannot write {}", label);
        return false;
    }
    std::uint64_t copied = 0ULL;
    if (!StreamCopy([fd](std::uint8_t* dst, std::size_t cap) { return ReadFd(fd, dst, cap); },
                    out.get(), 0ULL, 0ULL, nullptr, index, count, label, 0ULL, 0ULL, cb,
                    "Import cancelled.", copied, err))
    {
        return false;
    }
    if (!SyncAndCloseFile(out))
    {
        err = std::format("Failed to finalize {}", label);
        return false;
    }
    if (copied == 0ULL)
    {
        err = std::format("File is empty: {}", label);
        return false;
    }
    ReportProgress(cb, index, count, label, copied, copied);
    return true;
}

template <typename BodyFn>
bool RunStagingImport(const fs::path& files_dir, const bof3_android_disc_callbacks* cb,
                      std::string& err, BodyFn&& body)
{
    const fs::path staging = files_dir / kStagingDir;
    RemoveTree(staging);
    std::error_code ec;
    fs::create_directories(staging, ec);
    if (ec || !fs::is_directory(staging, ec))
    {
        err = "Cannot create the import folder.";
        return false;
    }
    bool swapped = false;
    const auto cleanup = core::MakeScopeExit(
        [&swapped, &staging]() noexcept
        {
            if (!swapped)
            {
                RemoveTree(staging);
            }
        });
    if (!body(staging))
    {
        return false;
    }
    if (IsCancelled(cb))
    {
        err = "Import cancelled.";
        return false;
    }
    const fs::path target = files_dir / kDiscDir;
    const fs::path backup = files_dir / kBackupDir;
    RemoveTree(backup);
    bool backed_up = false;
    if (fs::exists(target, ec))
    {
        fs::rename(target, backup, ec);
        if (ec)
        {
            err = "Cannot replace the existing disc folder.";
            return false;
        }
        backed_up = true;
    }
    fs::rename(staging, target, ec);
    if (ec)
    {
        if (backed_up)
        {
            std::error_code restore_ec;
            fs::rename(backup, target, restore_ec);
            if (restore_ec)
            {
                err = "Cannot finish the import or restore the previous disc.";
                return false;
            }
        }
        err = "Cannot finish the import.";
        return false;
    }
    RemoveTree(backup);
    swapped = true;
    return true;
}

struct OwnedEntry
{
    std::string name;
    std::string parent_id;
    int depth = 0;
    int fd = -1;
};

struct PlannedTrack
{
    const OwnedEntry* entry = nullptr;
    std::string target_name;
};

std::unordered_map<std::string, const OwnedEntry*>
MatchRedumpGroup(std::span<const OwnedEntry* const> group)
{
    std::unordered_map<std::string, const OwnedEntry*> exact, lower;
    for (const OwnedEntry* entry : group)
    {
        if (entry == nullptr)
        {
            continue;
        }
        for (const RedumpTrack& track : kRedumpTracks)
        {
            const std::string key(track.name);
            if (entry->name == track.name)
            {
                exact.emplace(key, entry);
            }
            else if (core::EqualsIgnoreCaseAscii(entry->name, track.name))
            {
                lower.emplace(key, entry);
            }
        }
    }
    for (const auto& [k, v] : exact)
    {
        lower[k] = v;
    }
    return lower;
}

std::unordered_map<std::string, const OwnedEntry*>
MatchRedumpEntries(const std::vector<OwnedEntry>& entries)
{
    std::map<std::string, std::vector<const OwnedEntry*>> by_parent;
    std::vector<const OwnedEntry*> all;
    all.reserve(entries.size());
    for (const OwnedEntry& entry : entries)
    {
        by_parent[entry.parent_id].push_back(&entry);
        all.push_back(&entry);
    }
    for (const auto& [_, group] : by_parent)
    {
        auto match = MatchRedumpGroup(group);
        if (match.size() == kRedumpTracks.size())
        {
            return match;
        }
    }
    return MatchRedumpGroup(all);
}

std::optional<std::vector<PlannedTrack>> ResolveCueTracks(const OwnedEntry& cue_entry,
                                                          const std::vector<std::string>& refs,
                                                          const std::vector<OwnedEntry>& entries)
{
    std::unordered_map<std::string, const OwnedEntry*> same_dir, anywhere;
    for (const OwnedEntry& entry : entries)
    {
        const std::string lower = core::LowerAscii(entry.name);
        anywhere.emplace(lower, &entry);
        if (entry.parent_id == cue_entry.parent_id)
        {
            same_dir.emplace(lower, &entry);
        }
    }
    std::vector<PlannedTrack> resolved;
    resolved.reserve(refs.size());
    for (const std::string& ref : refs)
    {
        const std::string lower = core::LowerAscii(ref);
        const auto it = same_dir.find(lower);
        const auto any_it = anywhere.find(lower);
        const OwnedEntry* match = it != same_dir.end()
                                      ? it->second
                                      : (any_it != anywhere.end() ? any_it->second : nullptr);
        if (match == nullptr)
        {
            return std::nullopt;
        }
        resolved.push_back({.entry = match, .target_name = ref});
    }
    return resolved;
}

bool EnsureInsideRoot(const fs::path& root_canon, const fs::path& candidate,
                      std::string_view raw_name, std::string& err)
{
    std::error_code ec;
    const fs::path canon = fs::weakly_canonical(candidate, ec);
    const std::string root_str = root_canon.generic_string();
    const std::string prefix = root_str.ends_with('/') ? root_str : root_str + '/';
    if (ec || !canon.generic_string().starts_with(prefix))
    {
        err = std::format("Rejected unsafe path in zip archive: {}", raw_name);
        return false;
    }
    return true;
}

struct ZipEntryMeta
{
    std::string name;
    std::uint16_t flags = 0U;
    std::uint16_t method = 0U;
    std::uint64_t comp_size = 0ULL;
    std::uint64_t uncomp_size = 0ULL;
    std::uint64_t local_header_offset = 0ULL;
    std::uint32_t ext_attr = 0U;
};

bool InflateZipEntry(int zip_fd, const ZipEntryMeta& meta, const fs::path& dest,
                     std::uint64_t& total_extracted, const bof3_android_disc_callbacks* cb,
                     std::string& err)
{
    std::array<std::uint8_t, 30> lfh{};
    if (SeekFdPos(zip_fd, meta.local_header_offset) < 0 ||
        !ReadExactFd(zip_fd, lfh.data(), lfh.size()) ||
        core::ReadLe32(lfh.data()) != kSigLocalHeader)
    {
        err = "Invalid local header in zip archive.";
        return false;
    }
    const std::uint64_t data_offset = meta.local_header_offset + 30ULL +
                                      core::ReadLe16(lfh.data() + 26U) +
                                      core::ReadLe16(lfh.data() + 28U);
    if (SeekFdPos(zip_fd, data_offset) < 0)
    {
        err = "Failed to seek to zip entry data.";
        return false;
    }
    core::UniqueFile out(std::fopen(dest.string().c_str(), "wb"));
    if (!out)
    {
        err = "Cannot write extracted archive entry.";
        return false;
    }
    const std::string label = dest.filename().string();
    std::vector<std::uint8_t> in_buf(kZipBufferBytes);
    std::uint64_t comp_rem = meta.comp_size;
    std::uint64_t entry_bytes = 0ULL;
    std::uint64_t next_report = 0ULL;
    const auto emit_bytes = [&](const std::uint8_t* ptr, std::size_t len) -> bool
    {
        total_extracted += len;
        entry_bytes += len;
        if (total_extracted > kMaxZipBytes)
        {
            err = "Archive exceeds maximum supported size.";
            return false;
        }
        if (std::fwrite(ptr, 1U, len, out.get()) != len)
        {
            err = "Write failed while extracting zip archive.";
            return false;
        }
        if (entry_bytes >= next_report)
        {
            ReportProgress(cb, 1, 1, label, total_extracted, total_extracted);
            next_report = entry_bytes + kProgressStepBytes;
        }
        return true;
    };

    if (meta.method == 0U)
    {
        while (comp_rem > 0ULL)
        {
            if (IsCancelled(cb))
            {
                err = "Import cancelled.";
                return false;
            }
            const auto want =
                static_cast<std::size_t>(std::min<std::uint64_t>(comp_rem, in_buf.size()));
            const std::int64_t n = ReadFd(zip_fd, in_buf.data(), want);
            if (n <= 0)
            {
                err = "Unexpected end of zip archive.";
                return false;
            }
            comp_rem -= static_cast<std::uint64_t>(n);
            if (!emit_bytes(in_buf.data(), static_cast<std::size_t>(n)))
            {
                return false;
            }
        }
    }
    else if (meta.method == 8U)
    {
        z_stream zs{};
        if (inflateInit2(&zs, -MAX_WBITS) != Z_OK)
        {
            err = "Failed to initialize zlib inflate.";
            return false;
        }
        const auto cleanup = core::MakeScopeExit([&zs]() noexcept { (void)inflateEnd(&zs); });
        std::vector<std::uint8_t> out_buf(kZipBufferBytes);
        int rc = Z_OK;
        while (rc != Z_STREAM_END)
        {
            if (IsCancelled(cb))
            {
                err = "Import cancelled.";
                return false;
            }
            if (zs.avail_in == 0U && comp_rem > 0ULL)
            {
                const auto want =
                    static_cast<std::size_t>(std::min<std::uint64_t>(comp_rem, in_buf.size()));
                const std::int64_t n = ReadFd(zip_fd, in_buf.data(), want);
                if (n <= 0)
                {
                    err = "Unexpected end of compressed zip entry.";
                    return false;
                }
                zs.next_in = in_buf.data();
                zs.avail_in = static_cast<uInt>(n);
                comp_rem -= static_cast<std::uint64_t>(n);
            }
            zs.next_out = out_buf.data();
            zs.avail_out = static_cast<uInt>(out_buf.size());
            rc = inflate(&zs, Z_NO_FLUSH);
            if (rc != Z_OK && rc != Z_STREAM_END)
            {
                err = "Corrupt deflate stream in zip archive.";
                return false;
            }
            const std::size_t produced = out_buf.size() - zs.avail_out;
            if (produced > 0U && !emit_bytes(out_buf.data(), produced))
            {
                return false;
            }
            if (rc != Z_STREAM_END && zs.avail_in == 0U && comp_rem == 0ULL && produced == 0U)
            {
                err = "Truncated deflate stream in zip archive.";
                return false;
            }
        }
    }
    else
    {
        err = "Unsupported compression method in zip archive.";
        return false;
    }

    if (!SyncAndCloseFile(out))
    {
        err = "Failed to finalize extracted archive entry.";
        return false;
    }
    return true;
}

bool ImportUniversal(const fs::path& files_dir, const std::vector<OwnedEntry>& entries,
                     bool allow_zip, const bof3_android_disc_callbacks* cb, std::string& err);

bool ImportFromZipFd(const fs::path& files_dir, int raw_zip_fd,
                     const bof3_android_disc_callbacks* cb, std::string& err)
{
    const fs::path extract_dir = files_dir / kZipTempDir;
    RemoveTree(extract_dir);
    std::error_code ec;
    fs::create_directories(extract_dir, ec);
    if (ec || !fs::is_directory(extract_dir, ec))
    {
        err = "Cannot create temporary archive folder.";
        return false;
    }
    const auto cleanup_dir =
        core::MakeScopeExit([&extract_dir]() noexcept { RemoveTree(extract_dir); });
    const fs::path extract_canon = fs::weakly_canonical(extract_dir, ec);
    if (ec)
    {
        err = "Cannot resolve temporary archive folder.";
        return false;
    }

    int zip_fd = raw_zip_fd;
    int spill_fd = -1;
    const auto close_spill = core::MakeScopeExit([&spill_fd]() noexcept { CloseFd(spill_fd); });

    auto file_size = FileSizeFd(zip_fd);
    if (!file_size)
    {
        const fs::path spill_path = extract_canon / ".archive.zip";
        core::UniqueFile spill(std::fopen(spill_path.string().c_str(), "wb"));
        std::uint64_t written = 0ULL;
        if (!spill ||
            !StreamCopy([raw_zip_fd](std::uint8_t* dst, std::size_t cap)
                        { return ReadFd(raw_zip_fd, dst, cap); }, spill.get(), kMaxZipBytes, 0ULL,
                        nullptr, 1, 1, ".archive.zip", 0ULL, 0ULL, cb, "Import cancelled.", written,
                        err) ||
            !SyncAndCloseFile(spill))
        {
            if (err.empty())
            {
                err = "Cannot buffer non-seekable zip stream.";
            }
            return false;
        }
        spill_fd = OpenReadFd(spill_path);
        if (spill_fd < 0)
        {
            err = "Cannot reopen buffered zip stream.";
            return false;
        }
        zip_fd = spill_fd;
        file_size = FileSizeFd(zip_fd);
    }

    if (!file_size || *file_size < 22ULL)
    {
        err = "Invalid or truncated zip archive.";
        return false;
    }
    const std::uint64_t tail_len = std::min<std::uint64_t>(*file_size, 65535ULL + 22ULL);
    std::vector<std::uint8_t> tail(static_cast<std::size_t>(tail_len));
    if (SeekFdPos(zip_fd, *file_size - tail_len) < 0 ||
        !ReadExactFd(zip_fd, tail.data(), tail.size()))
    {
        err = "Failed reading zip trailer.";
        return false;
    }
    std::optional<std::size_t> eocd_pos;
    for (std::size_t i = tail.size() - 22U + 1U; i-- > 0U;)
    {
        if (core::ReadLe32(tail.data() + i) == kSigEocd &&
            i + 22U + core::ReadLe16(tail.data() + i + 20U) == tail.size())
        {
            eocd_pos = i;
            break;
        }
    }
    if (!eocd_pos)
    {
        err = "ZIP end-of-central-directory record not found.";
        return false;
    }
    const std::uint8_t* eocd = tail.data() + *eocd_pos;
    const std::uint16_t cd_count = core::ReadLe16(eocd + 10U);
    const std::uint32_t cd_size = core::ReadLe32(eocd + 12U);
    const std::uint32_t cd_offset = core::ReadLe32(eocd + 16U);
    if (cd_count == 0U || cd_count > kMaxZipEntries ||
        static_cast<std::uint64_t>(cd_offset) + cd_size > *file_size)
    {
        err = cd_count == 0U
                  ? "ZIP archive is empty."
                  : (cd_count > kMaxZipEntries ? "Archive contains too many entries."
                                               : "ZIP central directory is out of bounds.");
        return false;
    }
    std::vector<std::uint8_t> cd(cd_size);
    if (SeekFdPos(zip_fd, cd_offset) < 0 || !ReadExactFd(zip_fd, cd.data(), cd.size()))
    {
        err = "Failed reading zip central directory.";
        return false;
    }

    std::vector<ZipEntryMeta> metas;
    metas.reserve(cd_count);
    std::size_t off = 0U;
    for (std::uint16_t i = 0U; i < cd_count; ++i)
    {
        if (off + 46U > cd.size() || core::ReadLe32(cd.data() + off) != kSigCentralHeader)
        {
            err = "Corrupt zip central directory.";
            return false;
        }
        const std::uint8_t* hdr = cd.data() + off;
        const std::uint16_t name_len = core::ReadLe16(hdr + 28U);
        const std::uint16_t extra_len = core::ReadLe16(hdr + 30U);
        const std::uint16_t comment_len = core::ReadLe16(hdr + 32U);
        const std::size_t next_off = off + 46U + name_len + extra_len + comment_len;
        if (next_off > cd.size())
        {
            err = "Truncated zip central directory entry.";
            return false;
        }
        metas.push_back({.name = std::string(reinterpret_cast<const char*>(hdr + 46U), name_len),
                         .flags = core::ReadLe16(hdr + 8U),
                         .method = core::ReadLe16(hdr + 10U),
                         .comp_size = core::ReadLe32(hdr + 20U),
                         .uncomp_size = core::ReadLe32(hdr + 24U),
                         .local_header_offset = core::ReadLe32(hdr + 42U),
                         .ext_attr = core::ReadLe32(hdr + 38U)});
        off = next_off;
    }

    std::vector<int> opened_fds;
    const auto close_extracted = core::MakeScopeExit(
        [&opened_fds]() noexcept
        {
            for (const int fd : opened_fds)
            {
                CloseFd(fd);
            }
        });
    std::vector<OwnedEntry> extracted;
    std::uint64_t total_extracted = 0ULL;
    for (const ZipEntryMeta& meta : metas)
    {
        if (IsCancelled(cb))
        {
            err = "Import cancelled.";
            return false;
        }
        if ((meta.flags & 0x0001U) != 0U)
        {
            err = "Encrypted zip archives are not supported.";
            return false;
        }
        if (((meta.ext_attr >> 16U) & 0xF000U) == 0xA000U)
        {
            err = std::format("Rejected symlink in zip archive: {}", meta.name);
            return false;
        }
        const auto safe_rel = ValidateZipEntryPath(meta.name, err);
        if (!safe_rel)
        {
            return false;
        }
        if (safe_rel->empty() || meta.name.ends_with('/') || meta.name.ends_with('\\'))
        {
            continue;
        }
        const std::size_t first_slash = safe_rel->find('/');
        if (std::string_view(*safe_rel).substr(0U, first_slash) == "__MACOSX")
        {
            continue;
        }
        const fs::path dest = extract_canon / *safe_rel;
        if (!EnsureInsideRoot(extract_canon, dest, meta.name, err))
        {
            return false;
        }
        if (meta.uncomp_size > kMaxZipBytes || total_extracted + meta.uncomp_size > kMaxZipBytes)
        {
            err = "Archive exceeds maximum supported size.";
            return false;
        }
        fs::create_directories(dest.parent_path(), ec);
        if (ec || !InflateZipEntry(zip_fd, meta, dest, total_extracted, cb, err))
        {
            if (err.empty())
            {
                err = "Cannot create folder for archive entry.";
            }
            return false;
        }
        const std::size_t last_slash = safe_rel->rfind('/');
        const std::string parent_rel =
            last_slash == std::string::npos ? std::string{} : safe_rel->substr(0U, last_slash);
        const int depth =
            parent_rel.empty() ? 0 : 1 + static_cast<int>(std::ranges::count(parent_rel, '/'));
        if (depth <= kMaxScanDepth && !IsZipFile(dest.filename().string()))
        {
            const int efd = OpenReadFd(dest);
            if (efd < 0)
            {
                err = "Cannot reopen extracted archive entry.";
                return false;
            }
            opened_fds.push_back(efd);
            extracted.push_back({.name = dest.filename().string(),
                                 .parent_id = parent_rel,
                                 .depth = depth,
                                 .fd = efd});
        }
    }
    if (extracted.empty())
    {
        err = "ZIP archive contains no supported disc files.";
        return false;
    }
    return ImportUniversal(files_dir, extracted, false, cb, err);
}

bool ImportRedump(const fs::path& files_dir,
                  const std::unordered_map<std::string, const OwnedEntry*>& matches,
                  const bof3_android_disc_callbacks* cb, std::string& err)
{
    return RunStagingImport(
        files_dir, cb, err,
        [&](const fs::path& staging)
        {
            const std::uint64_t expected_total = TotalRedumpBytes();
            std::uint64_t done_before = 0ULL;
            for (std::size_t i = 0; i < kRedumpTracks.size(); ++i)
            {
                if (IsCancelled(cb))
                {
                    err = "Import cancelled.";
                    return false;
                }
                const RedumpTrack& track = kRedumpTracks[i];
                const auto it = matches.find(std::string(track.name));
                if (it == matches.end() || it->second == nullptr || it->second->fd < 0)
                {
                    err = std::format("Missing {}", track.name);
                    return false;
                }
                core::UniqueFile out(std::fopen((staging / track.name).string().c_str(), "wb"));
                if (!out)
                {
                    err = std::format("Cannot write {}", track.name);
                    return false;
                }
                if (!VerifyRedumpStream(track, it->second->fd, out.get(), static_cast<int>(i + 1U),
                                        static_cast<int>(kRedumpTracks.size()), done_before,
                                        expected_total, cb, err))
                {
                    return false;
                }
                if (!SyncAndCloseFile(out))
                {
                    err = std::format("Failed to finalize {}", track.name);
                    return false;
                }
                done_before += track.size;
            }
            return true;
        });
}

bool ImportCustomCue(const fs::path& files_dir, const OwnedEntry& cue_entry,
                     const std::vector<std::uint8_t>& cue_bytes,
                     const std::vector<PlannedTrack>& tracks, const bof3_android_disc_callbacks* cb,
                     std::string& err)
{
    const auto cue_leaf = SafeCueLeafName(cue_entry.name);
    if (!cue_leaf)
    {
        err = std::format("Invalid filename: {}", cue_entry.name);
        return false;
    }
    return RunStagingImport(
        files_dir, cb, err,
        [&](const fs::path& staging)
        {
            core::UniqueFile out(std::fopen((staging / *cue_leaf).string().c_str(), "wb"));
            if (!out ||
                std::fwrite(cue_bytes.data(), 1U, cue_bytes.size(), out.get()) !=
                    cue_bytes.size() ||
                !SyncAndCloseFile(out))
            {
                err = std::format("Cannot write {}", *cue_leaf);
                return false;
            }
            const int total_files = static_cast<int>(tracks.size() + 1U);
            ReportProgress(cb, 1, total_files, *cue_leaf, cue_bytes.size(), cue_bytes.size());
            for (std::size_t i = 0; i < tracks.size(); ++i)
            {
                if (IsCancelled(cb))
                {
                    err = "Import cancelled.";
                    return false;
                }
                if (!CopyFdNonEmpty(tracks[i].entry->fd, staging / tracks[i].target_name,
                                    static_cast<int>(i + 2U), total_files, tracks[i].target_name,
                                    cb, err))
                {
                    return false;
                }
            }
            return true;
        });
}

bool ImportSingleImage(const fs::path& files_dir, const OwnedEntry& image,
                       const bof3_android_disc_callbacks* cb, std::string& err)
{
    const auto leaf = SafeCueLeafName(image.name);
    if (!leaf)
    {
        err = std::format("Invalid filename: {}", image.name);
        return false;
    }
    return RunStagingImport(
        files_dir, cb, err, [&](const fs::path& staging)
        { return CopyFdNonEmpty(image.fd, staging / *leaf, 1, 1, *leaf, cb, err); });
}

bool ImportUniversal(const fs::path& files_dir, const std::vector<OwnedEntry>& entries,
                     bool allow_zip, const bof3_android_disc_callbacks* cb, std::string& err)
{
    if (IsCancelled(cb))
    {
        err = "Import cancelled.";
        return false;
    }
    if (entries.empty())
    {
        err = "No supported disc files were found.";
        return false;
    }
    if (const auto redump = MatchRedumpEntries(entries); redump.size() == kRedumpTracks.size())
    {
        return ImportRedump(files_dir, redump, cb, err);
    }

    std::vector<const OwnedEntry*> cues;
    for (const OwnedEntry& entry : entries)
    {
        if (IsCueFile(entry.name))
        {
            cues.push_back(&entry);
        }
    }
    std::ranges::sort(cues,
                      [](const OwnedEntry* a, const OwnedEntry* b)
                      {
                          return a->depth != b->depth
                                     ? a->depth < b->depth
                                     : core::LowerAscii(a->name) < core::LowerAscii(b->name);
                      });
    std::string first_cue_err;
    for (const OwnedEntry* cue_entry : cues)
    {
        if (IsCancelled(cb))
        {
            err = "Import cancelled.";
            return false;
        }
        std::string local_err;
        const auto cue_bytes =
            ReadBoundedFd(cue_entry->fd, kMaxCueBytes, cue_entry->name, local_err);
        if (!cue_bytes || cue_bytes->empty())
        {
            if (first_cue_err.empty())
            {
                first_cue_err =
                    cue_bytes ? std::format("CUE sheet is empty: {}", cue_entry->name) : local_err;
            }
            continue;
        }
        const auto refs = ParseCueTrackFilesFromText(
            {reinterpret_cast<const char*>(cue_bytes->data()), cue_bytes->size()});
        if (refs.empty())
        {
            if (first_cue_err.empty())
            {
                first_cue_err = std::format("CUE sheet lists no FILE tracks: {}", cue_entry->name);
            }
            continue;
        }
        const auto resolved = ResolveCueTracks(*cue_entry, refs, entries);
        if (!resolved)
        {
            if (first_cue_err.empty())
            {
                first_cue_err =
                    std::format("Missing track file(s) referenced by {}", cue_entry->name);
            }
            continue;
        }
        return ImportCustomCue(files_dir, *cue_entry, *cue_bytes, *resolved, cb, err);
    }

    const OwnedEntry* best_image = nullptr;
    int best_rank = std::numeric_limits<int>::max();
    for (const OwnedEntry& entry : entries)
    {
        const int rank = SingleImageRank(entry.name);
        if (rank >= 0 && (best_image == nullptr || entry.depth < best_image->depth ||
                          (entry.depth == best_image->depth && rank < best_rank) ||
                          (entry.depth == best_image->depth && rank == best_rank &&
                           core::LowerAscii(entry.name) < core::LowerAscii(best_image->name))))
        {
            best_image = &entry;
            best_rank = rank;
        }
    }
    if (best_image != nullptr)
    {
        return ImportSingleImage(files_dir, *best_image, cb, err);
    }

    if (allow_zip)
    {
        const OwnedEntry* best_zip = nullptr;
        for (const OwnedEntry& entry : entries)
        {
            if (IsZipFile(entry.name) &&
                (best_zip == nullptr || entry.depth < best_zip->depth ||
                 (entry.depth == best_zip->depth &&
                  core::LowerAscii(entry.name) < core::LowerAscii(best_zip->name))))
            {
                best_zip = &entry;
            }
        }
        if (best_zip != nullptr)
        {
            return ImportFromZipFd(files_dir, best_zip->fd, cb, err);
        }
    }

    err = !first_cue_err.empty()
              ? first_cue_err
              : "No supported disc image found (.cue+.bin, .iso, .img, .bin, .bfs, .zip).";
    return false;
}

bool VerifyRedumpInstalled(const fs::path& dir, const bof3_android_disc_callbacks* cb,
                           std::string& err)
{
    const std::uint64_t expected_total = TotalRedumpBytes();
    std::uint64_t done_before = 0ULL;
    for (std::size_t i = 0; i < kRedumpTracks.size(); ++i)
    {
        if (IsCancelled(cb))
        {
            err = "Verification cancelled.";
            return false;
        }
        const RedumpTrack& track = kRedumpTracks[i];
        const int fd = OpenReadFd(dir / track.name);
        if (fd < 0)
        {
            err = std::format("Missing {}", track.name);
            return false;
        }
        const auto close_fd = core::MakeScopeExit([fd]() noexcept { CloseFd(fd); });
        if (!VerifyRedumpStream(track, fd, nullptr, static_cast<int>(i + 1U),
                                static_cast<int>(kRedumpTracks.size()), done_before, expected_total,
                                cb, err))
        {
            return false;
        }
        done_before += track.size;
    }
    return true;
}

bool VerifyCustomCueInstalled(const fs::path& dir, const fs::path& cue_path,
                              const bof3_android_disc_callbacks* cb, std::string& err)
{
    std::error_code ec;
    if (!fs::is_regular_file(cue_path, ec) || fs::file_size(cue_path, ec) == 0ULL)
    {
        err = std::format("CUE sheet is empty: {}", cue_path.filename().string());
        return false;
    }
    const auto cue_bytes = ReadBoundedFile(cue_path, kMaxCueBytes, err);
    if (!cue_bytes)
    {
        return false;
    }
    const auto refs = ParseCueTrackFilesFromText(
        {reinterpret_cast<const char*>(cue_bytes->data()), cue_bytes->size()});
    if (refs.empty())
    {
        err = std::format("CUE sheet lists no FILE tracks: {}", cue_path.filename().string());
        return false;
    }
    const auto by_lower = IndexDirectoryFiles(dir);
    std::vector<fs::path> files_to_check{cue_path};
    std::uint64_t total_bytes = cue_bytes->size();
    for (const std::string& ref : refs)
    {
        const auto it = by_lower.find(core::LowerAscii(ref));
        std::error_code file_ec;
        if (it == by_lower.end() || !fs::is_regular_file(it->second, file_ec))
        {
            err = std::format("Missing track referenced by CUE: {}", ref);
            return false;
        }
        const std::uint64_t len = fs::file_size(it->second, file_ec);
        if (file_ec || len == 0ULL)
        {
            err = std::format("Track file is empty: {}", it->second.filename().string());
            return false;
        }
        files_to_check.push_back(it->second);
        total_bytes += len;
    }
    std::uint64_t done = 0ULL;
    for (std::size_t i = 0; i < files_to_check.size(); ++i)
    {
        if (!VerifySingleFile(files_to_check[i], static_cast<int>(i + 1U),
                              static_cast<int>(files_to_check.size()), done, total_bytes, cb, err))
        {
            return false;
        }
        done += fs::file_size(files_to_check[i], ec);
    }
    return true;
}

void FillStatus(bof3_android_disc_status* out, int installed, int redump_exact,
                std::string_view format_label, std::string_view primary_name, int present_tracks,
                int total_tracks, std::uint64_t installed_bytes, std::uint64_t expected_bytes,
                std::string_view summary) noexcept
{
    std::memset(out, 0, sizeof(*out));
    out->installed = installed;
    out->redump_exact = redump_exact;
    out->present_tracks = present_tracks;
    out->total_tracks = total_tracks;
    out->installed_bytes = installed_bytes;
    out->expected_bytes = expected_bytes;
    CopyCString(out->format_label, sizeof(out->format_label), format_label);
    CopyCString(out->primary_name, sizeof(out->primary_name), primary_name);
    CopyCString(out->summary, sizeof(out->summary), summary);
}

} // namespace

extern "C"
{
    // NOLINTBEGIN(readability-identifier-naming)

    int bof3_android_disc_inspect(const char* files_dir, bof3_android_disc_status* out_status)
    {
        if (files_dir == nullptr || out_status == nullptr)
        {
            return -EINVAL;
        }
        const fs::path dir = fs::path(files_dir) / kDiscDir;
        const int total_tracks = static_cast<int>(kRedumpTracks.size());
        const std::uint64_t expected = TotalRedumpBytes();
        std::error_code ec;
        if (!fs::is_directory(dir, ec))
        {
            FillStatus(out_status, 0, 0, "None", "", 0, total_tracks, 0ULL, expected,
                       "No disc image installed yet.");
            return 0;
        }

        int redump_present = 0, redump_exact = 0;
        std::uint64_t redump_bytes = 0ULL;
        for (const RedumpTrack& track : kRedumpTracks)
        {
            const fs::path path = dir / track.name;
            if (!fs::is_regular_file(path, ec))
            {
                continue;
            }
            ++redump_present;
            const std::uint64_t len = fs::file_size(path, ec);
            if (!ec)
            {
                redump_bytes += len;
                if (len == track.size)
                {
                    ++redump_exact;
                }
            }
        }
        if (redump_exact == total_tracks)
        {
            FillStatus(out_status, 1, 1, "Redump US", kRedumpTracks[0].name, redump_present,
                       total_tracks, redump_bytes, expected,
                       std::format("{}/{} Redump US tracks ready ({})", redump_present,
                                   total_tracks, FormatMb(redump_bytes)));
            return 0;
        }
        if (redump_present == total_tracks)
        {
            FillStatus(out_status, 0, 0, "Redump US", kRedumpTracks[0].name, redump_present,
                       total_tracks, redump_bytes, expected,
                       std::format("Incomplete or damaged disc ({}/{} tracks match size).",
                                   redump_exact, total_tracks));
            return 0;
        }

        const auto primary = FindPrimaryDiscFile(dir);
        if (primary && IsCueFile(primary->filename().string()))
        {
            const std::string cue_name = primary->filename().string();
            std::string read_err;
            const auto cue_bytes = ReadBoundedFile(*primary, kMaxCueBytes, read_err);
            if (!cue_bytes)
            {
                const std::uint64_t cue_len = fs::file_size(*primary, ec);
                FillStatus(out_status, 0, 0, "CUE + BIN", cue_name, 1, 1, ec ? 0ULL : cue_len,
                           ec ? 0ULL : cue_len,
                           std::format("Could not read CUE sheet: {}", cue_name));
                return 0;
            }
            const auto refs = ParseCueTrackFilesFromText(
                {reinterpret_cast<const char*>(cue_bytes->data()), cue_bytes->size()});
            if (!refs.empty() && !cue_bytes->empty())
            {
                int found = 0;
                std::uint64_t total = cue_bytes->size();
                const auto by_lower = IndexDirectoryFiles(dir);
                for (const std::string& ref : refs)
                {
                    const auto it = by_lower.find(core::LowerAscii(ref));
                    std::error_code file_ec;
                    if (it != by_lower.end() && fs::is_regular_file(it->second, file_ec))
                    {
                        const std::uint64_t len = fs::file_size(it->second, file_ec);
                        if (!file_ec && len > 0ULL)
                        {
                            ++found;
                            total += len;
                        }
                    }
                }
                const bool complete = found == static_cast<int>(refs.size());
                const std::string summary =
                    complete ? std::format("{} ({} {}, {})", cue_name, refs.size(),
                                           refs.size() == 1U ? "track" : "tracks", FormatMb(total))
                             : std::format("Incomplete CUE disc ({}/{} referenced tracks present).",
                                           found, refs.size());
                FillStatus(out_status, complete ? 1 : 0, 0, "CUE + BIN", cue_name, found + 1,
                           static_cast<int>(refs.size() + 1U), total, total, summary);
                return 0;
            }
        }
        if (primary && IsSupportedSingleImage(primary->filename().string()))
        {
            const std::string name = primary->filename().string();
            const std::uint64_t len = fs::file_size(*primary, ec);
            const bool valid = !ec && len > 0ULL;
            FillStatus(out_status, valid ? 1 : 0, 0, SingleImageFormat(name), name, 1, 1,
                       valid ? len : 0ULL, valid ? len : 0ULL,
                       valid ? std::format("{} ({})", name, FormatMb(len))
                             : std::format("Installed image is empty: {}", name));
            return 0;
        }
        if (redump_present > 0)
        {
            FillStatus(out_status, 0, 0, "Redump US", kRedumpTracks[0].name, redump_present,
                       total_tracks, redump_bytes, expected,
                       std::format("Incomplete or damaged disc ({}/{} tracks match size).",
                                   redump_exact, total_tracks));
            return 0;
        }
        FillStatus(out_status, 0, 0, "None", "", 0, total_tracks, 0ULL, expected,
                   "No disc image installed yet.");
        return 0;
    }

    int bof3_android_disc_verify(const char* files_dir,
                                 const bof3_android_disc_callbacks* callbacks,
                                 bof3_android_disc_status* out_status, char* err_buf,
                                 size_t err_buf_len)
    {
        if (files_dir == nullptr)
        {
            SetError(err_buf, err_buf_len, "Invalid files directory.");
            return -EINVAL;
        }
        const fs::path dir = fs::path(files_dir) / kDiscDir;
        std::error_code ec;
        if (!fs::is_directory(dir, ec))
        {
            SetError(err_buf, err_buf_len, "No disc image is installed.");
            return -ENOENT;
        }
        bool all_redump = true;
        int any_redump = 0;
        for (const RedumpTrack& track : kRedumpTracks)
        {
            if (fs::is_regular_file(dir / track.name, ec))
            {
                ++any_redump;
            }
            else
            {
                all_redump = false;
            }
        }
        std::string err;
        bool ok = false;
        if (all_redump)
        {
            ok = VerifyRedumpInstalled(dir, callbacks, err);
        }
        else if (const auto primary = FindPrimaryDiscFile(dir);
                 primary && IsCueFile(primary->filename().string()))
        {
            ok = VerifyCustomCueInstalled(dir, *primary, callbacks, err);
        }
        else if (primary && IsSupportedSingleImage(primary->filename().string()))
        {
            const std::uint64_t len = fs::file_size(*primary, ec);
            ok = VerifySingleFile(*primary, 1, 1, 0ULL, ec ? 0ULL : len, callbacks, err);
        }
        else if (any_redump > 0)
        {
            ok = VerifyRedumpInstalled(dir, callbacks, err);
        }
        else
        {
            err = "No disc image is installed.";
        }
        if (!ok)
        {
            SetError(err_buf, err_buf_len, err);
            return -EIO;
        }
        return out_status != nullptr ? bof3_android_disc_inspect(files_dir, out_status) : 0;
    }

    int bof3_android_disc_primary_path(const char* files_dir, char* out_path, size_t out_path_len)
    {
        if (files_dir == nullptr || out_path == nullptr || out_path_len == 0U)
        {
            return -EINVAL;
        }
        const fs::path dir = fs::path(files_dir) / kDiscDir;
        fs::path chosen = dir / kRedumpTracks[0].name;
        std::error_code ec;
        if (!fs::is_regular_file(chosen, ec))
        {
            if (const auto custom = FindPrimaryDiscFile(dir))
            {
                chosen = *custom;
            }
        }
        const std::string text = chosen.string();
        if (text.size() >= out_path_len)
        {
            return -ENAMETOOLONG;
        }
        CopyCString(out_path, out_path_len, text);
        return 0;
    }

    int bof3_android_disc_import_fds(const char* files_dir, const bof3_android_fd_entry* entries,
                                     size_t entry_count,
                                     const bof3_android_disc_callbacks* callbacks,
                                     bof3_android_disc_status* out_status, char* err_buf,
                                     size_t err_buf_len)
    {
        if (files_dir == nullptr)
        {
            SetError(err_buf, err_buf_len, "Invalid files directory.");
            return -EINVAL;
        }
        if (entries == nullptr && entry_count > 0U)
        {
            SetError(err_buf, err_buf_len, "Invalid entry list.");
            return -EINVAL;
        }
        std::vector<OwnedEntry> owned;
        owned.reserve(entry_count);
        for (std::size_t i = 0; i < entry_count; ++i)
        {
            if (entries[i].name != nullptr && entries[i].fd >= 0)
            {
                owned.push_back(
                    {.name = entries[i].name,
                     .parent_id = entries[i].parent_id != nullptr ? entries[i].parent_id : "",
                     .depth = entries[i].depth,
                     .fd = entries[i].fd});
            }
        }
        std::string err;
        if (!ImportUniversal(fs::path(files_dir), owned, true, callbacks, err))
        {
            SetError(err_buf, err_buf_len, err);
            return -EIO;
        }
        return out_status != nullptr ? bof3_android_disc_inspect(files_dir, out_status) : 0;
    }

    int bof3_android_disc_clear(const char* files_dir, char* err_buf, size_t err_buf_len)
    {
        if (files_dir == nullptr)
        {
            SetError(err_buf, err_buf_len, "Invalid files directory.");
            return -EINVAL;
        }
        const fs::path root(files_dir);
        for (const std::string_view sub : {kDiscDir, kStagingDir, kBackupDir, kZipTempDir})
        {
            RemoveTree(root / sub);
        }
        return 0;
    }

    const char* bof3_android_disc_sanitize_renderer(const char* raw_mode)
    {
        if (raw_mode == nullptr)
        {
            return "auto";
        }
        const std::string norm = core::LowerAscii(core::TrimAscii(raw_mode));
        if (norm == "vulkan")
        {
            return "vulkan";
        }
        if (norm == "opengles" || norm == "gles" || norm == "opengl")
        {
            return "opengles";
        }
        return norm == "software" ? "software" : "auto";
    }

    const char* bof3_android_disc_default_renderer(int /*has_vulkan*/)
    {
        return "auto";
    }

    // NOLINTEND(readability-identifier-naming)

} // extern "C"
