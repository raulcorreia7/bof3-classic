#include "base/endian.h"
#include "base/fs.h"
#include "base/strings.h"
#include "console/cdrom/disc.h"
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
#include <expected>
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
  #include <stdio.h> // NOLINT(modernize-deprecated-headers)
  #include <unistd.h>
#endif

namespace
{
namespace fs = std::filesystem;

#if defined(_WIN32)
using OsOff = std::int64_t;
inline const auto os_close = _close;
inline const auto os_seek = _lseeki64;

int OsSync(std::FILE* f) noexcept
{
    return _commit(_fileno(f));
}

int OsOpenRead(const fs::path& p) noexcept
{
    return _wopen(p.c_str(), _O_RDONLY | _O_BINARY);
}

std::int64_t OsRead(int fd, void* dst, std::size_t n) noexcept
{
    const auto chunk =
        static_cast<unsigned>(std::min<std::size_t>(n, std::numeric_limits<int>::max()));
    return _read(fd, dst, chunk);
}
#else
using OsOff = off_t;
inline constexpr auto os_close = ::close;
inline constexpr auto os_seek = ::lseek;

int OsSync(std::FILE* f) noexcept
{
    return ::fsync(::fileno(f));
}

int OsOpenRead(const fs::path& p) noexcept
{
    return ::open(p.c_str(), O_RDONLY);
}

std::int64_t OsRead(int fd, void* dst, std::size_t n) noexcept
{
    return static_cast<std::int64_t>(::read(fd, dst, n));
}
#endif

constexpr std::string_view disc_dir = "disc";
constexpr std::string_view staging_dir = "disc-import";
constexpr std::string_view backup_dir = "disc-backup";
constexpr std::size_t max_zip_entries = 256U;
constexpr std::uint64_t max_zip_bytes = 2ULL * 1024ULL * 1024ULL * 1024ULL;
constexpr std::size_t max_cue_bytes = 1024U * 1024U;
constexpr int max_scan_depth = 3;
constexpr std::uint64_t progress_step = 512ULL * 1024ULL;
constexpr std::size_t io_buf_bytes = 128U * 1024U;
constexpr std::size_t zip_buf_bytes = 64U * 1024U;
constexpr std::uint32_t sig_lfh = 0x04034B50U;
constexpr std::uint32_t sig_cd = 0x02014B50U;
constexpr std::uint32_t sig_eocd = 0x06054B50U;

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
constexpr std::array<RedumpTrack, 3> redump_tracks = {{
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
constexpr std::uint64_t redump_total_bytes =
    redump_tracks[0].size + redump_tracks[1].size + redump_tracks[2].size;

constexpr std::array<std::pair<std::string_view, std::string_view>, 4> single_exts = {{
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
    constexpr std::uint64_t mb = 1024ULL * 1024ULL;
    return bytes < mb ? std::format("{} B", bytes)
                      : std::format("{} MB", (bytes + (mb / 2ULL)) / mb);
}

bool EndsWithCi(std::string_view text, std::string_view suffix) noexcept
{
    return text.size() >= suffix.size() &&
           core::EqualsIgnoreCaseAscii(text.substr(text.size() - suffix.size()), suffix);
}

int ImageRank(std::string_view name) noexcept
{
    for (std::size_t i = 0; i < single_exts.size(); ++i)
    {
        if (EndsWithCi(name, single_exts[i].first))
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

bool ExceedsLimit(std::uint64_t cur, std::uint64_t add, std::uint64_t limit) noexcept
{
    return add > limit || cur > limit - add;
}

void CloseFd(int fd) noexcept
{
    if (fd >= 0)
    {
        (void)os_close(fd);
    }
}

std::int64_t SeekFd(int fd, std::uint64_t off) noexcept
{
    if (off > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
    {
        return -1;
    }
    return static_cast<std::int64_t>(os_seek(fd, static_cast<OsOff>(off), SEEK_SET));
}

std::optional<std::uint64_t> FileSizeFd(int fd) noexcept
{
    const auto end = static_cast<std::int64_t>(os_seek(fd, 0, SEEK_END));
    return end < 0 ? std::nullopt : std::optional<std::uint64_t>(static_cast<std::uint64_t>(end));
}

std::int64_t ReadFd(int fd, std::uint8_t* dst, std::size_t count) noexcept
{
    while (true)
    {
        const std::int64_t n = OsRead(fd, dst, count);
        if (n < 0 && errno == EINTR)
        {
            continue;
        }
        return n;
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
    const bool ok_sync = OsSync(f.get()) == 0;
    f.reset();
    return ok_flush && ok_sync;
}

using Status = std::expected<void, std::string>;

Status WriteSync(const fs::path& dest, std::span<const std::uint8_t> data, std::string_view label)
{
    core::UniqueFile out = core::OpenFile(dest, "wb");
    if (!out ||
        (!data.empty() && std::fwrite(data.data(), 1U, data.size(), out.get()) != data.size()) ||
        !SyncClose(out))
    {
        return std::unexpected(std::format("Cannot write {}", label));
    }
    return {};
}

std::expected<std::string, std::string> SafeRelPath(std::string_view raw, bool reject_abs)
{
    std::string norm(core::TrimAscii(raw));
    const auto fail = [&]() -> std::unexpected<std::string>
    {
        return std::unexpected(raw.empty()
                                   ? std::string("Unsafe archive entry name.")
                                   : std::format("Rejected unsafe path in zip archive: {}", raw));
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
    const auto rel = SafeRelPath(raw, false);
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
    std::vector<std::string> out;
    std::unordered_set<std::string> seen;
    for (const std::string_view ref : psx::ParseCueFileRefs(text))
    {
        if (const auto leaf = SafeLeaf(ref); leaf && seen.insert(core::LowerAscii(*leaf)).second)
        {
            out.push_back(*leaf);
        }
    }
    return out;
}

Status InsideRoot(const fs::path& root_canon, const fs::path& candidate, std::string_view raw_name)
{
    std::error_code ec;
    const fs::path canon = fs::weakly_canonical(candidate, ec);
    const std::string root = root_canon.generic_string();
    const std::string prefix = root.ends_with('/') ? root : root + '/';
    if (ec || !canon.generic_string().starts_with(prefix))
    {
        return std::unexpected(std::format("Rejected unsafe path in zip archive: {}", raw_name));
    }
    return {};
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

    Status Write(std::span<const std::uint8_t> data)
    {
        if (budget_used != nullptr)
        {
            if (ExceedsLimit(*budget_used, data.size(), max_zip_bytes))
            {
                return std::unexpected("Archive exceeds maximum supported size.");
            }
            *budget_used += data.size();
        }
        if (max_bytes > 0ULL && ExceedsLimit(written, data.size(), max_bytes))
        {
            return std::unexpected(is_zip ? std::string("Archive exceeds maximum supported size.")
                                          : std::format("File is too large: {}", label));
        }
        if (redump != nullptr)
        {
            if (ExceedsLimit(written, data.size(), redump->size))
            {
                return std::unexpected(
                    std::format("Wrong size for {} (file is larger than expected {} bytes).",
                                redump->name, redump->size));
            }
            sha1.Update(data);
        }
        if (file != nullptr && std::fwrite(data.data(), 1U, data.size(), file) != data.size())
        {
            return std::unexpected(std::format("Write failed for {}", label));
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
            next_report = written + progress_step;
        }
        return {};
    }

    Status Finish()
    {
        if (redump != nullptr)
        {
            if (written != redump->size)
            {
                return std::unexpected(
                    std::format("Wrong size for {} (expected {} bytes, got {} bytes).",
                                redump->name, redump->size, written));
            }
            if (sha1.Finalize() != redump->sha1)
            {
                return std::unexpected(
                    std::format("Checksum mismatch for {}. Please select the Redump US disc image.",
                                redump->name));
            }
            return {};
        }
        if (require_non_empty && written == 0ULL)
        {
            return std::unexpected(std::format("File is empty: {}", label));
        }
        if (file != nullptr && total_bytes == 0ULL && !is_zip)
        {
            Progress(cb, idx, count, label, written, written);
        }
        return {};
    }
};

Status StreamFromFd(int fd, bool seek_start, StreamSink& sink, std::string_view cancel_msg)
{
    if (seek_start)
    {
        (void)SeekFd(fd, 0ULL);
    }
    std::vector<std::uint8_t> buf(io_buf_bytes);
    Progress(sink.cb, sink.idx, sink.count, sink.label, sink.base_done, sink.total_bytes);
    while (true)
    {
        if (Cancelled(sink.cb))
        {
            return std::unexpected(std::string(cancel_msg));
        }
        const std::int64_t n = ReadFd(fd, buf.data(), buf.size());
        if (n < 0)
        {
            return std::unexpected(std::format("Read failed for {}", sink.label));
        }
        if (n == 0)
        {
            break;
        }
        if (auto st = sink.Write({buf.data(), static_cast<std::size_t>(n)}); !st)
        {
            return st;
        }
    }
    return sink.Finish();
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

Status SeekZipEntryData(int zip_fd, const ZipMeta& m)
{
    std::array<std::uint8_t, 30> lfh{};
    if (SeekFd(zip_fd, m.lfh_offset) < 0 || !ReadExactFd(zip_fd, lfh.data(), lfh.size()) ||
        core::ReadLe32(lfh.data()) != sig_lfh)
    {
        return std::unexpected("Invalid local header in zip archive.");
    }
    const std::uint64_t data_off =
        m.lfh_offset + 30ULL + core::ReadLe16(lfh.data() + 26U) + core::ReadLe16(lfh.data() + 28U);
    if (SeekFd(zip_fd, data_off) < 0)
    {
        return std::unexpected("Failed to seek to zip entry data.");
    }
    return {};
}

std::expected<std::size_t, std::string>
ReadZipChunk(int zip_fd, std::uint64_t& rem, std::span<std::uint8_t> buf, const char* eof_error)
{
    const auto want = static_cast<std::size_t>(std::min<std::uint64_t>(rem, buf.size()));
    const std::int64_t n = ReadFd(zip_fd, buf.data(), want);
    if (n <= 0)
    {
        return std::unexpected(eof_error);
    }
    rem -= static_cast<std::uint64_t>(n);
    return static_cast<std::size_t>(n);
}

Status CopyStoredZipEntry(int zip_fd, std::uint64_t rem, StreamSink& sink)
{
    std::vector<std::uint8_t> in_buf(zip_buf_bytes);
    while (rem > 0ULL)
    {
        if (Cancelled(sink.cb))
        {
            return std::unexpected("Import cancelled.");
        }
        const auto got = ReadZipChunk(zip_fd, rem, in_buf, "Unexpected end of zip archive.");
        if (!got)
        {
            return std::unexpected(got.error());
        }
        if (auto st = sink.Write({in_buf.data(), *got}); !st)
        {
            return st;
        }
    }
    return sink.Finish();
}

struct InflateBuffers
{
    int zip_fd = -1;
    std::uint64_t rem = 0ULL;
    z_stream zs{};
    std::vector<std::uint8_t> in_buf;
    std::vector<std::uint8_t> out_buf;
};

Status InflateStep(InflateBuffers& buf, StreamSink& sink, int& rc)
{
    if (buf.zs.avail_in == 0U && buf.rem > 0ULL)
    {
        const auto got = ReadZipChunk(buf.zip_fd, buf.rem, buf.in_buf,
                                      "Unexpected end of compressed zip entry.");
        if (!got)
        {
            return std::unexpected(got.error());
        }
        buf.zs.next_in = buf.in_buf.data();
        buf.zs.avail_in = static_cast<uInt>(*got);
    }
    buf.zs.next_out = buf.out_buf.data();
    buf.zs.avail_out = static_cast<uInt>(buf.out_buf.size());
    rc = inflate(&buf.zs, Z_NO_FLUSH);
    if (rc != Z_OK && rc != Z_STREAM_END)
    {
        return std::unexpected("Corrupt deflate stream in zip archive.");
    }
    const std::size_t out_n = buf.out_buf.size() - buf.zs.avail_out;
    if (out_n > 0U)
    {
        return sink.Write({buf.out_buf.data(), out_n});
    }
    if (rc != Z_STREAM_END && buf.zs.avail_in == 0U && buf.rem == 0ULL)
    {
        return std::unexpected("Truncated deflate stream in zip archive.");
    }
    return {};
}

Status InflateDeflatedZipEntry(int zip_fd, std::uint64_t rem, StreamSink& sink)
{
    InflateBuffers buf{
        .zip_fd = zip_fd,
        .rem = rem,
        .zs = {},
        .in_buf = std::vector<std::uint8_t>(zip_buf_bytes),
        .out_buf = std::vector<std::uint8_t>(zip_buf_bytes),
    };
    if (inflateInit2(&buf.zs, -MAX_WBITS) != Z_OK)
    {
        return std::unexpected("Failed to initialize zlib inflate.");
    }
    const ScopeExit end_z([&buf]() noexcept { (void)inflateEnd(&buf.zs); });
    int rc = Z_OK;
    while (rc != Z_STREAM_END)
    {
        if (Cancelled(sink.cb))
        {
            return std::unexpected("Import cancelled.");
        }
        if (auto st = InflateStep(buf, sink, rc); !st)
        {
            return st;
        }
    }
    return sink.Finish();
}

Status InflateZip(int zip_fd, const ZipMeta& m, StreamSink& sink)
{
    if (auto seek = SeekZipEntryData(zip_fd, m); !seek)
    {
        return seek;
    }
    Progress(sink.cb, sink.idx, sink.count, sink.label, sink.base_done, sink.total_bytes);
    return m.method == 8U ? InflateDeflatedZipEntry(zip_fd, m.comp_size, sink)
                          : CopyStoredZipEntry(zip_fd, m.comp_size, sink);
}

struct Entry
{
    std::string name;
    std::string parent;
    int depth = 0;
    int fd = -1;
    std::optional<std::size_t> zip_idx;
};

bool EntryPrecedes(const Entry& a, int a_rank, const Entry& b, int b_rank)
{
    if (a.depth != b.depth)
    {
        return a.depth < b.depth;
    }
    if (a_rank != b_rank)
    {
        return a_rank < b_rank;
    }
    return core::LowerAscii(a.name) < core::LowerAscii(b.name);
}

Status ReadEntry(const Entry& e, int zip_fd, std::span<const ZipMeta> metas, StreamSink& sink)
{
    return e.zip_idx ? InflateZip(zip_fd, metas[*e.zip_idx], sink)
                     : StreamFromFd(e.fd, true, sink, "Import cancelled.");
}

template <typename Fn> Status ForEachRedumpTrack(Fn&& fn)
{
    std::uint64_t done = 0ULL;
    constexpr int count = static_cast<int>(redump_tracks.size());
    for (std::size_t i = 0U; i < redump_tracks.size(); ++i)
    {
        if (auto st = fn(i, redump_tracks[i], static_cast<int>(i + 1U), count, done); !st)
        {
            return st;
        }
        done += redump_tracks[i].size;
    }
    return {};
}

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

void CountRedumpTracks(const fs::path& dir, DiscView& out)
{
    for (const RedumpTrack& t : redump_tracks)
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
}

fs::path SelectPrimaryCue(std::vector<fs::path>& cues)
{
    std::ranges::sort(cues,
                      [](const fs::path& a, const fs::path& b)
                      {
                          return core::LowerAscii(a.filename().string()) <
                                 core::LowerAscii(b.filename().string());
                      });
    for (const fs::path& c : cues)
    {
        if (core::EqualsIgnoreCaseAscii(c.filename().string(), redump_tracks[0].name))
        {
            return c;
        }
    }
    return cues.front();
}

fs::path SelectPrimaryImage(std::vector<fs::path>& images)
{
    std::ranges::sort(images,
                      [](const fs::path& a, const fs::path& b)
                      {
                          const std::string an = a.filename().string();
                          const std::string bn = b.filename().string();
                          const int ar = ImageRank(an);
                          const int br = ImageRank(bn);
                          return ar != br ? ar < br : core::LowerAscii(an) < core::LowerAscii(bn);
                      });
    return images.front();
}

// Single directory scan for inspect, verify, and primary_path.
DiscView InspectInstalled(const fs::path& dir)
{
    DiscView out;
    std::error_code ec;
    if (!fs::is_directory(dir, ec))
    {
        return out;
    }
    std::vector<fs::path> cues;
    std::vector<fs::path> images;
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
    CountRedumpTracks(dir, out);
    constexpr int total = static_cast<int>(redump_tracks.size());
    if (out.redump_exact == total || out.redump_present == total)
    {
        out.kind = out.redump_exact == total ? DiscView::Kind::RedumpComplete
                                             : DiscView::Kind::RedumpDamaged;
        out.primary = dir / redump_tracks[0].name;
        return out;
    }
    if (!cues.empty())
    {
        out.primary = SelectPrimaryCue(cues);
        out.kind = DiscView::Kind::CustomCue;
        return out;
    }
    if (!images.empty())
    {
        out.primary = SelectPrimaryImage(images);
        out.kind = DiscView::Kind::SingleImage;
        return out;
    }
    if (out.redump_present > 0)
    {
        out.kind = DiscView::Kind::RedumpDamaged;
        out.primary = dir / redump_tracks[0].name;
    }
    return out;
}

struct CueScan
{
    bool readable = false;
    std::vector<std::string> refs;
    std::vector<std::pair<fs::path, std::uint64_t>> found;
    std::uint64_t total_bytes = 0ULL;
};

Status CollectCueTracks(const DiscView& disc, bool require_all, CueScan& scan)
{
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
                scan.found.clear();
                return std::unexpected(
                    (it == disc.files.end())
                        ? std::format("Missing track referenced by CUE: {}", ref)
                        : std::format("Track file is empty: {}", it->second.filename().string()));
            }
            continue;
        }
        scan.found.emplace_back(it->second, len);
        scan.total_bytes += len;
    }
    return {};
}

std::expected<CueScan, std::string> ScanCue(const DiscView& disc, bool require_all)
{
    CueScan scan;
    std::error_code ec;
    const std::string cue_name = disc.primary.filename().string();
    const std::uint64_t sz =
        fs::is_regular_file(disc.primary, ec) ? fs::file_size(disc.primary, ec) : 0ULL;
    if (ec || (require_all && sz == 0ULL) || sz > max_cue_bytes)
    {
        const std::string msg = ec ? std::format("Cannot open {}", cue_name)
                                   : (sz == 0ULL ? std::format("CUE sheet is empty: {}", cue_name)
                                                 : std::format("File is too large: {}", cue_name));
        return std::unexpected(msg);
    }
    const auto bytes = core::ReadFileBytes(disc.primary);
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }
    scan.readable = true;
    scan.refs = ParseCueFiles({reinterpret_cast<const char*>(bytes->data()), bytes->size()});
    if (scan.refs.empty() || bytes->empty())
    {
        if (require_all)
        {
            return std::unexpected(std::format("CUE sheet lists no FILE tracks: {}", cue_name));
        }
        return scan;
    }
    scan.total_bytes = bytes->size();
    if (require_all)
    {
        scan.found.emplace_back(disc.primary, bytes->size());
    }
    if (auto tracks = CollectCueTracks(disc, require_all, scan); !tracks)
    {
        return std::unexpected(std::move(tracks.error()));
    }
    return scan;
}

template <typename BodyFn>
Status RunStaging(const fs::path& files_dir, const bof3_android_disc_callbacks* cb, BodyFn&& body)
{
    const fs::path staging = files_dir / staging_dir;
    RemoveTree(staging);
    std::error_code ec;
    fs::create_directories(staging, ec);
    const fs::path staging_canon = ec ? fs::path{} : fs::weakly_canonical(staging, ec);
    if (ec || !fs::is_directory(staging_canon, ec))
    {
        return std::unexpected("Cannot create the import folder.");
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
    if (Status body_st = body(staging_canon); !body_st)
    {
        return body_st;
    }
    if (Cancelled(cb))
    {
        return std::unexpected("Import cancelled.");
    }
    const fs::path target = files_dir / disc_dir;
    const fs::path backup = files_dir / backup_dir;
    RemoveTree(backup);
    const bool had_target = fs::exists(target, ec);
    if (had_target)
    {
        fs::rename(target, backup, ec);
        if (ec)
        {
            return std::unexpected("Cannot replace the existing disc folder.");
        }
    }
    fs::rename(staging, target, ec);
    if (ec)
    {
        if (had_target)
        {
            std::error_code rec;
            fs::rename(backup, target, rec);
            return std::unexpected(rec ? "Cannot finish the import or restore the previous disc."
                                       : "Cannot finish the import.");
        }
        return std::unexpected("Cannot finish the import.");
    }
    RemoveTree(backup);
    swapped = true;
    return {};
}

struct ImportContext
{
    const fs::path& files_dir;
    const fs::path* active_staging = nullptr;
    int zip_fd = -1;
    std::span<const ZipMeta> metas{};
    std::uint64_t* zip_used = nullptr;
    const bof3_android_disc_callbacks* cb = nullptr;
};

struct TransferRequest
{
    const Entry& entry;
    fs::path dest;
    const fs::path& root_canon;
    const RedumpTrack* redump = nullptr;
    int idx = 1;
    int count = 1;
    std::string label;
    std::uint64_t base_done = 0ULL;
    std::uint64_t total_bytes = 0ULL;
};

Status TransferEntry(const ImportContext& ctx, const TransferRequest& req)
{
    if (auto safe = InsideRoot(req.root_canon, req.dest, req.entry.name); !safe)
    {
        return safe;
    }
    core::UniqueFile out = core::OpenFile(req.dest, "wb");
    if (!out)
    {
        return std::unexpected(std::format("Cannot write {}", req.label));
    }
    StreamSink sink{.file = out.get(),
                    .redump = req.redump,
                    .budget_used = req.entry.zip_idx ? ctx.zip_used : nullptr,
                    .require_non_empty = req.redump == nullptr,
                    .idx = req.idx,
                    .count = req.count,
                    .label = req.label,
                    .base_done = req.base_done,
                    .total_bytes = req.total_bytes,
                    .cb = ctx.cb};
    if (auto read = ReadEntry(req.entry, ctx.zip_fd, ctx.metas, sink); !read)
    {
        return read;
    }
    if (!SyncClose(out))
    {
        return std::unexpected(std::format("Failed to finalize {}", req.label));
    }
    return {};
}

using RedumpMatch = std::array<const Entry*, redump_tracks.size()>;

std::optional<RedumpMatch> MatchRedump(const std::vector<Entry>& entries)
{
    auto scan = [](std::span<const Entry* const> group) -> std::optional<RedumpMatch>
    {
        RedumpMatch found{};
        std::uint8_t exact_mask = 0U;
        for (const Entry* e : group)
        {
            for (std::size_t i = 0U; i < redump_tracks.size(); ++i)
            {
                const auto bit = static_cast<std::uint8_t>(1U << i);
                if ((exact_mask & bit) == 0U && e->name == redump_tracks[i].name)
                {
                    found[i] = e;
                    exact_mask |= bit;
                }
                else if (found[i] == nullptr &&
                         core::EqualsIgnoreCaseAscii(e->name, redump_tracks[i].name))
                {
                    found[i] = e;
                }
            }
        }
        return std::ranges::all_of(found, [](const Entry* p) { return p != nullptr; })
                   ? std::optional<RedumpMatch>(found)
                   : std::nullopt;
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
        if (auto m = scan(g))
        {
            return m;
        }
    }
    return scan(all);
}

struct EntryLookup
{
    std::vector<const Entry*> cues;
    std::unordered_map<std::string, const Entry*> any_by_name;
    std::unordered_map<std::string, std::unordered_map<std::string, const Entry*>> by_parent;

    [[nodiscard]] const Entry* Find(const std::string& parent, const std::string& lower_name) const
    {
        if (const auto pit = by_parent.find(parent); pit != by_parent.end())
        {
            if (const auto sit = pit->second.find(lower_name); sit != pit->second.end())
            {
                return sit->second;
            }
        }
        const auto ait = any_by_name.find(lower_name);
        return ait != any_by_name.end() ? ait->second : nullptr;
    }
};

EntryLookup BuildEntryLookup(const std::vector<Entry>& entries)
{
    EntryLookup lookup;
    for (const Entry& e : entries)
    {
        if (EndsWithCi(e.name, ".cue"))
        {
            lookup.cues.push_back(&e);
        }
        std::string lc = core::LowerAscii(e.name);
        lookup.any_by_name.emplace(lc, &e);
        lookup.by_parent[e.parent].emplace(std::move(lc), &e);
    }
    std::ranges::sort(lookup.cues,
                      [](const Entry* a, const Entry* b) { return EntryPrecedes(*a, 0, *b, 0); });
    return lookup;
}

template <typename Fn> Status RunIntoStaging(const ImportContext& ctx, Fn&& fn)
{
    return ctx.active_staging != nullptr ? fn(*ctx.active_staging)
                                         : RunStaging(ctx.files_dir, ctx.cb, fn);
}

struct CuePlan
{
    std::string cue_leaf;
    std::string cue_raw_name;
    std::vector<std::uint8_t> cue_bytes;
    std::vector<std::pair<const Entry*, std::string>> tracks;
};

std::expected<CuePlan, std::string> ResolveCuePlan(const ImportContext& ctx,
                                                   const EntryLookup& lookup, const Entry& cue)
{
    std::vector<std::uint8_t> cue_bytes;
    StreamSink sink{.mem = &cue_bytes,
                    .max_bytes = max_cue_bytes,
                    .budget_used = cue.zip_idx ? ctx.zip_used : nullptr,
                    .label = cue.name,
                    .cb = ctx.cb};
    if (auto read = ReadEntry(cue, ctx.zip_fd, ctx.metas, sink); !read)
    {
        return std::unexpected(std::move(read.error()));
    }
    if (cue_bytes.empty())
    {
        return std::unexpected(std::format("CUE sheet is empty: {}", cue.name));
    }
    const auto refs =
        ParseCueFiles({reinterpret_cast<const char*>(cue_bytes.data()), cue_bytes.size()});
    if (refs.empty())
    {
        return std::unexpected(std::format("CUE sheet lists no FILE tracks: {}", cue.name));
    }
    std::vector<std::pair<const Entry*, std::string>> tracks;
    for (const std::string& ref : refs)
    {
        const Entry* m = lookup.Find(cue.parent, core::LowerAscii(ref));
        if (m == nullptr)
        {
            return std::unexpected(std::format("Missing track file(s) referenced by {}", cue.name));
        }
        tracks.emplace_back(m, ref);
    }
    const auto cue_leaf = SafeLeaf(cue.name);
    if (!cue_leaf)
    {
        return std::unexpected(std::format("Invalid filename: {}", cue.name));
    }
    return CuePlan{.cue_leaf = *cue_leaf,
                   .cue_raw_name = cue.name,
                   .cue_bytes = std::move(cue_bytes),
                   .tracks = std::move(tracks)};
}

Status WriteCuePlan(const ImportContext& ctx, const CuePlan& plan)
{
    return RunIntoStaging(
        ctx,
        [&](const fs::path& st) -> Status
        {
            if (auto safe = InsideRoot(st, st / plan.cue_leaf, plan.cue_raw_name); !safe)
            {
                return safe;
            }
            if (auto synced = WriteSync(st / plan.cue_leaf, plan.cue_bytes, plan.cue_leaf); !synced)
            {
                return synced;
            }
            const int total = static_cast<int>(plan.tracks.size() + 1U);
            Progress(ctx.cb, 1, total, plan.cue_leaf, plan.cue_bytes.size(), plan.cue_bytes.size());
            for (std::size_t i = 0U; i < plan.tracks.size(); ++i)
            {
                const TransferRequest req{.entry = *plan.tracks[i].first,
                                          .dest = st / plan.tracks[i].second,
                                          .root_canon = st,
                                          .idx = static_cast<int>(i + 2U),
                                          .count = total,
                                          .label = plan.tracks[i].second};
                if (auto xfer = TransferEntry(ctx, req); !xfer)
                {
                    return xfer;
                }
            }
            return {};
        });
}

const Entry* FindBestSingleImage(const std::vector<Entry>& entries)
{
    const Entry* best = nullptr;
    int best_rank = std::numeric_limits<int>::max();
    for (const Entry& e : entries)
    {
        const int r = ImageRank(e.name);
        if (r >= 0 && (best == nullptr || EntryPrecedes(e, r, *best, best_rank)))
        {
            best = &e;
            best_rank = r;
        }
    }
    return best;
}

Status ImportEntries(const ImportContext& ctx, const std::vector<Entry>& entries,
                     std::string_view not_found)
{
    if (Cancelled(ctx.cb))
    {
        return std::unexpected("Import cancelled.");
    }
    if (entries.empty())
    {
        return std::unexpected(std::string(not_found));
    }
    if (const auto redump = MatchRedump(entries))
    {
        return RunIntoStaging(
            ctx,
            [&](const fs::path& st)
            {
                return ForEachRedumpTrack(
                    [&](std::size_t i, const RedumpTrack& t, int idx, int count, std::uint64_t done)
                    {
                        return TransferEntry(ctx, {.entry = *(*redump)[i],
                                                   .dest = st / t.name,
                                                   .root_canon = st,
                                                   .redump = &t,
                                                   .idx = idx,
                                                   .count = count,
                                                   .label = std::string(t.name),
                                                   .base_done = done,
                                                   .total_bytes = redump_total_bytes});
                    });
            });
    }

    const EntryLookup lookup = BuildEntryLookup(entries);
    std::string first_cue_err;
    for (const Entry* cue : lookup.cues)
    {
        if (Cancelled(ctx.cb))
        {
            return std::unexpected("Import cancelled.");
        }
        auto plan = ResolveCuePlan(ctx, lookup, *cue);
        if (plan)
        {
            return WriteCuePlan(ctx, *plan);
        }
        if (plan.error().starts_with("Invalid filename:"))
        {
            return std::unexpected(std::move(plan.error()));
        }
        if (first_cue_err.empty())
        {
            first_cue_err = std::move(plan.error());
        }
    }

    if (const Entry* best = FindBestSingleImage(entries); best != nullptr)
    {
        const auto leaf = SafeLeaf(best->name);
        if (!leaf)
        {
            return std::unexpected(std::format("Invalid filename: {}", best->name));
        }
        return RunIntoStaging(
            ctx,
            [&](const fs::path& st)
            {
                return TransferEntry(
                    ctx, {.entry = *best, .dest = st / *leaf, .root_canon = st, .label = *leaf});
            });
    }

    return std::unexpected(!first_cue_err.empty() ? std::move(first_cue_err)
                                                  : std::string(not_found));
}

struct ZipDirectory
{
    std::uint16_t count = 0U;
    std::vector<std::uint8_t> bytes;
};

struct SeekableZip
{
    int fd = -1;
    std::uint64_t size = 0ULL;
};

std::expected<SeekableZip, std::string> EnsureSeekableZip(int raw_fd, const fs::path& st,
                                                          const bof3_android_disc_callbacks* cb,
                                                          int& spill_fd, fs::path& spill_path)
{
    if (const auto file_sz = FileSizeFd(raw_fd))
    {
        return SeekableZip{.fd = raw_fd, .size = *file_sz};
    }
    spill_path = st / ".archive.zip";
    core::UniqueFile spill = core::OpenFile(spill_path, "wb");
    if (!spill)
    {
        return std::unexpected("Cannot buffer non-seekable zip stream.");
    }
    StreamSink sink{.file = spill.get(),
                    .max_bytes = max_zip_bytes,
                    .is_zip = true,
                    .label = ".archive.zip",
                    .cb = cb};
    if (auto streamed = StreamFromFd(raw_fd, false, sink, "Import cancelled."); !streamed)
    {
        return std::unexpected(std::move(streamed.error()));
    }
    if (!SyncClose(spill))
    {
        return std::unexpected("Cannot buffer non-seekable zip stream.");
    }
    spill_fd = OsOpenRead(spill_path);
    if (spill_fd < 0)
    {
        return std::unexpected("Cannot reopen buffered zip stream.");
    }
    const auto file_sz = FileSizeFd(spill_fd);
    if (!file_sz)
    {
        return std::unexpected("Invalid or truncated zip archive.");
    }
    return SeekableZip{.fd = spill_fd, .size = *file_sz};
}

std::expected<ZipDirectory, std::string> ReadZipCentralDirectory(int zip_fd, std::uint64_t file_sz)
{
    if (file_sz < 22ULL)
    {
        return std::unexpected("Invalid or truncated zip archive.");
    }
    const std::uint64_t tail_len = std::min<std::uint64_t>(file_sz, 65535ULL + 22ULL);
    std::vector<std::uint8_t> tail(static_cast<std::size_t>(tail_len));
    if (SeekFd(zip_fd, file_sz - tail_len) < 0 || !ReadExactFd(zip_fd, tail.data(), tail.size()))
    {
        return std::unexpected("Failed reading zip trailer.");
    }
    std::optional<std::size_t> eocd_pos;
    for (std::size_t i = tail.size() - 21U; i-- > 0U;)
    {
        if (core::ReadLe32(tail.data() + i) == sig_eocd &&
            i + 22U + core::ReadLe16(tail.data() + i + 20U) == tail.size())
        {
            eocd_pos = i;
            break;
        }
    }
    if (!eocd_pos)
    {
        return std::unexpected("ZIP end-of-central-directory record not found.");
    }
    const std::uint8_t* eocd = tail.data() + *eocd_pos;
    const std::uint16_t cd_count = core::ReadLe16(eocd + 10U);
    const std::uint32_t cd_size = core::ReadLe32(eocd + 12U);
    const std::uint32_t cd_off = core::ReadLe32(eocd + 16U);
    if (cd_count == 0U)
    {
        return std::unexpected("ZIP archive is empty.");
    }
    if (cd_count > max_zip_entries)
    {
        return std::unexpected("Archive contains too many entries.");
    }
    if (static_cast<std::uint64_t>(cd_off) + cd_size > file_sz)
    {
        return std::unexpected("ZIP central directory is out of bounds.");
    }
    std::vector<std::uint8_t> cd(cd_size);
    if (SeekFd(zip_fd, cd_off) < 0 || !ReadExactFd(zip_fd, cd.data(), cd.size()))
    {
        return std::unexpected("Failed reading zip central directory.");
    }
    return ZipDirectory{.count = cd_count, .bytes = std::move(cd)};
}

Status AppendZipEntry(ZipMeta m, std::uint64_t& planned, std::vector<ZipMeta>& metas,
                      std::vector<Entry>& candidates)
{
    if ((m.flags & 1U) != 0U)
    {
        return std::unexpected("Encrypted zip archives are not supported.");
    }
    if (((m.ext_attr >> 16U) & 0xF000U) == 0xA000U)
    {
        return std::unexpected(std::format("Rejected symlink in zip archive: {}", m.name));
    }
    const auto rel = SafeRelPath(m.name, true);
    if (!rel)
    {
        return std::unexpected(rel.error());
    }
    if (rel->empty() || m.name.ends_with('/') || m.name.ends_with('\\') ||
        std::string_view(*rel).substr(0U, rel->find('/')) == "__MACOSX")
    {
        return {};
    }
    if (m.method != 0U && m.method != 8U)
    {
        return std::unexpected("Unsupported compression method in zip archive.");
    }
    if (ExceedsLimit(planned, m.uncomp_size, max_zip_bytes))
    {
        return std::unexpected("Archive exceeds maximum supported size.");
    }
    planned += m.uncomp_size;
    const std::size_t sl = rel->rfind('/');
    std::string parent = sl == std::string::npos ? std::string{} : rel->substr(0U, sl);
    std::string leaf = sl == std::string::npos ? *rel : rel->substr(sl + 1U);
    const int depth = parent.empty() ? 0 : 1 + static_cast<int>(std::ranges::count(parent, '/'));
    if (depth <= max_scan_depth && !EndsWithCi(leaf, ".zip"))
    {
        const std::size_t idx = metas.size();
        metas.push_back(std::move(m));
        candidates.push_back({std::move(leaf), std::move(parent), depth, -1, idx});
    }
    return {};
}

Status ParseZipDirectoryEntries(const ZipDirectory& dir, const bof3_android_disc_callbacks* cb,
                                std::vector<ZipMeta>& metas, std::vector<Entry>& candidates)
{
    std::uint64_t planned = 0ULL;
    std::size_t off = 0U;
    for (std::uint16_t i = 0U; i < dir.count; ++i)
    {
        if (Cancelled(cb))
        {
            return std::unexpected("Import cancelled.");
        }
        if (off + 46U > dir.bytes.size() || core::ReadLe32(dir.bytes.data() + off) != sig_cd)
        {
            return std::unexpected("Corrupt zip central directory.");
        }
        const std::uint8_t* h = dir.bytes.data() + off;
        const std::uint16_t nlen = core::ReadLe16(h + 28U);
        const std::size_t next =
            off + 46U + nlen + core::ReadLe16(h + 30U) + core::ReadLe16(h + 32U);
        if (next > dir.bytes.size())
        {
            return std::unexpected("Truncated zip central directory entry.");
        }
        ZipMeta m{std::string(reinterpret_cast<const char*>(h + 46U), nlen),
                  core::ReadLe16(h + 8U),
                  core::ReadLe16(h + 10U),
                  core::ReadLe32(h + 20U),
                  core::ReadLe32(h + 24U),
                  core::ReadLe32(h + 42U),
                  core::ReadLe32(h + 38U)};
        off = next;
        if (auto st = AppendZipEntry(std::move(m), planned, metas, candidates); !st)
        {
            return st;
        }
    }
    return {};
}

Status ImportZipFd(const fs::path& files_dir, int raw_fd, const bof3_android_disc_callbacks* cb)
{
    return RunStaging(
        files_dir, cb,
        [&](const fs::path& st) -> Status
        {
            int spill_fd = -1;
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
            const auto zip = EnsureSeekableZip(raw_fd, st, cb, spill_fd, spill_path);
            if (!zip)
            {
                return std::unexpected(zip.error());
            }
            const auto dir = ReadZipCentralDirectory(zip->fd, zip->size);
            if (!dir)
            {
                return std::unexpected(dir.error());
            }
            std::vector<ZipMeta> metas;
            std::vector<Entry> candidates;
            if (auto parsed = ParseZipDirectoryEntries(*dir, cb, metas, candidates); !parsed)
            {
                return parsed;
            }
            std::uint64_t zip_used = 0ULL;
            const ImportContext ctx{.files_dir = files_dir,
                                    .active_staging = &st,
                                    .zip_fd = zip->fd,
                                    .metas = metas,
                                    .zip_used = &zip_used,
                                    .cb = cb};
            return ImportEntries(ctx, candidates, "ZIP archive contains no supported disc files.");
        });
}

Status VerifyFile(const fs::path& path, const RedumpTrack* redump, int idx, int count,
                  std::uint64_t base_done, std::uint64_t total_bytes,
                  const bof3_android_disc_callbacks* cb)
{
    const std::string label = path.filename().string();
    const int fd = OsOpenRead(path);
    if (fd < 0)
    {
        return std::unexpected(redump != nullptr ? std::format("Missing {}", redump->name)
                                                 : std::format("Cannot open {}", label));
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
    return StreamFromFd(fd, true, sink, "Verification cancelled.");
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

void FillRedumpDamaged(bof3_android_disc_status* out, const DiscView& disc)
{
    constexpr int tracks = static_cast<int>(redump_tracks.size());
    FillStatus(out, 0, 0, "Redump US", redump_tracks[0].name, disc.redump_present, tracks,
               disc.redump_bytes, redump_total_bytes,
               std::format("Incomplete or damaged disc ({}/{} tracks match size).",
                           disc.redump_exact, tracks));
}

bool FillCustomCueStatus(bof3_android_disc_status* out, const DiscView& disc)
{
    const std::string name = disc.primary.filename().string();
    const auto scan = ScanCue(disc, false);
    if (!scan || !scan->readable)
    {
        std::error_code ec;
        const std::uint64_t len = fs::file_size(disc.primary, ec);
        const std::uint64_t b = ec ? 0ULL : len;
        FillStatus(out, 0, 0, "CUE + BIN", name, 1, 1, b, b,
                   std::format("Could not read CUE sheet: {}", name));
        return true;
    }
    if (!scan->refs.empty() && scan->total_bytes > 0ULL)
    {
        const auto found = static_cast<int>(scan->found.size());
        const bool full = scan->found.size() == scan->refs.size();
        const std::string msg =
            full ? std::format("{} ({} {}, {})", name, scan->refs.size(),
                               scan->refs.size() == 1U ? "track" : "tracks",
                               FormatSize(scan->total_bytes))
                 : std::format("Incomplete CUE disc ({}/{} referenced tracks present).", found,
                               scan->refs.size());
        FillStatus(out, full ? 1 : 0, 0, "CUE + BIN", name, found + 1,
                   static_cast<int>(scan->refs.size() + 1U), scan->total_bytes, scan->total_bytes,
                   msg);
        return true;
    }
    if (disc.redump_present > 0)
    {
        FillRedumpDamaged(out, disc);
        return true;
    }
    return false;
}

void FillSingleImageStatus(bof3_android_disc_status* out, const DiscView& disc)
{
    std::error_code ec;
    const std::string name = disc.primary.filename().string();
    const std::uint64_t len = fs::file_size(disc.primary, ec);
    const bool ok = !ec && len > 0ULL;
    const int rank = ImageRank(name);
    const std::string_view fmt =
        rank >= 0 ? single_exts[static_cast<std::size_t>(rank)].second : "BIN";
    FillStatus(out, ok ? 1 : 0, 0, fmt, name, 1, 1, ok ? len : 0ULL, ok ? len : 0ULL,
               ok ? std::format("{} ({})", name, FormatSize(len))
                  : std::format("Installed image is empty: {}", name));
}

const Entry* FindBestZipEntry(const std::vector<Entry>& owned)
{
    const Entry* best_zip = nullptr;
    for (const Entry& e : owned)
    {
        if (EndsWithCi(e.name, ".zip") &&
            (best_zip == nullptr || EntryPrecedes(e, 0, *best_zip, 0)))
        {
            best_zip = &e;
        }
    }
    return best_zip;
}

Status VerifyInstalledDisc(const fs::path& dir, const DiscView& disc,
                           const bof3_android_disc_callbacks* callbacks)
{
    if (disc.kind == DiscView::Kind::RedumpComplete || disc.kind == DiscView::Kind::RedumpDamaged)
    {
        return ForEachRedumpTrack(
            [&](std::size_t, const RedumpTrack& t, int idx, int count, std::uint64_t done)
            {
                return VerifyFile(dir / t.name, &t, idx, count, done, redump_total_bytes,
                                  callbacks);
            });
    }
    if (disc.kind == DiscView::Kind::CustomCue)
    {
        const auto scan = ScanCue(disc, true);
        if (!scan)
        {
            return std::unexpected(scan.error());
        }
        std::uint64_t done = 0ULL;
        for (std::size_t i = 0U; i < scan->found.size(); ++i)
        {
            if (auto st = VerifyFile(scan->found[i].first, nullptr, static_cast<int>(i + 1U),
                                     static_cast<int>(scan->found.size()), done, scan->total_bytes,
                                     callbacks);
                !st)
            {
                return st;
            }
            done += scan->found[i].second;
        }
        return {};
    }
    if (disc.kind == DiscView::Kind::SingleImage)
    {
        std::error_code ec;
        const std::uint64_t len = fs::file_size(disc.primary, ec);
        if (ec || len == 0ULL)
        {
            return std::unexpected(
                std::format("Disc file is missing or empty: {}", disc.primary.filename().string()));
        }
        return VerifyFile(disc.primary, nullptr, 1, 1, 0ULL, len, callbacks);
    }
    return std::unexpected("No disc image is installed.");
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
        constexpr int tracks = static_cast<int>(redump_tracks.size());
        const DiscView disc = InspectInstalled(fs::path(files_dir) / disc_dir);
        switch (disc.kind)
        {
        case DiscView::Kind::RedumpComplete:
            FillStatus(out_status, 1, 1, "Redump US", redump_tracks[0].name, disc.redump_present,
                       tracks, disc.redump_bytes, redump_total_bytes,
                       std::format("{}/{} Redump US tracks ready ({})", disc.redump_present, tracks,
                                   FormatSize(disc.redump_bytes)));
            return 0;
        case DiscView::Kind::RedumpDamaged:
            FillRedumpDamaged(out_status, disc);
            return 0;
        case DiscView::Kind::CustomCue:
            if (FillCustomCueStatus(out_status, disc))
            {
                return 0;
            }
            break;
        case DiscView::Kind::SingleImage:
            FillSingleImageStatus(out_status, disc);
            return 0;
        case DiscView::Kind::None:
            break;
        }
        FillStatus(out_status, 0, 0, "None", "", 0, tracks, 0ULL, redump_total_bytes,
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
        const fs::path dir = fs::path(files_dir) / disc_dir;
        std::error_code ec;
        if (!fs::is_directory(dir, ec))
        {
            CopyCStr(err_buf, err_buf_len, "No disc image is installed.");
            return -ENOENT;
        }
        const DiscView disc = InspectInstalled(dir);
        if (const Status st = VerifyInstalledDisc(dir, disc, callbacks); !st)
        {
            CopyCStr(err_buf, err_buf_len, st.error());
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
        const DiscView disc = InspectInstalled(fs::path(files_dir) / disc_dir);
        const fs::path chosen = disc.primary.empty()
                                    ? (fs::path(files_dir) / disc_dir / redump_tracks[0].name)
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
        const ImportContext ctx{.files_dir = root, .cb = callbacks};
        Status st = ImportEntries(
            ctx, owned, "No supported disc image found (.cue+.bin, .iso, .img, .bin, .bfs, .zip).");
        if (!st && !Cancelled(callbacks))
        {
            if (const Entry* best_zip = FindBestZipEntry(owned); best_zip != nullptr)
            {
                st = ImportZipFd(root, best_zip->fd, callbacks);
            }
        }
        if (!st)
        {
            CopyCStr(err_buf, err_buf_len, st.error());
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
        for (const std::string_view sub : {disc_dir, staging_dir, backup_dir})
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
