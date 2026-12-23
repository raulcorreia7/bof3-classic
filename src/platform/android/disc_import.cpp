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
constexpr std::string_view kSavesDir = "saves";
constexpr std::string_view kModsDir = "mods";

constexpr std::size_t kMaxZipEntries = 256U;
constexpr std::uint64_t kMaxZipBytes = 2ULL * 1024ULL * 1024ULL * 1024ULL;
constexpr std::size_t kMaxCueBytes = 1024U * 1024U;
constexpr int kMaxScanDepth = 3;
constexpr std::uint64_t kProgressStepBytes = 512ULL * 1024ULL;
constexpr std::size_t kIoBufferBytes = 128U * 1024U;
constexpr std::size_t kZipBufferBytes = 64U * 1024U;
constexpr std::size_t kSha1DigestBytes = 20U;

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
        std::uint32_t a = h[0];
        std::uint32_t b = h[1];
        std::uint32_t c = h[2];
        std::uint32_t d = h[3];
        std::uint32_t e = h[4];
        for (std::size_t i = 0; i < 80U; ++i)
        {
            std::uint32_t f = 0U;
            std::uint32_t k = 0U;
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
    if (bytes < kOneMb)
    {
        return std::format("{} B", bytes);
    }
    const std::uint64_t mb = (bytes + (kOneMb / 2ULL)) / kOneMb;
    return std::format("{} MB", mb);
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
    if (text.size() < suffix.size())
    {
        return false;
    }
    return core::EqualsIgnoreCaseAscii(text.substr(text.size() - suffix.size()), suffix);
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
    if (EndsWithIgnoreCase(name, ".bfs"))
    {
        return "BFS";
    }
    return "BIN";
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

int CountDirectoryItems(const fs::path& dir, bool files_only) noexcept
{
    std::error_code ec;
    if (!fs::is_directory(dir, ec))
    {
        return 0;
    }
    int count = 0;
    for (const auto& entry : fs::directory_iterator(dir, ec))
    {
        if (ec)
        {
            break;
        }
        const std::string name = entry.path().filename().string();
        if (name.empty() || name.front() == '.')
        {
            continue;
        }
        std::error_code item_ec;
        if (files_only)
        {
            if (entry.is_regular_file(item_ec))
            {
                ++count;
            }
        }
        else if (entry.is_regular_file(item_ec) || entry.is_directory(item_ec))
        {
            ++count;
        }
    }
    return count;
}

std::optional<std::string> SafeCueLeafName(std::string_view raw_ref)
{
    std::string normalized(core::TrimAscii(raw_ref));
    if (normalized.empty() || normalized.find('\0') != std::string::npos)
    {
        return std::nullopt;
    }
    std::ranges::replace(normalized, '\\', '/');
    if (normalized.size() >= 2U && std::isalpha(static_cast<unsigned char>(normalized[0])) != 0 &&
        normalized[1] == ':')
    {
        return std::nullopt;
    }
    std::size_t start = 0U;
    std::string_view last;
    while (start <= normalized.size())
    {
        const std::size_t slash = normalized.find('/', start);
        const std::string_view part =
            slash == std::string::npos ? std::string_view(normalized).substr(start)
                                       : std::string_view(normalized).substr(start, slash - start);
        if (part == "..")
        {
            return std::nullopt;
        }
        if (!part.empty())
        {
            last = part;
        }
        if (slash == std::string::npos)
        {
            break;
        }
        start = slash + 1U;
    }
    const std::string_view leaf = core::TrimAscii(last);
    if (leaf.empty() || leaf == "." || leaf == "..")
    {
        return std::nullopt;
    }
    return std::string(leaf);
}

std::vector<std::string> ParseCueTrackFilesFromText(std::string_view cue_content)
{
    std::vector<std::string> out;
    std::unordered_set<std::string> seen_lower;
    if (cue_content.starts_with("\xEF\xBB\xBF"))
    {
        cue_content.remove_prefix(3U);
    }
    std::size_t pos = 0U;
    while (pos < cue_content.size())
    {
        const std::size_t eol = cue_content.find('\n', pos);
        const std::string_view raw_line = eol == std::string_view::npos
                                              ? cue_content.substr(pos)
                                              : cue_content.substr(pos, eol - pos);
        pos = eol == std::string_view::npos ? cue_content.size() : eol + 1U;
        const std::string_view line = core::TrimAscii(raw_line);
        if (line.size() < 5U || !core::StartsWithIgnoreCaseAscii(line, "FILE"))
        {
            continue;
        }
        const char sep = line[4];
        if (sep != ' ' && sep != '\t')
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
        if (const auto leaf = SafeCueLeafName(raw_ref))
        {
            if (seen_lower.insert(core::LowerAscii(*leaf)).second)
            {
                out.push_back(*leaf);
            }
        }
    }
    return out;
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
    std::vector<std::uint8_t> data;
    std::array<std::uint8_t, 8192> buf{};
    std::size_t total = 0U;
    while (true)
    {
        const std::size_t n = std::fread(buf.data(), 1U, buf.size(), file.get());
        if (n == 0U)
        {
            if (std::ferror(file.get()) != 0)
            {
                err = std::format("Read failed for {}", path.filename().string());
                return std::nullopt;
            }
            break;
        }
        total += n;
        if (total > max_bytes)
        {
            err = std::format("File is too large: {}", path.filename().string());
            return std::nullopt;
        }
        data.insert(data.end(), buf.data(), buf.data() + n);
        if (n < buf.size() || std::feof(file.get()) != 0 || std::ferror(file.get()) != 0)
        {
            if (std::ferror(file.get()) != 0)
            {
                err = std::format("Read failed for {}", path.filename().string());
                return std::nullopt;
            }
            break;
        }
    }
    return data;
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
    std::vector<fs::path> cues;
    std::vector<fs::path> images;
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
                              if (ar != br)
                              {
                                  return ar < br;
                              }
                              return core::LowerAscii(an) < core::LowerAscii(bn);
                          });
        return images.front();
    }
    return std::nullopt;
}

