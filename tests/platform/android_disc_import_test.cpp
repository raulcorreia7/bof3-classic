#include "platform/android/disc_import_abi.h"

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <system_error>
#if defined(_WIN32)
  #include <io.h>
  #include <process.h>
#else
  #include <unistd.h>
#endif
#include <vector>
#include <zlib.h>

namespace
{
namespace fs = std::filesystem;

int CurrentPid() noexcept
{
#if defined(_WIN32)
    return ::_getpid();
#else
    return ::getpid();
#endif
}

int OpenReadOnly(const fs::path& path) noexcept
{
#if defined(_WIN32)
    return ::_open(path.string().c_str(), _O_RDONLY | _O_BINARY);
#else
    return ::open(path.c_str(), O_RDONLY);
#endif
}

void CloseFd(int fd) noexcept
{
#if defined(_WIN32)
    (void)::_close(fd);
#else
    (void)::close(fd);
#endif
}

constexpr std::string_view kRedumpCue = "Breath of Fire III (USA).cue";
constexpr std::string_view kRedumpTrack1 = "Breath of Fire III (USA) (Track 1).bin";
constexpr std::string_view kRedumpTrack2 = "Breath of Fire III (USA) (Track 2).bin";

struct TempDir
{
    fs::path path;

    explicit TempDir(std::string_view tag)
    {
        const fs::path base =
            fs::temp_directory_path() /
            ("bof3_android_disc_test_" + std::string(tag) + "_" + std::to_string(CurrentPid()));
        std::error_code ec;
        fs::remove_all(base, ec);
        fs::create_directories(base, ec);
        path = base;
    }

    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    ~TempDir()
    {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

struct UniqueFd
{
    int fd = -1;

    explicit UniqueFd(int f) : fd(f) {}

    UniqueFd(const UniqueFd&) = delete;
    UniqueFd& operator=(const UniqueFd&) = delete;

    ~UniqueFd()
    {
        if (fd >= 0)
        {
            CloseFd(fd);
        }
    }
};

void WriteBytes(const fs::path& path, const std::vector<std::uint8_t>& data)
{
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    assert(out.is_open());
    if (!data.empty())
    {
        out.write(reinterpret_cast<const char*>(data.data()),
                  static_cast<std::streamsize>(data.size()));
    }
    assert(out.good());
}

void WriteText(const fs::path& path, std::string_view text)
{
    std::vector<std::uint8_t> bytes(text.begin(), text.end());
    WriteBytes(path, bytes);
}

void AppendLe16(std::vector<std::uint8_t>& out, std::uint16_t v)
{
    out.push_back(static_cast<std::uint8_t>(v & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
}

void AppendLe32(std::vector<std::uint8_t>& out, std::uint32_t v)
{
    out.push_back(static_cast<std::uint8_t>(v & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((v >> 16U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((v >> 24U) & 0xFFU));
}

struct ZipInputEntry
{
    std::string name;
    std::vector<std::uint8_t> data;
    bool deflate = true;
};

std::vector<std::uint8_t> DeflateRaw(const std::vector<std::uint8_t>& input)
{
    z_stream zs{};
    const int init_rc =
        deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
    if (init_rc != Z_OK)
    {
        std::abort();
    }
    std::vector<std::uint8_t> out(compressBound(static_cast<uLong>(input.size())) + 64U);
    zs.next_in = const_cast<Bytef*>(input.data());
    zs.avail_in = static_cast<uInt>(input.size());
    zs.next_out = out.data();
    zs.avail_out = static_cast<uInt>(out.size());
    const int rc = deflate(&zs, Z_FINISH);
    if (rc != Z_STREAM_END)
    {
        std::abort();
    }
    out.resize(zs.total_out);
    (void)deflateEnd(&zs);
    return out;
}

std::vector<std::uint8_t> BuildZip(const std::vector<ZipInputEntry>& entries)
{
    std::vector<std::uint8_t> zip;
    std::vector<std::uint8_t> cd;

    for (const ZipInputEntry& e : entries)
    {
        const std::uint32_t lfh_offset = static_cast<std::uint32_t>(zip.size());
        const uLong crc =
            crc32(0L, e.data.empty() ? nullptr : e.data.data(), static_cast<uInt>(e.data.size()));
        const std::vector<std::uint8_t> payload = e.deflate ? DeflateRaw(e.data) : e.data;
        const std::uint16_t method = e.deflate ? 8U : 0U;

        // Local file header
        AppendLe32(zip, 0x04034B50U);
        AppendLe16(zip, 20U);
        AppendLe16(zip, 0U);
        AppendLe16(zip, method);
        AppendLe16(zip, 0U);
        AppendLe16(zip, 0U);
        AppendLe32(zip, static_cast<std::uint32_t>(crc));
        AppendLe32(zip, static_cast<std::uint32_t>(payload.size()));
        AppendLe32(zip, static_cast<std::uint32_t>(e.data.size()));
        AppendLe16(zip, static_cast<std::uint16_t>(e.name.size()));
        AppendLe16(zip, 0U);
        zip.insert(zip.end(), e.name.begin(), e.name.end());
        zip.insert(zip.end(), payload.begin(), payload.end());

        // Central directory header
        AppendLe32(cd, 0x02014B50U);
        AppendLe16(cd, 20U);
        AppendLe16(cd, 20U);
        AppendLe16(cd, 0U);
        AppendLe16(cd, method);
        AppendLe16(cd, 0U);
        AppendLe16(cd, 0U);
        AppendLe32(cd, static_cast<std::uint32_t>(crc));
        AppendLe32(cd, static_cast<std::uint32_t>(payload.size()));
        AppendLe32(cd, static_cast<std::uint32_t>(e.data.size()));
        AppendLe16(cd, static_cast<std::uint16_t>(e.name.size()));
        AppendLe16(cd, 0U);
        AppendLe16(cd, 0U);
        AppendLe16(cd, 0U);
        AppendLe16(cd, 0U);
        AppendLe32(cd, 0U);
        AppendLe32(cd, lfh_offset);
        cd.insert(cd.end(), e.name.begin(), e.name.end());
    }

    const std::uint32_t cd_offset = static_cast<std::uint32_t>(zip.size());
    zip.insert(zip.end(), cd.begin(), cd.end());

    // End of central directory
    AppendLe32(zip, 0x06054B50U);
    AppendLe16(zip, 0U);
    AppendLe16(zip, 0U);
    AppendLe16(zip, static_cast<std::uint16_t>(entries.size()));
    AppendLe16(zip, static_cast<std::uint16_t>(entries.size()));
    AppendLe32(zip, static_cast<std::uint32_t>(cd.size()));
    AppendLe32(zip, cd_offset);
    AppendLe16(zip, 0U);
    return zip;
}

void Expect(bool cond, std::string_view msg)
{
    if (!cond)
    {
        std::cerr << "FAIL: " << msg << "\n";
        std::exit(1);
    }
}

void TestRendererModes()
{
    Expect(std::string_view(bof3_android_disc_default_renderer(1)) == "auto",
           "default renderer with Vulkan is auto");
    Expect(std::string_view(bof3_android_disc_default_renderer(0)) == "auto",
           "default renderer without Vulkan is auto");
    Expect(std::string_view(bof3_android_disc_sanitize_renderer("vulkan")) == "vulkan",
           "sanitize vulkan");
    Expect(std::string_view(bof3_android_disc_sanitize_renderer(" AUTO ")) == "auto",
           "sanitize auto with whitespace");
    Expect(std::string_view(bof3_android_disc_sanitize_renderer("Software")) == "software",
           "sanitize software");
    Expect(std::string_view(bof3_android_disc_sanitize_renderer("opengles")) == "opengles",
           "sanitize opengles");
    Expect(std::string_view(bof3_android_disc_sanitize_renderer("gles")) == "opengles",
           "gles alias maps to opengles");
    Expect(std::string_view(bof3_android_disc_sanitize_renderer("OpenGL")) == "opengles",
           "opengl alias maps to opengles");
    Expect(std::string_view(bof3_android_disc_sanitize_renderer("unknown")) == "auto",
           "unknown mode maps to auto");
    Expect(std::string_view(bof3_android_disc_sanitize_renderer(nullptr)) == "auto",
           "null mode maps to auto");
}

void TestEmptyAndCounts()
{
    const TempDir root("counts");
    WriteText(root.path / "saves" / "slot0.mcr", "save0");
    WriteText(root.path / "saves" / "slot1.mcr", "save1");
    WriteText(root.path / "saves" / ".hidden", "ignored");
    std::error_code ec;
    fs::create_directories(root.path / "mods" / "mod_a", ec);
    WriteText(root.path / "mods" / "mod_b.zip", "modb");
    WriteText(root.path / "mods" / ".DS_Store", "ignored");

    bof3_android_disc_status status{};
    Expect(bof3_android_disc_inspect(root.path.string().c_str(), &status) == 0,
           "inspect empty succeeds");
    Expect(status.installed == 0, "empty not installed");
    Expect(status.redump_exact == 0, "empty not redump_exact");
    Expect(status.save_count == 2, "save count == 2");
    Expect(status.mod_count == 2, "mod count == 2");
    Expect(std::string_view(status.format_label) == "None", "format label None");
}

void TestRedumpDamagedCueGuard()
{
    const TempDir root("damaged_redump");
    const fs::path disc = root.path / "disc";
    // Write a valid-looking CUE + tracks with wrong sizes under the pinned Redump filenames.
    WriteText(disc / kRedumpCue,
              "FILE \"Breath of Fire III (USA) (Track 1).bin\" BINARY\n  TRACK 01 MODE2/2352\n"
              "FILE \"Breath of Fire III (USA) (Track 2).bin\" BINARY\n  TRACK 02 AUDIO\n");
    WriteText(disc / kRedumpTrack1, "bad track 1");
    WriteText(disc / kRedumpTrack2, "bad track 2");

    bof3_android_disc_status status{};
    Expect(bof3_android_disc_inspect(root.path.string().c_str(), &status) == 0,
           "inspect damaged succeeds");
    Expect(status.installed == 0, "damaged Redump must not be treated as custom CUE");
    Expect(status.redump_exact == 0, "damaged Redump not exact");
    Expect(status.present_tracks == 3, "damaged Redump present_tracks == 3");
    Expect(std::string_view(status.format_label) == "Redump US", "damaged format Redump US");

    std::array<char, 256> err{};
    Expect(bof3_android_disc_verify(root.path.string().c_str(), nullptr, nullptr, err.data(),
                                    err.size()) != 0,
           "verify damaged Redump fails");
    Expect(err[0] != '\0', "verify damaged Redump reports error");
}

void TestCustomCueCaseMismatchImportAndVerify()
{
    const TempDir root("custom_cue");
    const fs::path src = root.path / "src";
    const fs::path app_files = root.path / "files";
    const fs::path cue_path = src / "MyBof3.CUE";
    const fs::path bin_path = src / "mybof3_track1.BIN";

    WriteText(cue_path, "\xEF\xBB\xBF"
                        "FILE \"MyBof3_Track1.bin\" BINARY\r\n"
                        "  TRACK 01 MODE2/2352\r\n");
    WriteText(bin_path, "dummy binary sector data");

    const UniqueFd cue_fd(OpenReadOnly(cue_path));
    const UniqueFd bin_fd(OpenReadOnly(bin_path));
    Expect(cue_fd.fd >= 0 && bin_fd.fd >= 0, "open custom cue+bin fds");

    const std::array<bof3_android_fd_entry, 2> entries = {{
        {.name = "MyBof3.CUE", .parent_id = "dir0", .depth = 0, .fd = cue_fd.fd},
        {.name = "mybof3_track1.BIN", .parent_id = "dir0", .depth = 0, .fd = bin_fd.fd},
    }};

    bof3_android_disc_status status{};
    std::array<char, 256> err{};
    const int rc =
        bof3_android_disc_import_fds(app_files.string().c_str(), entries.data(), entries.size(),
                                     nullptr, &status, err.data(), err.size());
    Expect(rc == 0, err.data());
    Expect(status.installed == 1, "custom cue installed");
    Expect(status.redump_exact == 0, "custom cue not redump");
    Expect(std::string_view(status.format_label) == "CUE + BIN", "format CUE + BIN");
    Expect(fs::is_regular_file(app_files / "disc" / "MyBof3_Track1.bin"),
           "track written with CUE-referenced casing");

    std::array<char, 512> primary{};
    Expect(bof3_android_disc_primary_path(app_files.string().c_str(), primary.data(),
                                          primary.size()) == 0,
           "primary_path succeeds");
    Expect(fs::path(primary.data()).filename() == "MyBof3.CUE", "primary_path returns MyBof3.CUE");

    Expect(bof3_android_disc_verify(app_files.string().c_str(), nullptr, &status, err.data(),
                                    err.size()) == 0,
           err.data());
    Expect(status.installed == 1, "verified custom cue still installed");
}

void TestSingleImagesIsoAndBfs()
{
    for (const auto& [filename, expected_fmt] : std::array<std::pair<const char*, const char*>, 2>{
             {{"bof3_custom.iso", "ISO"}, {"bof3_archive.bfs", "BFS"}}})
    {
        const TempDir root(expected_fmt);
        const fs::path src = root.path / "src" / filename;
        const fs::path app_files = root.path / "files";
        WriteText(src, "non-empty single disc image payload");

        const UniqueFd fd(OpenReadOnly(src));
        Expect(fd.fd >= 0, "open single image fd");
        const bof3_android_fd_entry entry{
            .name = filename, .parent_id = "", .depth = 0, .fd = fd.fd};

        bof3_android_disc_status status{};
        std::array<char, 256> err{};
        Expect(bof3_android_disc_import_fds(app_files.string().c_str(), &entry, 1U, nullptr,
                                            &status, err.data(), err.size()) == 0,
               err.data());
        Expect(status.installed == 1, "single image installed");
        Expect(std::string_view(status.format_label) == expected_fmt, "single image format");

        std::array<char, 512> primary{};
        Expect(bof3_android_disc_primary_path(app_files.string().c_str(), primary.data(),
                                              primary.size()) == 0,
               "single image primary path");
        Expect(fs::path(primary.data()).filename() == filename, "single image primary filename");
        Expect(bof3_android_disc_clear(app_files.string().c_str(), err.data(), err.size()) == 0,
               "clear installed disc");
        Expect(bof3_android_disc_inspect(app_files.string().c_str(), &status) == 0 &&
                   status.installed == 0,
               "cleared disc not installed");
    }
}

void TestZipImportCustomAndZipSlipRejection()
{
    const TempDir root("zip");
    const fs::path app_files = root.path / "files";

    // Valid custom CUE+BIN zip (deflated).
    const std::string cue_text = "FILE \"Disc.bin\" BINARY\n  TRACK 01 MODE2/2352\n";
    const std::string bin_text = "zipped binary disc track bytes 1234567890";
    const auto valid_zip = BuildZip({
        {.name = "__MACOSX/._Disc.cue", .data = {'x'}, .deflate = false},
        {.name = "nested/Disc.cue", .data = {cue_text.begin(), cue_text.end()}, .deflate = true},
        {.name = "nested/disc.bin", .data = {bin_text.begin(), bin_text.end()}, .deflate = true},
    });
    const fs::path zip_path = root.path / "disc.zip";
    WriteBytes(zip_path, valid_zip);
    const UniqueFd zip_fd(OpenReadOnly(zip_path));
    Expect(zip_fd.fd >= 0, "open valid zip fd");

    bof3_android_disc_status status{};
    std::array<char, 256> err{};
    const bof3_android_fd_entry valid_entry{
        .name = "disc.zip", .parent_id = "", .depth = 0, .fd = zip_fd.fd};
    Expect(bof3_android_disc_import_fds(app_files.string().c_str(), &valid_entry, 1U, nullptr,
                                        &status, err.data(), err.size()) == 0,
           err.data());
    Expect(status.installed == 1, "zip custom cue installed");
    Expect(std::string_view(status.format_label) == "CUE + BIN", "zip format CUE + BIN");
    Expect(fs::is_regular_file(app_files / "disc" / "Disc.bin"),
           "zip preserved CUE-referenced casing");

    // Redump-named zip with wrong checksum must fail SHA-1 verification.
    const auto bad_redump_zip = BuildZip({
        {.name = std::string(kRedumpCue), .data = {'a'}, .deflate = false},
        {.name = std::string(kRedumpTrack1), .data = {'b'}, .deflate = false},
        {.name = std::string(kRedumpTrack2), .data = {'c'}, .deflate = false},
    });
    const fs::path redump_zip_path = root.path / "redump_bad.zip";
    WriteBytes(redump_zip_path, bad_redump_zip);
    const UniqueFd redump_zip_fd(OpenReadOnly(redump_zip_path));
    const bof3_android_fd_entry redump_entry{
        .name = "redump_bad.zip", .parent_id = "", .depth = 0, .fd = redump_zip_fd.fd};
    err.fill('\0');
    Expect(bof3_android_disc_import_fds(app_files.string().c_str(), &redump_entry, 1U, nullptr,
                                        &status, err.data(), err.size()) != 0,
           "bad redump zip rejected");
    Expect(std::string_view(err.data()).find("Wrong size") != std::string_view::npos,
           "bad redump zip error mentions Wrong size");

    // Exact Redump CUE size (218 bytes) with wrong content must fail SHA-1 checksum check.
    const std::vector<std::uint8_t> bad_cue_218(218U, 'Z');
    const auto sha_zip = BuildZip({
        {.name = std::string(kRedumpCue), .data = bad_cue_218, .deflate = true},
        {.name = std::string(kRedumpTrack1), .data = {'b'}, .deflate = false},
        {.name = std::string(kRedumpTrack2), .data = {'c'}, .deflate = false},
    });
    const fs::path sha_zip_path = root.path / "redump_bad_sha.zip";
    WriteBytes(sha_zip_path, sha_zip);
    const UniqueFd sha_zip_fd(OpenReadOnly(sha_zip_path));
    const bof3_android_fd_entry sha_entry{
        .name = "redump_bad_sha.zip", .parent_id = "", .depth = 0, .fd = sha_zip_fd.fd};
    err.fill('\0');
    Expect(bof3_android_disc_import_fds(app_files.string().c_str(), &sha_entry, 1U, nullptr,
                                        &status, err.data(), err.size()) != 0,
           "bad redump sha1 rejected");
    Expect(std::string_view(err.data()).find("Checksum mismatch") != std::string_view::npos,
           "bad redump sha1 error mentions Checksum mismatch");

    // Zip-slip traversal must be rejected.
    const auto slip_zip = BuildZip({
        {.name = "../escape.iso", .data = {'e', 'v', 'i', 'l'}, .deflate = false},
    });
    const fs::path slip_zip_path = root.path / "slip.zip";
    WriteBytes(slip_zip_path, slip_zip);
    const UniqueFd slip_fd(OpenReadOnly(slip_zip_path));
    const bof3_android_fd_entry slip_entry{
        .name = "slip.zip", .parent_id = "", .depth = 0, .fd = slip_fd.fd};
    err.fill('\0');
    Expect(bof3_android_disc_import_fds(app_files.string().c_str(), &slip_entry, 1U, nullptr,
                                        &status, err.data(), err.size()) != 0,
           "zip-slip rejected");
    Expect(std::string_view(err.data()).find("unsafe path") != std::string_view::npos,
           "zip-slip error mentions unsafe path");
    Expect(!fs::exists(app_files / "escape.iso"), "zip-slip file was not written");
}

void TestCancelCallback()
{
    const TempDir root("cancel");
    const fs::path src = root.path / "game.iso";
    WriteText(src, "payload");
    const UniqueFd fd(OpenReadOnly(src));
    const bof3_android_fd_entry entry{.name = "game.iso", .parent_id = "", .depth = 0, .fd = fd.fd};

    const bof3_android_disc_callbacks cb{
        .user_data = nullptr,
        .on_progress = nullptr,
        .is_cancelled = [](void*) noexcept { return 1; },
    };
    std::array<char, 256> err{};
    Expect(bof3_android_disc_import_fds((root.path / "files").string().c_str(), &entry, 1U, &cb,
                                        nullptr, err.data(), err.size()) != 0,
           "cancelled import fails");
    Expect(std::string_view(err.data()).find("cancelled") != std::string_view::npos,
           "cancelled error text");
}

} // namespace

int main()
{
    TestRendererModes();
    TestEmptyAndCounts();
    TestRedumpDamagedCueGuard();
    TestCustomCueCaseMismatchImportAndVerify();
    TestSingleImagesIsoAndBfs();
    TestZipImportCustomAndZipSlipRejection();
    TestCancelCallback();
    std::cout << "android_disc_import_test: PASS\n";
    return 0;
}
