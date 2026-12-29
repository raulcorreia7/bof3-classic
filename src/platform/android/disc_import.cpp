#include "base/endian.h"
#include "base/fs.h"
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
#include <fcntl.h>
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
#include <zlib.h>
#if defined(_WIN32)
  #include <io.h>
#else
  #include <unistd.h>
#endif

namespace
{
namespace fs = std::filesystem;

constexpr std::string_view kDiscDir = "disc";
constexpr std::string_view kStagingDir = "disc-import";
constexpr std::string_view kBackupDir = "disc-backup";
constexpr std::size_t kMaxZipEntries = 256U;
constexpr std::uint64_t kMaxZipBytes = 2ULL * 1024ULL * 1024ULL * 1024ULL;
constexpr std::size_t kMaxCueBytes = 1024U * 1024U;
constexpr int kMaxScanDepth = 3;
constexpr std::uint64_t kProgressStep = 512ULL * 1024ULL;
constexpr std::size_t kIoBufBytes = 128U * 1024U;
constexpr std::size_t kZipBufBytes = 64U * 1024U;
constexpr std::uint32_t kSigLfh = 0x04034B50U;
constexpr std::uint32_t kSigCd = 0x02014B50U;
constexpr std::uint32_t kSigEocd = 0x06054B50U;

template <typename Fn> struct ScopeExit
{
    Fn fn;

    explicit ScopeExit(Fn f) noexcept : fn(std::move(f)) {}

    ScopeExit(const ScopeExit&) = delete;
    ScopeExit& operator=(const ScopeExit&) = delete;

    ~ScopeExit() noexcept { fn(); }
};

struct RedumpTrack
{
    std::string_view name;
    std::uint64_t size;
    std::array<std::uint8_t, 20> sha1;
};

// Pinned Redump US (SLUS-00422) disc manifest.
constexpr std::array<RedumpTrack, 3> kRedumpTracks = {{
    {"Breath of Fire III (USA).cue", 218ULL, {0x04, 0x6E, 0xA1, 0x22, 0xA7, 0x72, 0x0D,
                                              0x75, 0x84, 0x92, 0xDD, 0xC2, 0x54, 0x5E,
                                              0xB9, 0xE7, 0x8D, 0x78, 0x84, 0x61}},
    {"Breath of Fire III (USA) (Track 1).bin",
     442938048ULL,
     {0x57, 0x45, 0xD9, 0xDD, 0xE9, 0x65, 0xED, 0x0E, 0xC6, 0x73,
      0xBA, 0x07, 0x1D, 0xEB, 0x76, 0x23, 0x55, 0xFA, 0x3E, 0x1A}},
    {"Breath of Fire III (USA) (Track 2).bin",
     37396800ULL,
     {0xD9, 0xF9, 0x2A, 0xF2, 0x96, 0x36, 0x07, 0x72, 0xE6, 0x2C,
      0xAA, 0x4C, 0xB2, 0x76, 0xDE, 0x3F, 0xA7, 0x4F, 0x55, 0x38}},
}};
constexpr std::uint64_t kRedumpTotalBytes =
    kRedumpTracks[0].size + kRedumpTracks[1].size + kRedumpTracks[2].size;

constexpr std::array<std::pair<std::string_view, std::string_view>, 4> kSingleExts = {{
    {".iso", "ISO"},
    {".img", "IMG"},
    {".bin", "BIN"},
    {".bfs", "BFS"},
}};

struct Sha1State
{
    std::array<std::uint32_t, 5> h = {0x67452301U, 0xEFCDAB89U, 0x98BADCFEU, 0x10325476U,
                                      0xC3D2E1F0U};
    std::array<std::uint8_t, 64> block{};
    std::size_t len = 0U;
    std::uint64_t total = 0ULL;