bool SeekFdStart(int fd) noexcept
{
#if defined(_WIN32)
    return _lseeki64(fd, 0, SEEK_SET) >= 0;
#else
    return ::lseek(fd, 0, SEEK_SET) >= 0;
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

std::int64_t ReadFd(int fd, std::uint8_t* dst, std::size_t count) noexcept
{
    while (true)
    {
#if defined(_WIN32)
        const unsigned chunk =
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
    if (end < 0)
    {
        return std::nullopt;
    }
    return static_cast<std::uint64_t>(end);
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
    std::vector<std::uint8_t> buf(kIoBufferBytes);
    std::uint64_t read_total = 0ULL;
    std::uint64_t next_report = 0ULL;
    const std::string label(track.name);
    ReportProgress(cb, index, count, label, base_done, total_bytes);

    while (read_total < track.size)
    {
        if (IsCancelled(cb))
        {
            err = "Import cancelled.";
            return false;
        }
        const std::size_t want =
            static_cast<std::size_t>(std::min<std::uint64_t>(track.size - read_total, buf.size()));
        const std::int64_t n = ReadFd(fd, buf.data(), want);
        if (n <= 0)
        {
            break;
        }
        const auto got = static_cast<std::size_t>(n);
        sha1.Update({buf.data(), got});
        if (out != nullptr && std::fwrite(buf.data(), 1U, got, out) != got)
        {
            err = std::format("Write failed for {}", track.name);
            return false;
        }
        read_total += got;
        if (read_total >= next_report || read_total == track.size)
        {
            ReportProgress(cb, index, count, label, base_done + read_total, total_bytes);
            next_report = read_total + kProgressStepBytes;
        }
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
    std::vector<std::uint8_t> buf(kIoBufferBytes);
    std::uint64_t read_total = 0ULL;
    std::uint64_t next_report = 0ULL;
    const std::string label = path.filename().string();
    ReportProgress(cb, index, count, label, base_done, total_bytes);
    while (true)
    {
        if (IsCancelled(cb))
        {
            err = "Verification cancelled.";
            return false;
        }
        const std::size_t n = std::fread(buf.data(), 1U, buf.size(), file.get());
        if (n == 0U)
        {
            if (std::ferror(file.get()) != 0)
            {
                err = std::format("Read error in {}", label);
                return false;
            }
            break;
        }
        read_total += n;
        if (read_total >= next_report)
        {
            ReportProgress(cb, index, count, label, base_done + read_total, total_bytes);
            next_report = read_total + kProgressStepBytes;
        }
        if (n < buf.size() || std::feof(file.get()) != 0 || std::ferror(file.get()) != 0)
        {
            if (std::ferror(file.get()) != 0)
            {
                err = std::format("Read error in {}", label);
                return false;
            }
            break;
        }
    }
    if (read_total == 0ULL)
    {
        err = std::format("Disc file is empty: {}", label);
        return false;
    }
    ReportProgress(cb, index, count, label, base_done + read_total, total_bytes);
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
    std::vector<std::uint8_t> buf(kIoBufferBytes);
    std::uint64_t copied = 0ULL;
    std::uint64_t next_report = 0ULL;
    ReportProgress(cb, index, count, label, 0ULL, 0ULL);
    while (true)
    {
        if (IsCancelled(cb))
        {
            err = "Import cancelled.";
            return false;
        }
        const std::int64_t n = ReadFd(fd, buf.data(), buf.size());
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
        if (std::fwrite(buf.data(), 1U, got, out.get()) != got)
        {
            err = std::format("Write failed for {}", label);
            return false;
        }
        copied += got;
        if (copied >= next_report)
        {
            ReportProgress(cb, index, count, label, copied, copied);
            next_report = copied + kProgressStepBytes;
        }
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

bool PrepareStaging(const fs::path& files_dir, fs::path& out_staging, std::string& err)
{
    out_staging = files_dir / kStagingDir;
    RemoveTree(out_staging);
    std::error_code ec;
    fs::create_directories(out_staging, ec);
    if (ec || !fs::is_directory(out_staging, ec))
    {
        err = "Cannot create the import folder.";
        return false;
    }
    return true;
}

bool SwapStagingIntoPlace(const fs::path& files_dir, const fs::path& staging, std::string& err)
{
    const fs::path target = files_dir / kDiscDir;
    const fs::path backup = files_dir / kBackupDir;
    RemoveTree(backup);
    std::error_code ec;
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

std::optional<std::vector<std::uint8_t>> ReadBoundedFd(int fd, std::size_t max_bytes,
                                                       std::string_view label, std::string& err)
{
    (void)SeekFdStart(fd);
    std::vector<std::uint8_t> out;
    std::array<std::uint8_t, 8192> buf{};
    while (true)
    {
        const std::int64_t n = ReadFd(fd, buf.data(), buf.size());
        if (n < 0)
        {
            err = std::format("Cannot read {}", label);
            return std::nullopt;
        }
        if (n == 0)
        {
            break;
        }
        if (out.size() + static_cast<std::size_t>(n) > max_bytes)
        {
            err = std::format("File is too large: {}", label);
            return std::nullopt;
        }
        out.insert(out.end(), buf.data(), buf.data() + static_cast<std::size_t>(n));
    }
    return out;
}

std::unordered_map<std::string, const OwnedEntry*>
MatchRedumpGroup(std::span<const OwnedEntry* const> group)
{
    std::unordered_map<std::string, const OwnedEntry*> exact;
    std::unordered_map<std::string, const OwnedEntry*> lower;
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
    std::unordered_map<std::string, const OwnedEntry*> same_dir;
    std::unordered_map<std::string, const OwnedEntry*> anywhere;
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
        const OwnedEntry* match = nullptr;
        if (const auto it = same_dir.find(lower); it != same_dir.end())
        {
            match = it->second;
        }
        else if (const auto any_it = anywhere.find(lower); any_it != anywhere.end())
        {
            match = any_it->second;
        }
        if (match == nullptr)
        {
            return std::nullopt;
        }
        resolved.push_back({.entry = match, .target_name = ref});
    }
    return resolved;
}

std::optional<std::string> ValidateZipEntryPath(std::string_view raw_name, std::string& err)
{
    if (raw_name.empty() || raw_name.find('\0') != std::string_view::npos)
    {
        err = "Unsafe archive entry name.";
        return std::nullopt;
    }
    std::string normalized(raw_name);
    std::ranges::replace(normalized, '\\', '/');
    if (normalized.starts_with('/') ||
        (normalized.size() >= 2U && std::isalpha(static_cast<unsigned char>(normalized[0])) != 0 &&
         normalized[1] == ':'))
    {
        err = std::format("Rejected unsafe path in zip archive: {}", raw_name);
        return std::nullopt;
    }
    std::vector<std::string> parts;
    std::size_t start = 0U;
    while (start <= normalized.size())
    {
        const std::size_t slash = normalized.find('/', start);
        const std::string_view part =
            slash == std::string::npos ? std::string_view(normalized).substr(start)
                                       : std::string_view(normalized).substr(start, slash - start);
        if (part == "..")
        {
            err = std::format("Rejected unsafe path in zip archive: {}", raw_name);
            return std::nullopt;
        }
        if (!part.empty() && part != ".")
        {
            parts.emplace_back(part);
        }
        if (slash == std::string::npos)
        {
            break;
        }
        start = slash + 1U;
    }
    if (parts.empty())
    {
        return std::string{};
    }
    std::string rel;
    for (std::size_t i = 0; i < parts.size(); ++i)
    {
        if (i > 0U)
        {
            rel += '/';
        }
        rel += parts[i];
    }
    return rel;
}

bool EnsureInsideRoot(const fs::path& root_canon, const fs::path& candidate,
                      std::string_view raw_name, std::string& err)
{
    std::error_code ec;
    const fs::path canon = fs::weakly_canonical(candidate, ec);
    if (ec)
    {
        err = std::format("Rejected unsafe path in zip archive: {}", raw_name);
        return false;
    }
    const std::string root_str = root_canon.generic_string();
    const std::string target_str = canon.generic_string();
    const std::string prefix = root_str.ends_with('/') ? root_str : root_str + '/';
    if (!target_str.starts_with(prefix))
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

constexpr std::uint32_t kSigLocalHeader = 0x04034B50U;
constexpr std::uint32_t kSigCentralHeader = 0x02014B50U;
constexpr std::uint32_t kSigEocd = 0x06054B50U;

bool InflateZipEntry(int zip_fd, const ZipEntryMeta& meta, const fs::path& dest,
                     std::uint64_t& total_extracted, const bof3_android_disc_callbacks* cb,
                     std::string& err)
{
    if (SeekFdPos(zip_fd, meta.local_header_offset) < 0)
    {
        err = "Failed to seek inside zip archive.";
        return false;
    }
    std::array<std::uint8_t, 30> lfh{};
    if (!ReadExactFd(zip_fd, lfh.data(), lfh.size()) ||
        core::ReadLe32(lfh.data()) != kSigLocalHeader)
    {
        err = "Invalid local header in zip archive.";
        return false;
    }
    const std::uint16_t name_len = core::ReadLe16(lfh.data() + 26U);
    const std::uint16_t extra_len = core::ReadLe16(lfh.data() + 28U);
    const std::uint64_t data_offset = meta.local_header_offset + 30ULL + name_len + extra_len;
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
    std::vector<std::uint8_t> out_buf(kZipBufferBytes);
    std::uint64_t comp_rem = meta.comp_size;
    std::uint64_t entry_bytes = 0ULL;
    std::uint64_t next_report = 0ULL;

    if (meta.method == 0U)
    {
        while (comp_rem > 0ULL)
        {
            if (IsCancelled(cb))
            {
                err = "Import cancelled.";
                return false;
            }
            const std::size_t want =
                static_cast<std::size_t>(std::min<std::uint64_t>(comp_rem, in_buf.size()));
            const std::int64_t n = ReadFd(zip_fd, in_buf.data(), want);
            if (n <= 0)
            {
                err = "Unexpected end of zip archive.";
                return false;
            }
            const auto got = static_cast<std::size_t>(n);
            total_extracted += got;
            entry_bytes += got;
            comp_rem -= got;
            if (total_extracted > kMaxZipBytes)
            {
                err = "Archive exceeds maximum supported size.";
                return false;
            }
            if (std::fwrite(in_buf.data(), 1U, got, out.get()) != got)
            {
                err = "Write failed while extracting zip archive.";
                return false;
            }
            if (entry_bytes >= next_report)
            {
                ReportProgress(cb, 1, 1, label, total_extracted, total_extracted);
                next_report = entry_bytes + kProgressStepBytes;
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
                const std::size_t want =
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
            if (produced > 0U)
            {
                total_extracted += produced;
                entry_bytes += produced;
                if (total_extracted > kMaxZipBytes)
                {
                    err = "Archive exceeds maximum supported size.";
                    return false;
                }
                if (std::fwrite(out_buf.data(), 1U, produced, out.get()) != produced)
                {
                    err = "Write failed while extracting zip archive.";
                    return false;
                }
                if (entry_bytes >= next_report)
                {
                    ReportProgress(cb, 1, 1, label, total_extracted, total_extracted);
                    next_report = entry_bytes + kProgressStepBytes;
                }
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
    const auto close_spill = core::MakeScopeExit(
        [&spill_fd]() noexcept
        {
            if (spill_fd >= 0)
            {
#if defined(_WIN32)
                (void)_close(spill_fd);
#else
                (void)::close(spill_fd);
#endif
            }
        });

    auto file_size = FileSizeFd(zip_fd);
    if (!file_size)
    {
        const fs::path spill_path = extract_canon / ".archive.zip";
        core::UniqueFile spill(std::fopen(spill_path.string().c_str(), "wb"));
        if (!spill)
        {
            err = "Cannot buffer non-seekable zip stream.";
            return false;
        }
        std::vector<std::uint8_t> buf(kZipBufferBytes);
        std::uint64_t written = 0ULL;
        while (true)
        {
            if (IsCancelled(cb))
            {
                err = "Import cancelled.";
                return false;
            }
            const std::int64_t n = ReadFd(raw_zip_fd, buf.data(), buf.size());
            if (n < 0)
            {
                err = "Failed reading zip stream.";
                return false;
            }
            if (n == 0)
            {
                break;
            }
            written += static_cast<std::uint64_t>(n);
            if (written > kMaxZipBytes)
            {
                err = "Archive exceeds maximum supported size.";
                return false;
            }
            if (std::fwrite(buf.data(), 1U, static_cast<std::size_t>(n), spill.get()) !=
                static_cast<std::size_t>(n))
            {
                err = "Failed buffering zip stream.";
                return false;
            }
        }
        if (!SyncAndCloseFile(spill))
        {
            err = "Failed finalizing buffered zip stream.";
            return false;
        }
#if defined(_WIN32)
        spill_fd = _open(spill_path.string().c_str(), _O_RDONLY | _O_BINARY);
#else
        spill_fd = ::open(spill_path.string().c_str(), O_RDONLY);
#endif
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

    constexpr std::uint64_t kMaxTail = 65535ULL + 22ULL;
    const std::uint64_t tail_len = std::min(*file_size, kMaxTail);
    const std::uint64_t tail_start = *file_size - tail_len;
    if (SeekFdPos(zip_fd, tail_start) < 0)
    {
        err = "Cannot seek zip archive.";
        return false;
    }
    std::vector<std::uint8_t> tail(static_cast<std::size_t>(tail_len));
    if (!ReadExactFd(zip_fd, tail.data(), tail.size()))
    {
        err = "Failed reading zip trailer.";
        return false;
    }
    std::optional<std::size_t> eocd_pos;
    for (std::size_t i = tail.size() - 22U + 1U; i-- > 0U;)
    {
        if (core::ReadLe32(tail.data() + i) == kSigEocd)
        {
            const std::uint16_t comment_len = core::ReadLe16(tail.data() + i + 20U);
            if (i + 22U + comment_len == tail.size())
            {
                eocd_pos = i;
                break;
            }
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
    if (cd_count == 0U)
    {
        err = "ZIP archive is empty.";
        return false;
    }
    if (cd_count > kMaxZipEntries)
    {
        err = "Archive contains too many entries.";
        return false;
    }
    if (static_cast<std::uint64_t>(cd_offset) + cd_size > *file_size)
    {
        err = "ZIP central directory is out of bounds.";
        return false;
    }
    if (SeekFdPos(zip_fd, cd_offset) < 0)
    {
        err = "Cannot seek to zip central directory.";
        return false;
    }
    std::vector<std::uint8_t> cd(cd_size);
    if (!ReadExactFd(zip_fd, cd.data(), cd.size()))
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
        const std::uint16_t flags = core::ReadLe16(hdr + 8U);
        const std::uint16_t method = core::ReadLe16(hdr + 10U);
        const std::uint32_t comp_size = core::ReadLe32(hdr + 20U);
        const std::uint32_t uncomp_size = core::ReadLe32(hdr + 24U);
        const std::uint16_t name_len = core::ReadLe16(hdr + 28U);
        const std::uint16_t extra_len = core::ReadLe16(hdr + 30U);
        const std::uint16_t comment_len = core::ReadLe16(hdr + 32U);
        const std::uint32_t ext_attr = core::ReadLe32(hdr + 38U);
        const std::uint32_t lfh_offset = core::ReadLe32(hdr + 42U);
        const std::size_t next_off = off + 46U + name_len + extra_len + comment_len;
        if (next_off > cd.size())
        {
            err = "Truncated zip central directory entry.";
            return false;
        }
        ZipEntryMeta meta;
        meta.name.assign(reinterpret_cast<const char*>(hdr + 46U), name_len);
        meta.flags = flags;
        meta.method = method;
        meta.comp_size = comp_size;
        meta.uncomp_size = uncomp_size;
        meta.local_header_offset = lfh_offset;
        meta.ext_attr = ext_attr;
        metas.push_back(std::move(meta));
        off = next_off;
    }

    std::vector<int> opened_fds;
    const auto close_extracted = core::MakeScopeExit(
        [&opened_fds]() noexcept
        {
            for (const int fd : opened_fds)
            {
#if defined(_WIN32)
                (void)_close(fd);
#else
                (void)::close(fd);
#endif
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
        const std::string_view first_seg =
            first_slash == std::string::npos ? std::string_view(*safe_rel)
                                             : std::string_view(*safe_rel).substr(0U, first_slash);
        if (first_seg == "__MACOSX")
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
        if (ec)
        {
            err = "Cannot create folder for archive entry.";
            return false;
        }
        if (!InflateZipEntry(zip_fd, meta, dest, total_extracted, cb, err))
        {
            return false;
        }
        const std::size_t last_slash = safe_rel->rfind('/');
        const std::string parent_rel =
            last_slash == std::string::npos ? std::string{} : safe_rel->substr(0U, last_slash);
        const int depth =
            parent_rel.empty() ? 0 : 1 + static_cast<int>(std::ranges::count(parent_rel, '/'));
        if (depth <= kMaxScanDepth && !IsZipFile(dest.filename().string()))
        {
#if defined(_WIN32)
            const int efd = _open(dest.string().c_str(), _O_RDONLY | _O_BINARY);
#else
            const int efd = ::open(dest.string().c_str(), O_RDONLY);
#endif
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
    fs::path staging;
    if (!PrepareStaging(files_dir, staging, err))
    {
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
        const fs::path out_path = staging / track.name;
        core::UniqueFile out(std::fopen(out_path.string().c_str(), "wb"));
        if (!out)
        {
            err = std::format("Cannot write {}", track.name);
            return false;
        }
        if (!VerifyRedumpStream(track, it->second->fd, out.get(), static_cast<int>(i + 1U),
                                static_cast<int>(kRedumpTracks.size()), done_before, expected_total,
                                cb, err))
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
    if (IsCancelled(cb))
    {
        err = "Import cancelled.";
        return false;
    }
    if (!SwapStagingIntoPlace(files_dir, staging, err))
    {
        return false;
    }
    swapped = true;
    return true;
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
    fs::path staging;
    if (!PrepareStaging(files_dir, staging, err))
    {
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
    const fs::path cue_out = staging / *cue_leaf;
    core::UniqueFile out(std::fopen(cue_out.string().c_str(), "wb"));
    if (!out ||
        std::fwrite(cue_bytes.data(), 1U, cue_bytes.size(), out.get()) != cue_bytes.size() ||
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
        const PlannedTrack& planned = tracks[i];
        const fs::path dest = staging / planned.target_name;
        if (!CopyFdNonEmpty(planned.entry->fd, dest, static_cast<int>(i + 2U), total_files,
                            planned.target_name, cb, err))
        {
            return false;
        }
    }
    if (IsCancelled(cb))
    {
        err = "Import cancelled.";
        return false;
    }
    if (!SwapStagingIntoPlace(files_dir, staging, err))
    {
        return false;
    }
    swapped = true;
    return true;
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
    fs::path staging;
    if (!PrepareStaging(files_dir, staging, err))
    {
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
    if (!CopyFdNonEmpty(image.fd, staging / *leaf, 1, 1, *leaf, cb, err))
    {
        return false;
    }
    if (IsCancelled(cb))
    {
        err = "Import cancelled.";
        return false;
    }
    if (!SwapStagingIntoPlace(files_dir, staging, err))
    {
        return false;
    }
    swapped = true;
    return true;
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

    // 1. Prefer exact pinned Redump US track set (size + SHA-1 verified).
    const auto redump_matches = MatchRedumpEntries(entries);
    if (redump_matches.size() == kRedumpTracks.size())
    {
        return ImportRedump(files_dir, redump_matches, cb, err);
    }

    // 2. Try any .cue sheet plus its referenced tracks.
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
                          if (a->depth != b->depth)
                          {
                              return a->depth < b->depth;
                          }
                          return core::LowerAscii(a->name) < core::LowerAscii(b->name);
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
        if (!cue_bytes)
        {
            if (first_cue_err.empty())
            {
                first_cue_err = local_err;
            }
            continue;
        }
        if (cue_bytes->empty())
        {
            if (first_cue_err.empty())
            {
                first_cue_err = std::format("CUE sheet is empty: {}", cue_entry->name);
            }
            continue;
        }
        const std::string_view cue_text(reinterpret_cast<const char*>(cue_bytes->data()),
                                        cue_bytes->size());
        const auto refs = ParseCueTrackFilesFromText(cue_text);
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

    // 3. Try a standalone disc image (.iso, .img, .bin, .bfs).
    const OwnedEntry* best_image = nullptr;
    int best_rank = std::numeric_limits<int>::max();
    for (const OwnedEntry& entry : entries)
    {
        const int rank = SingleImageRank(entry.name);
        if (rank < 0)
        {
            continue;
        }
        if (best_image == nullptr || entry.depth < best_image->depth ||
            (entry.depth == best_image->depth && rank < best_rank) ||
            (entry.depth == best_image->depth && rank == best_rank &&
             core::LowerAscii(entry.name) < core::LowerAscii(best_image->name)))
        {
            best_image = &entry;
            best_rank = rank;
        }
    }
    if (best_image != nullptr)
    {
        return ImportSingleImage(files_dir, *best_image, cb, err);
    }

    // 4. Try a .zip archive containing a supported disc layout.
    if (allow_zip)
    {
        const OwnedEntry* best_zip = nullptr;
        for (const OwnedEntry& entry : entries)
        {
            if (!IsZipFile(entry.name))
            {
                continue;
            }
            if (best_zip == nullptr || entry.depth < best_zip->depth ||
                (entry.depth == best_zip->depth &&
                 core::LowerAscii(entry.name) < core::LowerAscii(best_zip->name)))
            {
                best_zip = &entry;
            }
        }
        if (best_zip != nullptr)
        {
            return ImportFromZipFd(files_dir, best_zip->fd, cb, err);
        }
    }

    if (!first_cue_err.empty())
    {
        err = first_cue_err;
        return false;
    }
    err = "No supported disc image found (.cue+.bin, .iso, .img, .bin, .bfs, .zip).";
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
        const fs::path path = dir / track.name;
#if defined(_WIN32)
        const int fd = _open(path.string().c_str(), _O_RDONLY | _O_BINARY);
#else
        const int fd = ::open(path.string().c_str(), O_RDONLY);
#endif
        if (fd < 0)
        {
            err = std::format("Missing {}", track.name);
            return false;
        }
        const auto close_fd = core::MakeScopeExit(
            [fd]() noexcept
            {
#if defined(_WIN32)
                (void)_close(fd);
#else
                (void)::close(fd);
#endif
            });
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
    const std::string_view text(reinterpret_cast<const char*>(cue_bytes->data()),
                                cue_bytes->size());
    const auto refs = ParseCueTrackFilesFromText(text);
    if (refs.empty())
    {
        err = std::format("CUE sheet lists no FILE tracks: {}", cue_path.filename().string());
        return false;
    }
    const auto by_lower = IndexDirectoryFiles(dir);
    std::vector<fs::path> files_to_check;
    files_to_check.push_back(cue_path);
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
                std::string_view summary, int save_count, int mod_count) noexcept
{
    std::memset(out, 0, sizeof(*out));
    out->installed = installed;
    out->redump_exact = redump_exact;
    out->present_tracks = present_tracks;
    out->total_tracks = total_tracks;
    out->save_count = save_count;
    out->mod_count = mod_count;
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
        const fs::path root(files_dir);
        const fs::path dir = root / kDiscDir;
        const int save_count = CountDirectoryItems(root / kSavesDir, true);
        const int mod_count = CountDirectoryItems(root / kModsDir, false);
        const int total_tracks = static_cast<int>(kRedumpTracks.size());
        const std::uint64_t expected = TotalRedumpBytes();

        std::error_code ec;
        if (!fs::is_directory(dir, ec))
        {
            FillStatus(out_status, 0, 0, "None", "", 0, total_tracks, 0ULL, expected,
                       "No disc image installed yet.", save_count, mod_count);
            return 0;
        }

        int redump_present = 0;
        int redump_exact = 0;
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
            const std::string summary =
                std::format("{}/{} Redump US tracks ready ({})", redump_present, total_tracks,
                            FormatMb(redump_bytes));
            FillStatus(out_status, 1, 1, "Redump US", kRedumpTracks[0].name, redump_present,
                       total_tracks, redump_bytes, expected, summary, save_count, mod_count);
            return 0;
        }
        if (redump_present == total_tracks)
        {
            const std::string summary =
                std::format("Incomplete or damaged disc ({}/{} tracks match size).", redump_exact,
                            total_tracks);
            FillStatus(out_status, 0, 0, "Redump US", kRedumpTracks[0].name, redump_present,
                       total_tracks, redump_bytes, expected, summary, save_count, mod_count);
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
                const std::string summary = std::format("Could not read CUE sheet: {}", cue_name);
                const std::uint64_t cue_len = fs::file_size(*primary, ec);
                FillStatus(out_status, 0, 0, "CUE + BIN", cue_name, 1, 1, ec ? 0ULL : cue_len,
                           ec ? 0ULL : cue_len, summary, save_count, mod_count);
                return 0;
            }
            const std::string_view text(reinterpret_cast<const char*>(cue_bytes->data()),
                                        cue_bytes->size());
            const auto refs = ParseCueTrackFilesFromText(text);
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
                const int cue_total = static_cast<int>(refs.size() + 1U);
                const int cue_present = found + 1;
                if (found == static_cast<int>(refs.size()))
                {
                    const std::string summary =
                        std::format("{} ({} {}, {})", cue_name, refs.size(),
                                    refs.size() == 1U ? "track" : "tracks", FormatMb(total));
                    FillStatus(out_status, 1, 0, "CUE + BIN", cue_name, cue_present, cue_total,
                               total, total, summary, save_count, mod_count);
                }
                else
                {
                    const std::string summary =
                        std::format("Incomplete CUE disc ({}/{} referenced tracks present).", found,
                                    refs.size());
                    FillStatus(out_status, 0, 0, "CUE + BIN", cue_name, cue_present, cue_total,
                               total, total, summary, save_count, mod_count);
                }
                return 0;
            }
        }

        if (primary && IsSupportedSingleImage(primary->filename().string()))
        {
            const std::string name = primary->filename().string();
            const std::string_view fmt = SingleImageFormat(name);
            const std::uint64_t len = fs::file_size(*primary, ec);
            if (!ec && len > 0ULL)
            {
                const std::string summary = std::format("{} ({})", name, FormatMb(len));
                FillStatus(out_status, 1, 0, fmt, name, 1, 1, len, len, summary, save_count,
                           mod_count);
            }
            else
            {
                const std::string summary = std::format("Installed image is empty: {}", name);
                FillStatus(out_status, 0, 0, fmt, name, 1, 1, 0ULL, 0ULL, summary, save_count,
                           mod_count);
            }
            return 0;
        }

        if (redump_present > 0)
        {
            const std::string summary =
                std::format("Incomplete or damaged disc ({}/{} tracks match size).", redump_exact,
                            total_tracks);
            FillStatus(out_status, 0, 0, "Redump US", kRedumpTracks[0].name, redump_present,
                       total_tracks, redump_bytes, expected, summary, save_count, mod_count);
            return 0;
        }

        FillStatus(out_status, 0, 0, "None", "", 0, total_tracks, 0ULL, expected,
                   "No disc image installed yet.", save_count, mod_count);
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
        const fs::path root(files_dir);
        const fs::path dir = root / kDiscDir;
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
        if (out_status != nullptr)
        {
            return bof3_android_disc_inspect(files_dir, out_status);
        }
        return 0;
    }

    int bof3_android_disc_primary_path(const char* files_dir, char* out_path, size_t out_path_len)
    {
        if (files_dir == nullptr || out_path == nullptr || out_path_len == 0U)
        {
            return -EINVAL;
        }
        const fs::path dir = fs::path(files_dir) / kDiscDir;
        const fs::path redump_cue = dir / kRedumpTracks[0].name;
        std::error_code ec;
        fs::path chosen = redump_cue;
        if (!fs::is_regular_file(redump_cue, ec))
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
            if (entries[i].name == nullptr || entries[i].fd < 0)
            {
                continue;
            }
            owned.push_back(
                {.name = entries[i].name,
                 .parent_id = entries[i].parent_id != nullptr ? entries[i].parent_id : "",
                 .depth = entries[i].depth,
                 .fd = entries[i].fd});
        }
        std::string err;
        if (!ImportUniversal(fs::path(files_dir), owned, true, callbacks, err))
        {
            SetError(err_buf, err_buf_len, err);
            return -EIO;
        }
        if (out_status != nullptr)
        {
            return bof3_android_disc_inspect(files_dir, out_status);
        }
        return 0;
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
        if (norm == "software")
        {
            return "software";
        }
        return "auto";
    }

    const char* bof3_android_disc_default_renderer(int /*has_vulkan*/)
    {
        return "auto";
    }

    // NOLINTEND(readability-identifier-naming)

} // extern "C"