    void ProcessBlock(const std::uint8_t* data) noexcept
    {
        std::array<std::uint32_t, 80> w{};
        for (std::size_t i = 0; i < 16U; ++i)
        {
            w[i] = core::ReadBe32(data + (i * 4U));
        }
        for (std::size_t i = 16; i < 80U; ++i)
        {
            w[i] = std::rotl(w[i - 3U] ^ w[i - 8U] ^ w[i - 14U] ^ w[i - 16U], 1);
        }
        std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (std::size_t i = 0; i < 80U; ++i)
        {
            const std::uint32_t f = i < 20U   ? ((b & c) | ((~b) & d))
                                    : i < 40U ? (b ^ c ^ d)
                                    : i < 60U ? ((b & c) | (b & d) | (c & d))
                                              : (b ^ c ^ d);
            const std::uint32_t k = i < 20U   ? 0x5A827999U
                                    : i < 40U ? 0x6ED9EBA1U
                                    : i < 60U ? 0x8F1BBCDCU
                                              : 0xCA62C1D6U;
            const std::uint32_t t = std::rotl(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = std::rotl(b, 30);
            b = a;
            a = t;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
    }

    void Update(std::span<const std::uint8_t> bytes) noexcept
    {
        total += bytes.size();
        while (!bytes.empty())
        {
            const std::size_t n = std::min(bytes.size(), block.size() - len);
            std::memcpy(block.data() + len, bytes.data(), n);
            len += n;
            bytes = bytes.subspan(n);
            if (len == block.size())
            {
                ProcessBlock(block.data());
                len = 0U;
            }
        }
    }

    [[nodiscard]] std::array<std::uint8_t, 20> Finalize() noexcept
    {
        const std::uint64_t bits = total * 8ULL;
        const std::uint8_t pad = 0x80U, zero = 0x00U;
        Update({&pad, 1U});
        while (len != 56U)
        {
            Update({&zero, 1U});
        }
        std::array<std::uint8_t, 8> lb{};
        core::WriteInt<std::uint64_t, true>(lb.data(), bits);
        Update(lb);
        std::array<std::uint8_t, 20> digest{};
        for (std::size_t i = 0; i < 5U; ++i)
        {
            core::WriteInt<std::uint32_t, true>(digest.data() + (i * 4U), h[i]);
        }
        return digest;
    }
};

void CopyCStr(char* dst, std::size_t dst_len, std::string_view val) noexcept
{
    if (dst == nullptr || dst_len == 0U)
    {
        return;
    }
    const std::size_t n = std::min(val.size(), dst_len - 1U);
    if (n > 0U)
    {
        std::memcpy(dst, val.data(), n);
    }
    dst[n] = '\0';
}

std::string FormatSize(std::uint64_t bytes)
{
    constexpr std::uint64_t kMb = 1024ULL * 1024ULL;
    return bytes < kMb ? std::format("{} B", bytes)
                       : std::format("{} MB", (bytes + (kMb / 2ULL)) / kMb);
}

bool EndsWithCi(std::string_view text, std::string_view suffix) noexcept
{
    return text.size() >= suffix.size() &&
           core::EqualsIgnoreCaseAscii(text.substr(text.size() - suffix.size()), suffix);
}

int ImageRank(std::string_view name) noexcept
{
    for (std::size_t i = 0; i < kSingleExts.size(); ++i)
    {
        if (EndsWithCi(name, kSingleExts[i].first))
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

bool Cancelled(const bof3_android_disc_callbacks* cb) noexcept
{
    return cb != nullptr && cb->is_cancelled != nullptr && cb->is_cancelled(cb->user_data) != 0;
}

void Progress(const bof3_android_disc_callbacks* cb, int idx, int count, const std::string& label,
              std::uint64_t done, std::uint64_t total) noexcept
{
    if (cb != nullptr && cb->on_progress != nullptr)
    {
        cb->on_progress(cb->user_data, idx, count, label.c_str(), done, total);
    }
}

void RemoveTree(const fs::path& p) noexcept
{
    std::error_code ec;
    fs::remove_all(p, ec);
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

std::int64_t SeekFd(int fd, std::uint64_t off) noexcept
{
    if (off > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
    {
        return -1;
    }
#if defined(_WIN32)
    return _lseeki64(fd, static_cast<std::int64_t>(off), SEEK_SET);
#else
    return ::lseek(fd, static_cast<off_t>(off), SEEK_SET);
#endif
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

bool SyncClose(core::UniqueFile& f) noexcept
{
    if (!f)
    {
        return false;
    }
    const bool ok_flush = std::fflush(f.get()) == 0;
#if defined(_WIN32)
    const bool ok_sync = _commit(_fileno(f.get())) == 0;
#else
    const bool ok_sync = ::fsync(::fileno(f.get())) == 0;
#endif
    f.reset();
    return ok_flush && ok_sync;
}

bool WriteSync(const fs::path& dest, std::span<const std::uint8_t> data, std::string_view label,
               std::string& err)
{
    core::UniqueFile out(std::fopen(dest.string().c_str(), "wb"));
    if (!out ||
        (!data.empty() && std::fwrite(data.data(), 1U, data.size(), out.get()) != data.size()) ||
        !SyncClose(out))
    {
        err = std::format("Cannot write {}", label);
        return false;
    }
    return true;
}

std::optional<std::string> SafeRelPath(std::string_view raw, bool reject_abs, std::string* err)
{
    std::string norm(core::TrimAscii(raw));
    const auto fail = [&]() -> std::nullopt_t
    {
        if (err != nullptr)
        {
            *err = raw.empty() ? "Unsafe archive entry name."
                               : std::format("Rejected unsafe path in zip archive: {}", raw);
        }
        return std::nullopt;
    };
    if (norm.empty() || norm.find('\0') != std::string::npos)
    {
        return fail();
    }
    std::ranges::replace(norm, '\\', '/');
    const bool win_drive = norm.size() >= 2U &&
                           std::isalpha(static_cast<unsigned char>(norm[0])) != 0 && norm[1] == ':';
    if (win_drive || (reject_abs && norm.starts_with('/')))
    {
        return fail();
    }
    std::string rel;
    for (const std::string_view part : core::SplitTrimmed(norm, '/', true))
    {
        if (part == "..")
        {
            return fail();
        }
        if (part != ".")
        {
            if (!rel.empty())
            {
                rel += '/';
            }
            rel += part;
        }
    }
    return rel;
}

std::optional<std::string> SafeLeaf(std::string_view raw)
{
    const auto rel = SafeRelPath(raw, false, nullptr);
    if (!rel || rel->empty())
    {
        return std::nullopt;
    }
    const std::size_t slash = rel->rfind('/');
    const std::string_view leaf =
        core::TrimAscii(slash == std::string::npos ? std::string_view(*rel)
                                                   : std::string_view(*rel).substr(slash + 1U));
    return (leaf.empty() || leaf == "." || leaf == "..") ? std::nullopt
                                                         : std::optional<std::string>(leaf);
}

std::vector<std::string> ParseCueFiles(std::string_view text)
{
    if (text.starts_with("\xEF\xBB\xBF"))
    {
        text.remove_prefix(3U);
    }
    std::vector<std::string> out;
    std::unordered_set<std::string> seen;
    for (const std::string_view line : core::SplitTrimmed(text, '\n'))
    {
        if (line.size() < 5U || !core::StartsWithIgnoreCaseAscii(line, "FILE") ||
            (line[4] != ' ' && line[4] != '\t'))
        {
            continue;
        }
        const std::string_view rest = core::TrimAscii(line.substr(4U));
        std::string_view ref;
        if (rest.starts_with('"'))
        {
            const std::size_t end = rest.find('"', 1U);
            if (end == std::string_view::npos || end <= 1U)
            {
                continue;
            }
            ref = rest.substr(1U, end - 1U);
        }
        else
        {
            const std::size_t sp = rest.find_first_of(" \t");
            ref = sp == std::string_view::npos ? rest : rest.substr(0U, sp);
        }
        if (const auto leaf = SafeLeaf(ref); leaf && seen.insert(core::LowerAscii(*leaf)).second)
        {
            out.push_back(*leaf);
        }
    }
    return out;
}

bool InsideRoot(const fs::path& root_canon, const fs::path& candidate, std::string_view raw_name,
                std::string& err)
{
    std::error_code ec;
    const fs::path canon = fs::weakly_canonical(candidate, ec);
    const std::string root = root_canon.generic_string();
    const std::string prefix = root.ends_with('/') ? root : root + '/';
    if (ec || !canon.generic_string().starts_with(prefix))
    {
        err = std::format("Rejected unsafe path in zip archive: {}", raw_name);
        return false;
    }
    return true;
}

struct StreamSink
{
    std::FILE* file = nullptr;
    std::vector<std::uint8_t>* mem = nullptr;
    const RedumpTrack* redump = nullptr;
    std::uint64_t max_bytes = 0ULL;
    std::uint64_t* budget_used = nullptr;
    bool require_non_empty = false;
    bool is_zip = false;
    int idx = 1;
    int count = 1;
    std::string label;
    std::uint64_t base_done = 0ULL;
    std::uint64_t total_bytes = 0ULL;
    const bof3_android_disc_callbacks* cb = nullptr;
    Sha1State sha1{};
    std::uint64_t written = 0ULL;
    std::uint64_t next_report = 0ULL;

    bool Write(std::span<const std::uint8_t> data, std::string& err)
    {
        if (budget_used != nullptr)
        {
            if (data.size() > kMaxZipBytes || *budget_used > kMaxZipBytes - data.size())
            {
                err = "Archive exceeds maximum supported size.";
                return false;
            }
            *budget_used += data.size();
        }
        if (max_bytes > 0ULL && (data.size() > max_bytes || written > max_bytes - data.size()))
        {
            err = is_zip ? "Archive exceeds maximum supported size."
                         : std::format("File is too large: {}", label);
            return false;
        }
        if (redump != nullptr &&
            (data.size() > redump->size || written > redump->size - data.size()))
        {
            err = std::format("Wrong size for {} (file is larger than expected {} bytes).",
                              redump->name, redump->size);
            return false;
        }
        if (redump != nullptr)
        {
            sha1.Update(data);
        }
        if (file != nullptr && std::fwrite(data.data(), 1U, data.size(), file) != data.size())
        {
            err = std::format("Write failed for {}", label);
            return false;
        }
        if (mem != nullptr)
        {
            mem->insert(mem->end(), data.begin(), data.end());
        }
        written += data.size();
        if (written >= next_report || (redump != nullptr && written == redump->size))
        {
            Progress(cb, idx, count, label, base_done + written,
                     total_bytes > 0ULL ? total_bytes : written);
            next_report = written + kProgressStep;
        }
        return true;
    }

    bool Finish(std::string& err)
    {
        if (redump != nullptr)
        {
            if (written != redump->size)
            {
                err = std::format("Wrong size for {} (expected {} bytes, got {} bytes).",
                                  redump->name, redump->size, written);
                return false;
            }
            if (sha1.Finalize() != redump->sha1)
            {
                err =
                    std::format("Checksum mismatch for {}. Please select the Redump US disc image.",
                                redump->name);
                return false;
            }
            return true;
        }
        if (require_non_empty && written == 0ULL)
        {
            err = std::format("File is empty: {}", label);
            return false;
        }
        if (file != nullptr && total_bytes == 0ULL && !is_zip)
        {
            Progress(cb, idx, count, label, written, written);
        }
        return true;
    }
};

bool StreamFromFd(int fd, bool seek_start, StreamSink& sink, std::string_view cancel_msg,
                  std::string& err)
{
    if (seek_start)
    {
        (void)SeekFd(fd, 0ULL);
    }
    std::vector<std::uint8_t> buf(kIoBufBytes);
    Progress(sink.cb, sink.idx, sink.count, sink.label, sink.base_done, sink.total_bytes);
    while (true)
    {
        if (Cancelled(sink.cb))
        {
            err = std::string(cancel_msg);
            return false;
        }
        const std::int64_t n = ReadFd(fd, buf.data(), buf.size());
        if (n < 0)
        {
            err = std::format("Read failed for {}", sink.label);
            return false;
        }
        if (n == 0)
        {
            break;
        }
        if (!sink.Write({buf.data(), static_cast<std::size_t>(n)}, err))
        {
            return false;
        }
    }
    return sink.Finish(err);
}

struct ZipMeta
{
    std::string name;
    std::uint16_t flags = 0U;
    std::uint16_t method = 0U;
    std::uint64_t comp_size = 0ULL;
    std::uint64_t uncomp_size = 0ULL;
    std::uint64_t lfh_offset = 0ULL;
    std::uint32_t ext_attr = 0U;
};

bool InflateZip(int zip_fd, const ZipMeta& m, StreamSink& sink, std::string& err)
{
    if (m.method != 0U && m.method != 8U)
    {
        err = "Unsupported compression method in zip archive.";
        return false;
    }
    std::array<std::uint8_t, 30> lfh{};
    if (SeekFd(zip_fd, m.lfh_offset) < 0 || !ReadExactFd(zip_fd, lfh.data(), lfh.size()) ||
        core::ReadLe32(lfh.data()) != kSigLfh)
    {
        err = "Invalid local header in zip archive.";
        return false;
    }
    const std::uint64_t data_off =
        m.lfh_offset + 30ULL + core::ReadLe16(lfh.data() + 26U) + core::ReadLe16(lfh.data() + 28U);
    if (SeekFd(zip_fd, data_off) < 0)
    {
        err = "Failed to seek to zip entry data.";
        return false;
    }
    const bool deflated = m.method == 8U;
    z_stream zs{};
    if (deflated && inflateInit2(&zs, -MAX_WBITS) != Z_OK)
    {
        err = "Failed to initialize zlib inflate.";
        return false;
    }
    const ScopeExit end_z(
        [deflated, &zs]() noexcept
        {
            if (deflated)
            {
                (void)inflateEnd(&zs);
            }
        });
    std::vector<std::uint8_t> in_buf(kZipBufBytes);
    std::vector<std::uint8_t> out_buf(deflated ? kZipBufBytes : 0U);
    std::uint64_t rem = m.comp_size;
    int rc = Z_OK;
    Progress(sink.cb, sink.idx, sink.count, sink.label, sink.base_done, sink.total_bytes);
    while (deflated ? (rc != Z_STREAM_END) : (rem > 0ULL))
    {
        if (Cancelled(sink.cb))
        {
            err = "Import cancelled.";
            return false;
        }
        if ((!deflated || zs.avail_in == 0U) && rem > 0ULL)
        {
            const auto want = static_cast<std::size_t>(std::min<std::uint64_t>(rem, in_buf.size()));
            const std::int64_t n = ReadFd(zip_fd, in_buf.data(), want);
            if (n <= 0)
            {
                err = deflated ? "Unexpected end of compressed zip entry."
                               : "Unexpected end of zip archive.";
                return false;
            }
            rem -= static_cast<std::uint64_t>(n);
            if (!deflated)
            {
                if (!sink.Write({in_buf.data(), static_cast<std::size_t>(n)}, err))
                {
                    return false;
                }
                continue;
            }
            zs.next_in = in_buf.data();
            zs.avail_in = static_cast<uInt>(n);
        }
        zs.next_out = out_buf.data();
        zs.avail_out = static_cast<uInt>(out_buf.size());
        rc = inflate(&zs, Z_NO_FLUSH);
        if (rc != Z_OK && rc != Z_STREAM_END)
        {
            err = "Corrupt deflate stream in zip archive.";
            return false;
        }
        const std::size_t out_n = out_buf.size() - zs.avail_out;
        if (out_n > 0U && !sink.Write({out_buf.data(), out_n}, err))
        {
            return false;
        }
        if (rc != Z_STREAM_END && zs.avail_in == 0U && rem == 0ULL && out_n == 0U)
        {
            err = "Truncated deflate stream in zip archive.";
            return false;
        }
    }
    return sink.Finish(err);
}

struct Entry
{
    std::string name;
    std::string parent;
    int depth = 0;
    int fd = -1;
    std::optional<std::size_t> zip_idx;
};

struct DiscView
{
    enum class Kind : std::uint8_t
    {
        None,
        RedumpComplete,
        RedumpDamaged,
        CustomCue,
        SingleImage
    };
    Kind kind = Kind::None;
    int redump_present = 0;
    int redump_exact = 0;
    std::uint64_t redump_bytes = 0ULL;
    fs::path primary;
    std::unordered_map<std::string, fs::path> files;
};

// Single directory scan for inspect, verify, and primary_path.
DiscView InspectInstalled(const fs::path& dir)
{
    DiscView out;
    std::error_code ec;
    if (!fs::is_directory(dir, ec))
    {
        return out;
    }
    std::vector<fs::path> cues, images;
    for (const auto& e : fs::directory_iterator(dir, ec))
    {
        std::error_code fe;
        if (ec || !e.is_regular_file(fe))
        {
            continue;
        }
        const std::string name = e.path().filename().string();
        out.files.emplace(core::LowerAscii(name), e.path());
        if (EndsWithCi(name, ".cue"))
        {
            cues.push_back(e.path());
        }
        else if (ImageRank(name) >= 0)
        {
            images.push_back(e.path());
        }
    }
    for (const RedumpTrack& t : kRedumpTracks)
    {
        const fs::path p = dir / t.name;
        std::error_code fe;
        if (!fs::is_regular_file(p, fe))
        {
            continue;
        }
        ++out.redump_present;
        if (const std::uint64_t len = fs::file_size(p, fe); !fe)
        {
            out.redump_bytes += len;
            if (len == t.size)
            {
                ++out.redump_exact;
            }
        }
    }
    constexpr int kTotal = static_cast<int>(kRedumpTracks.size());
    if (out.redump_exact == kTotal || out.redump_present == kTotal)
    {
        out.kind = out.redump_exact == kTotal ? DiscView::Kind::RedumpComplete
                                              : DiscView::Kind::RedumpDamaged;
        out.primary = dir / kRedumpTracks[0].name;
        return out;
    }
    if (!cues.empty())
    {
        std::ranges::sort(cues,
                          [](const fs::path& a, const fs::path& b)
                          {
                              return core::LowerAscii(a.filename().string()) <
                                     core::LowerAscii(b.filename().string());
                          });
        out.primary = cues.front();
        for (const fs::path& c : cues)
        {
            if (core::EqualsIgnoreCaseAscii(c.filename().string(), kRedumpTracks[0].name))
            {
                out.primary = c;
                break;
            }
        }
        out.kind = DiscView::Kind::CustomCue;
        return out;
    }
    if (!images.empty())
    {
        std::ranges::sort(images,
                          [](const fs::path& a, const fs::path& b)
                          {
                              const std::string an = a.filename().string(),
                                                bn = b.filename().string();
                              const int ar = ImageRank(an), br = ImageRank(bn);
                              return ar != br ? ar < br
                                              : core::LowerAscii(an) < core::LowerAscii(bn);
                          });
        out.kind = DiscView::Kind::SingleImage;
        out.primary = images.front();
        return out;
    }
    if (out.redump_present > 0)
    {
        out.kind = DiscView::Kind::RedumpDamaged;
        out.primary = dir / kRedumpTracks[0].name;
    }
    return out;
}

struct CueScan
{
    bool readable = false;
    std::vector<std::string> refs;
    std::vector<fs::path> found;
    std::uint64_t total_bytes = 0ULL;
};

CueScan ScanCue(const DiscView& disc, bool require_all, std::string& err)
{
    CueScan scan;
    std::error_code ec;
    const std::string cue_name = disc.primary.filename().string();
    const std::uint64_t sz =
        fs::is_regular_file(disc.primary, ec) ? fs::file_size(disc.primary, ec) : 0ULL;
    if (ec || (require_all && sz == 0ULL) || sz > kMaxCueBytes)
    {
        err = ec ? std::format("Cannot open {}", cue_name)
                 : (sz == 0ULL ? std::format("CUE sheet is empty: {}", cue_name)
                               : std::format("File is too large: {}", cue_name));
        return scan;
    }
    const auto bytes = core::ReadFileBytes(disc.primary, &err);
    if (!bytes)
    {
        return scan;
    }
    scan.readable = true;
    scan.refs = ParseCueFiles({reinterpret_cast<const char*>(bytes->data()), bytes->size()});
    if (scan.refs.empty() || bytes->empty())
    {
        if (require_all)
        {
            err = std::format("CUE sheet lists no FILE tracks: {}", cue_name);
        }
        return scan;
    }
    scan.total_bytes = bytes->size();
    if (require_all)
    {
        scan.found.push_back(disc.primary);
    }
    for (const std::string& ref : scan.refs)
    {
        const auto it = disc.files.find(core::LowerAscii(ref));
        std::error_code fe;
        const std::uint64_t len = (it != disc.files.end() && fs::is_regular_file(it->second, fe))
                                      ? fs::file_size(it->second, fe)
                                      : 0ULL;
        if (it == disc.files.end() || fe || len == 0ULL)
        {
            if (require_all)
            {
                err = (it == disc.files.end())
                          ? std::format("Missing track referenced by CUE: {}", ref)
                          : std::format("Track file is empty: {}", it->second.filename().string());
                scan.found.clear();
                return scan;
            }
            continue;
        }
        scan.found.push_back(it->second);
        scan.total_bytes += len;
    }
    return scan;
}

template <typename BodyFn>
bool RunStaging(const fs::path& files_dir, const bof3_android_disc_callbacks* cb, std::string& err,
                BodyFn&& body)
{
    const fs::path staging = files_dir / kStagingDir;
    RemoveTree(staging);
    std::error_code ec;
    fs::create_directories(staging, ec);
    const fs::path staging_canon = ec ? fs::path{} : fs::weakly_canonical(staging, ec);
    if (ec || !fs::is_directory(staging_canon, ec))
    {
        err = "Cannot create the import folder.";
        return false;
    }
    bool swapped = false;
    const ScopeExit cleanup(
        [&]() noexcept
        {
            if (!swapped)
            {
                RemoveTree(staging);
            }
        });
    if (!body(staging_canon))
    {
        return false;
    }
    if (Cancelled(cb))
    {
        err = "Import cancelled.";
        return false;
    }
    const fs::path target = files_dir / kDiscDir;
    const fs::path backup = files_dir / kBackupDir;
    RemoveTree(backup);
    const bool had_target = fs::exists(target, ec);
    if (had_target)
    {
        fs::rename(target, backup, ec);
        if (ec)
        {
            err = "Cannot replace the existing disc folder.";
            return false;
        }
    }
    fs::rename(staging, target, ec);
    if (ec)
    {
        if (had_target)
        {
            std::error_code rec;
            fs::rename(backup, target, rec);
            err = rec ? "Cannot finish the import or restore the previous disc."
                      : "Cannot finish the import.";
        }
        else
        {
            err = "Cannot finish the import.";
        }
        return false;
    }
    RemoveTree(backup);
    swapped = true;
    return true;
}

bool TransferEntry(const Entry& e, int zip_fd, std::span<const ZipMeta> metas, const fs::path& dest,
                   const fs::path& root_canon, const RedumpTrack* redump, std::uint64_t* zip_used,
                   int idx, int count, const std::string& label, std::uint64_t base_done,
                   std::uint64_t total_bytes, const bof3_android_disc_callbacks* cb,
                   std::string& err)
{
    if (!InsideRoot(root_canon, dest, e.name, err))
    {
        return false;
    }
    core::UniqueFile out(std::fopen(dest.string().c_str(), "wb"));
    if (!out)
    {
        err = std::format("Cannot write {}", label);
        return false;
    }
    StreamSink sink{.file = out.get(),
                    .redump = redump,
                    .budget_used = e.zip_idx ? zip_used : nullptr,
                    .require_non_empty = redump == nullptr,
                    .idx = idx,
                    .count = count,
                    .label = label,
                    .base_done = base_done,
                    .total_bytes = total_bytes,
                    .cb = cb};
    const bool ok = e.zip_idx ? InflateZip(zip_fd, metas[*e.zip_idx], sink, err)
                              : StreamFromFd(e.fd, true, sink, "Import cancelled.", err);
    if (!ok)
    {
        return false;
    }
    if (!SyncClose(out))
    {
        err = std::format("Failed to finalize {}", label);
        return false;
    }
    return true;
}

std::unordered_map<std::string, const Entry*> MatchRedump(const std::vector<Entry>& entries)
{
    auto scan = [](std::span<const Entry* const> group)
    {
        std::unordered_map<std::string, const Entry*> exact, lower;
        for (const Entry* e : group)
        {
            for (const RedumpTrack& t : kRedumpTracks)
            {
                const std::string key(t.name);
                if (e->name == t.name)
                {
                    exact.emplace(key, e);
                }
                else if (core::EqualsIgnoreCaseAscii(e->name, t.name))
                {
                    lower.emplace(key, e);
                }
            }
        }
        for (const auto& [k, v] : exact)
        {
            lower[k] = v;
        }
        return lower;
    };
    std::map<std::string, std::vector<const Entry*>> by_parent;
    std::vector<const Entry*> all;
    all.reserve(entries.size());
    for (const Entry& e : entries)
    {
        by_parent[e.parent].push_back(&e);
        all.push_back(&e);
    }
    for (const auto& [_, g] : by_parent)
    {
        if (auto m = scan(g); m.size() == kRedumpTracks.size())
        {
            return m;
        }
    }
    return scan(all);
}

bool ImportEntries(const fs::path& files_dir, const fs::path* active_staging,
                   const std::vector<Entry>& entries, int zip_fd, std::span<const ZipMeta> metas,
                   std::uint64_t* zip_used, const bof3_android_disc_callbacks* cb,
                   std::string_view not_found, std::string& err)
{
    if (Cancelled(cb))
    {
        err = "Import cancelled.";
        return false;
    }
    if (entries.empty())
    {
        err = std::string(not_found);
        return false;
    }
    auto run_into = [&](auto&& fn)
    {
        return active_staging != nullptr ? fn(*active_staging) : RunStaging(files_dir, cb, err, fn);
    };

    if (const auto redump = MatchRedump(entries); redump.size() == kRedumpTracks.size())
    {
        return run_into(
            [&](const fs::path& st)
            {
                std::uint64_t done = 0ULL;
                for (std::size_t i = 0; i < kRedumpTracks.size(); ++i)
                {
                    const RedumpTrack& t = kRedumpTracks[i];
                    const auto it = redump.find(std::string(t.name));
                    if (it == redump.end() || it->second == nullptr)
                    {
                        err = std::format("Missing {}", t.name);
                        return false;
                    }
                    if (!TransferEntry(*it->second, zip_fd, metas, st / t.name, st, &t, zip_used,
                                       static_cast<int>(i + 1U),
                                       static_cast<int>(kRedumpTracks.size()), std::string(t.name),
                                       done, kRedumpTotalBytes, cb, err))
                    {
                        return false;
                    }
                    done += t.size;
                }
                return true;
            });
    }

    // Try custom CUE sheets sorted by shallowest depth then name.
    std::vector<const Entry*> cues;
    for (const Entry& e : entries)
    {
        if (EndsWithCi(e.name, ".cue"))
        {
            cues.push_back(&e);
        }
    }
    std::ranges::sort(cues,
                      [](const Entry* a, const Entry* b)
                      {
                          return a->depth != b->depth
                                     ? a->depth < b->depth
                                     : core::LowerAscii(a->name) < core::LowerAscii(b->name);
                      });
    std::string first_cue_err;
    for (const Entry* cue : cues)
    {
        if (Cancelled(cb))
        {
            err = "Import cancelled.";
            return false;
        }
        std::vector<std::uint8_t> cue_bytes;
        std::string local_err;
        StreamSink sink{.mem = &cue_bytes,
                        .max_bytes = kMaxCueBytes,
                        .budget_used = cue->zip_idx ? zip_used : nullptr,
                        .label = cue->name,
                        .cb = cb};
        const bool read_ok =
            cue->zip_idx ? InflateZip(zip_fd, metas[*cue->zip_idx], sink, local_err)
                         : StreamFromFd(cue->fd, true, sink, "Import cancelled.", local_err);
        if (!read_ok || cue_bytes.empty())
        {
            if (first_cue_err.empty())
            {
                first_cue_err =
                    read_ok ? std::format("CUE sheet is empty: {}", cue->name) : local_err;
            }
            continue;
        }
        const auto refs =
            ParseCueFiles({reinterpret_cast<const char*>(cue_bytes.data()), cue_bytes.size()});
        if (refs.empty())
        {
            if (first_cue_err.empty())
            {
                first_cue_err = std::format("CUE sheet lists no FILE tracks: {}", cue->name);
            }
            continue;
        }
        std::unordered_map<std::string, const Entry*> same, any;
        for (const Entry& e : entries)
        {
            const std::string lc = core::LowerAscii(e.name);
            any.emplace(lc, &e);
            if (e.parent == cue->parent)
            {
                same.emplace(lc, &e);
            }
        }
        std::vector<std::pair<const Entry*, std::string>> tracks;
        bool all_found = true;
        for (const std::string& ref : refs)
        {
            const std::string lc = core::LowerAscii(ref);
            const auto it = same.find(lc), ait = any.find(lc);
            const Entry* m =
                it != same.end() ? it->second : (ait != any.end() ? ait->second : nullptr);
            if (m == nullptr)
            {
                all_found = false;
                break;
            }
            tracks.emplace_back(m, ref);
        }
        if (!all_found)
        {
            if (first_cue_err.empty())
            {
                first_cue_err = std::format("Missing track file(s) referenced by {}", cue->name);
            }
            continue;
        }
        const auto cue_leaf = SafeLeaf(cue->name);
        if (!cue_leaf)
        {
            err = std::format("Invalid filename: {}", cue->name);
            return false;
        }
        return run_into(
            [&](const fs::path& st)
            {
                if (!InsideRoot(st, st / *cue_leaf, cue->name, err) ||
                    !WriteSync(st / *cue_leaf, cue_bytes, *cue_leaf, err))
                {
                    return false;
                }
                const int total = static_cast<int>(tracks.size() + 1U);
                Progress(cb, 1, total, *cue_leaf, cue_bytes.size(), cue_bytes.size());
                for (std::size_t i = 0; i < tracks.size(); ++i)
                {
                    if (!TransferEntry(*tracks[i].first, zip_fd, metas, st / tracks[i].second, st,
                                       nullptr, zip_used, static_cast<int>(i + 2U), total,
                                       tracks[i].second, 0ULL, 0ULL, cb, err))
                    {
                        return false;
                    }
                }
                return true;
            });
    }

    // Fall back to best single-file disc image.
    const Entry* best = nullptr;
    int best_rank = std::numeric_limits<int>::max();
    for (const Entry& e : entries)
    {
        const int r = ImageRank(e.name);
        if (r >= 0 && (best == nullptr || e.depth < best->depth ||
                       (e.depth == best->depth && r < best_rank) ||
                       (e.depth == best->depth && r == best_rank &&
                        core::LowerAscii(e.name) < core::LowerAscii(best->name))))
        {
            best = &e;
            best_rank = r;
        }
    }
    if (best != nullptr)
    {
        const auto leaf = SafeLeaf(best->name);
        if (!leaf)
        {
            err = std::format("Invalid filename: {}", best->name);
            return false;
        }
        return run_into(
            [&](const fs::path& st)
            {
                return TransferEntry(*best, zip_fd, metas, st / *leaf, st, nullptr, zip_used, 1, 1,
                                     *leaf, 0ULL, 0ULL, cb, err);
            });
    }

    err = !first_cue_err.empty() ? first_cue_err : std::string(not_found);
    return false;
}

bool ImportZipFd(const fs::path& files_dir, int raw_fd, const bof3_android_disc_callbacks* cb,
                 std::string& err)
{
    return RunStaging(
        files_dir, cb, err,
        [&](const fs::path& st)
        {
            int zip_fd = raw_fd, spill_fd = -1;
            fs::path spill_path;
            const ScopeExit close_spill(
                [&]() noexcept
                {
                    CloseFd(spill_fd);
                    if (!spill_path.empty())
                    {
                        std::error_code ec;
                        fs::remove(spill_path, ec);
                    }
                });
            auto file_sz = FileSizeFd(zip_fd);
            if (!file_sz)
            {
                spill_path = st / ".archive.zip";
                core::UniqueFile spill(std::fopen(spill_path.string().c_str(), "wb"));
                StreamSink sink{.file = spill.get(),
                                .max_bytes = kMaxZipBytes,
                                .is_zip = true,
                                .label = ".archive.zip",
                                .cb = cb};
                if (!spill || !StreamFromFd(raw_fd, false, sink, "Import cancelled.", err) ||
                    !SyncClose(spill))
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
                file_sz = FileSizeFd(zip_fd);
            }
            if (!file_sz || *file_sz < 22ULL)
            {
                err = "Invalid or truncated zip archive.";
                return false;
            }
            const std::uint64_t tail_len = std::min<std::uint64_t>(*file_sz, 65535ULL + 22ULL);
            std::vector<std::uint8_t> tail(static_cast<std::size_t>(tail_len));
            if (SeekFd(zip_fd, *file_sz - tail_len) < 0 ||
                !ReadExactFd(zip_fd, tail.data(), tail.size()))
            {
                err = "Failed reading zip trailer.";
                return false;
            }
            std::optional<std::size_t> eocd_pos;
            for (std::size_t i = tail.size() - 21U; i-- > 0U;)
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
            const std::uint32_t cd_off = core::ReadLe32(eocd + 16U);
            if (cd_count == 0U || cd_count > kMaxZipEntries ||
                static_cast<std::uint64_t>(cd_off) + cd_size > *file_sz)
            {
                err = cd_count == 0U
                          ? "ZIP archive is empty."
                          : (cd_count > kMaxZipEntries ? "Archive contains too many entries."
                                                       : "ZIP central directory is out of bounds.");
                return false;
            }
            std::vector<std::uint8_t> cd(cd_size);
            if (SeekFd(zip_fd, cd_off) < 0 || !ReadExactFd(zip_fd, cd.data(), cd.size()))
            {
                err = "Failed reading zip central directory.";
                return false;
            }
            std::vector<ZipMeta> metas;
            std::vector<Entry> candidates;
            std::uint64_t planned = 0ULL;
            std::size_t off = 0U;
            for (std::uint16_t i = 0U; i < cd_count; ++i)
            {
                if (Cancelled(cb))
                {
                    err = "Import cancelled.";
                    return false;
                }
                if (off + 46U > cd.size() || core::ReadLe32(cd.data() + off) != kSigCd)
                {
                    err = "Corrupt zip central directory.";
                    return false;
                }
                const std::uint8_t* h = cd.data() + off;
                const std::uint16_t nlen = core::ReadLe16(h + 28U);
                const std::size_t next =
                    off + 46U + nlen + core::ReadLe16(h + 30U) + core::ReadLe16(h + 32U);
                if (next > cd.size())
                {
                    err = "Truncated zip central directory entry.";
                    return false;
                }
                ZipMeta m{std::string(reinterpret_cast<const char*>(h + 46U), nlen),
                          core::ReadLe16(h + 8U),
                          core::ReadLe16(h + 10U),
                          core::ReadLe32(h + 20U),
                          core::ReadLe32(h + 24U),
                          core::ReadLe32(h + 42U),
                          core::ReadLe32(h + 38U)};
                off = next;
                if ((m.flags & 1U) != 0U)
                {
                    err = "Encrypted zip archives are not supported.";
                    return false;
                }
                if (((m.ext_attr >> 16U) & 0xF000U) == 0xA000U)
                {
                    err = std::format("Rejected symlink in zip archive: {}", m.name);
                    return false;
                }
                const auto rel = SafeRelPath(m.name, true, &err);
                if (!rel)
                {
                    return false;
                }
                if (rel->empty() || m.name.ends_with('/') || m.name.ends_with('\\') ||
                    std::string_view(*rel).substr(0U, rel->find('/')) == "__MACOSX")
                {
                    continue;
                }
                if (m.method != 0U && m.method != 8U)
                {
                    err = "Unsupported compression method in zip archive.";
                    return false;
                }
                if (m.uncomp_size > kMaxZipBytes || planned > kMaxZipBytes - m.uncomp_size)
                {
                    err = "Archive exceeds maximum supported size.";
                    return false;
                }
                planned += m.uncomp_size;
                const std::size_t sl = rel->rfind('/');
                std::string parent = sl == std::string::npos ? std::string{} : rel->substr(0U, sl);
                std::string leaf = sl == std::string::npos ? *rel : rel->substr(sl + 1U);
                const int depth =
                    parent.empty() ? 0 : 1 + static_cast<int>(std::ranges::count(parent, '/'));
                if (depth <= kMaxScanDepth && !EndsWithCi(leaf, ".zip"))
                {
                    const std::size_t idx = metas.size();
                    metas.push_back(std::move(m));
                    candidates.push_back({std::move(leaf), std::move(parent), depth, -1, idx});
                }
            }
            std::uint64_t zip_used = 0ULL;
            return ImportEntries(files_dir, &st, candidates, zip_fd, metas, &zip_used, cb,
                                 "ZIP archive contains no supported disc files.", err);
        });
}

bool VerifyFile(const fs::path& path, const RedumpTrack* redump, int idx, int count,
                std::uint64_t base_done, std::uint64_t total_bytes,
                const bof3_android_disc_callbacks* cb, std::string& err)
{
    const std::string label = path.filename().string();
    const int fd = OpenReadFd(path);
    if (fd < 0)
    {
        err = redump != nullptr ? std::format("Missing {}", redump->name)
                                : std::format("Cannot open {}", label);
        return false;
    }
    const ScopeExit close_fd([fd]() noexcept { CloseFd(fd); });
    StreamSink sink{.redump = redump,
                    .require_non_empty = redump == nullptr,
                    .idx = idx,
                    .count = count,
                    .label = label,
                    .base_done = base_done,
                    .total_bytes = total_bytes,
                    .cb = cb};
    return StreamFromFd(fd, true, sink, "Verification cancelled.", err);
}

void FillStatus(bof3_android_disc_status* out, int installed, int redump_exact,
                std::string_view fmt, std::string_view primary, int present, int total,
                std::uint64_t bytes, std::uint64_t expected, std::string_view summary) noexcept
{
    std::memset(out, 0, sizeof(*out));
    out->installed = installed;
    out->redump_exact = redump_exact;
    out->present_tracks = present;
    out->total_tracks = total;
    out->installed_bytes = bytes;
    out->expected_bytes = expected;
    CopyCStr(out->format_label, sizeof(out->format_label), fmt);
    CopyCStr(out->primary_name, sizeof(out->primary_name), primary);
    CopyCStr(out->summary, sizeof(out->summary), summary);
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
        constexpr int kTracks = static_cast<int>(kRedumpTracks.size());
        const DiscView disc = InspectInstalled(fs::path(files_dir) / kDiscDir);
        std::error_code ec;
        switch (disc.kind)
        {
        case DiscView::Kind::RedumpComplete:
            FillStatus(out_status, 1, 1, "Redump US", kRedumpTracks[0].name, disc.redump_present,
                       kTracks, disc.redump_bytes, kRedumpTotalBytes,
                       std::format("{}/{} Redump US tracks ready ({})", disc.redump_present,
                                   kTracks, FormatSize(disc.redump_bytes)));
            return 0;
        case DiscView::Kind::RedumpDamaged:
            FillStatus(out_status, 0, 0, "Redump US", kRedumpTracks[0].name, disc.redump_present,
                       kTracks, disc.redump_bytes, kRedumpTotalBytes,
                       std::format("Incomplete or damaged disc ({}/{} tracks match size).",
                                   disc.redump_exact, kTracks));
            return 0;
        case DiscView::Kind::CustomCue:
        {
            const std::string name = disc.primary.filename().string();
            std::string ignore;
            const CueScan scan = ScanCue(disc, false, ignore);
            if (!scan.readable)
            {
                const std::uint64_t len = fs::file_size(disc.primary, ec);
                const std::uint64_t b = ec ? 0ULL : len;
                FillStatus(out_status, 0, 0, "CUE + BIN", name, 1, 1, b, b,
                           std::format("Could not read CUE sheet: {}", name));
                return 0;
            }
            if (!scan.refs.empty() && scan.total_bytes > 0ULL)
            {
                const auto found = static_cast<int>(scan.found.size());
                const bool full = scan.found.size() == scan.refs.size();
                const std::string msg =
                    full ? std::format("{} ({} {}, {})", name, scan.refs.size(),
                                       scan.refs.size() == 1U ? "track" : "tracks",
                                       FormatSize(scan.total_bytes))
                         : std::format("Incomplete CUE disc ({}/{} referenced tracks present).",
                                       found, scan.refs.size());
                FillStatus(out_status, full ? 1 : 0, 0, "CUE + BIN", name, found + 1,
                           static_cast<int>(scan.refs.size() + 1U), scan.total_bytes,
                           scan.total_bytes, msg);
                return 0;
            }
            if (disc.redump_present > 0)
            {
                FillStatus(out_status, 0, 0, "Redump US", kRedumpTracks[0].name,
                           disc.redump_present, kTracks, disc.redump_bytes, kRedumpTotalBytes,
                           std::format("Incomplete or damaged disc ({}/{} tracks match size).",
                                       disc.redump_exact, kTracks));
                return 0;
            }
            break;
        }
        case DiscView::Kind::SingleImage:
        {
            const std::string name = disc.primary.filename().string();
            const std::uint64_t len = fs::file_size(disc.primary, ec);
            const bool ok = !ec && len > 0ULL;
            const int rank = ImageRank(name);
            const std::string_view fmt =
                rank >= 0 ? kSingleExts[static_cast<std::size_t>(rank)].second : "BIN";
            FillStatus(out_status, ok ? 1 : 0, 0, fmt, name, 1, 1, ok ? len : 0ULL, ok ? len : 0ULL,
                       ok ? std::format("{} ({})", name, FormatSize(len))
                          : std::format("Installed image is empty: {}", name));
            return 0;
        }
        case DiscView::Kind::None:
            break;
        }
        FillStatus(out_status, 0, 0, "None", "", 0, kTracks, 0ULL, kRedumpTotalBytes,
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
            CopyCStr(err_buf, err_buf_len, "Invalid files directory.");
            return -EINVAL;
        }
        const fs::path dir = fs::path(files_dir) / kDiscDir;
        std::error_code ec;
        if (!fs::is_directory(dir, ec))
        {
            CopyCStr(err_buf, err_buf_len, "No disc image is installed.");
            return -ENOENT;
        }
        const DiscView disc = InspectInstalled(dir);
        std::string err;
        bool ok = false;
        if (disc.kind == DiscView::Kind::RedumpComplete ||
            disc.kind == DiscView::Kind::RedumpDamaged)
        {
            ok = true;
            std::uint64_t done = 0ULL;
            for (std::size_t i = 0; i < kRedumpTracks.size(); ++i)
            {
                if (!VerifyFile(dir / kRedumpTracks[i].name, &kRedumpTracks[i],
                                static_cast<int>(i + 1U), static_cast<int>(kRedumpTracks.size()),
                                done, kRedumpTotalBytes, callbacks, err))
                {
                    ok = false;
                    break;
                }
                done += kRedumpTracks[i].size;
            }
        }
        else if (disc.kind == DiscView::Kind::CustomCue)
        {
            const CueScan scan = ScanCue(disc, true, err);
            ok = !scan.found.empty();
            std::uint64_t done = 0ULL;
            for (std::size_t i = 0; ok && i < scan.found.size(); ++i)
            {
                ok = VerifyFile(scan.found[i], nullptr, static_cast<int>(i + 1U),
                                static_cast<int>(scan.found.size()), done, scan.total_bytes,
                                callbacks, err);
                done += fs::file_size(scan.found[i], ec);
            }
        }
        else if (disc.kind == DiscView::Kind::SingleImage)
        {
            const std::uint64_t len = fs::file_size(disc.primary, ec);
            ok = !ec && len > 0ULL &&
                 VerifyFile(disc.primary, nullptr, 1, 1, 0ULL, len, callbacks, err);
            if (!ok && err.empty())
            {
                err = std::format("Disc file is missing or empty: {}",
                                  disc.primary.filename().string());
            }
        }
        else
        {
            err = "No disc image is installed.";
        }
        if (!ok)
        {
            CopyCStr(err_buf, err_buf_len, err);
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
        const DiscView disc = InspectInstalled(fs::path(files_dir) / kDiscDir);
        const fs::path chosen = disc.primary.empty()
                                    ? (fs::path(files_dir) / kDiscDir / kRedumpTracks[0].name)
                                    : disc.primary;
        const std::string text = chosen.string();
        if (text.size() >= out_path_len)
        {
            return -ENAMETOOLONG;
        }
        CopyCStr(out_path, out_path_len, text);
        return 0;
    }

    int bof3_android_disc_import_fds(const char* files_dir, const bof3_android_fd_entry* entries,
                                     size_t entry_count,
                                     const bof3_android_disc_callbacks* callbacks,
                                     bof3_android_disc_status* out_status, char* err_buf,
                                     size_t err_buf_len)
    {
        if (files_dir == nullptr || (entries == nullptr && entry_count > 0U))
        {
            CopyCStr(err_buf, err_buf_len,
                     files_dir == nullptr ? "Invalid files directory." : "Invalid entry list.");
            return -EINVAL;
        }
        std::vector<Entry> owned;
        owned.reserve(entry_count);
        for (std::size_t i = 0; i < entry_count; ++i)
        {
            if (entries[i].name != nullptr && entries[i].fd >= 0)
            {
                owned.push_back({entries[i].name,
                                 entries[i].parent_id != nullptr ? entries[i].parent_id : "",
                                 entries[i].depth, entries[i].fd, std::nullopt});
            }
        }
        const fs::path root(files_dir);
        std::string err;
        bool ok = ImportEntries(
            root, nullptr, owned, -1, {}, nullptr, callbacks,
            "No supported disc image found (.cue+.bin, .iso, .img, .bin, .bfs, .zip).", err);
        if (!ok && !Cancelled(callbacks))
        {
            const Entry* best_zip = nullptr;
            for (const Entry& e : owned)
            {
                if (EndsWithCi(e.name, ".zip") &&
                    (best_zip == nullptr || e.depth < best_zip->depth ||
                     (e.depth == best_zip->depth &&
                      core::LowerAscii(e.name) < core::LowerAscii(best_zip->name))))
                {
                    best_zip = &e;
                }
            }
            if (best_zip != nullptr)
            {
                ok = ImportZipFd(root, best_zip->fd, callbacks, err);
            }
        }
        if (!ok)
        {
            CopyCStr(err_buf, err_buf_len, err);
            return -EIO;
        }
        return out_status != nullptr ? bof3_android_disc_inspect(files_dir, out_status) : 0;
    }

    int bof3_android_disc_clear(const char* files_dir, char* err_buf, size_t err_buf_len)
    {
        if (files_dir == nullptr)
        {
            CopyCStr(err_buf, err_buf_len, "Invalid files directory.");
            return -EINVAL;
        }
        const fs::path root(files_dir);
        for (const std::string_view sub : {kDiscDir, kStagingDir, kBackupDir})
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
