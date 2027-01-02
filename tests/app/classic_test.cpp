#include "app/config.h"
#include "app/pacer.h"
#include "base/bits.h"
#include "base/endian.h"
#include "base/fs.h"
#include "console/bus/arena.h"
#include "console/bus/console.h"
#include "console/cdrom/bcd.h"
#include "console/cdrom/cd.h"
#include "console/cdrom/disc.h"
#include "console/gpu/video.h"
#include "console/kernel/vsync.h"
#include "console/memcard.h"
#include "console/pad_bits.h"
#include "console/psyq/_backend.h"
#include "console/psyq/kernel.h"
#include "console/psyq/libetc.h"
#include "console/psyq/libgpu.h"
#include "console/psyq/libgte.h"
#include "console/spu/spu.h"
#include "platform/platform.h"
#include "platform/video/psx_raster.h"
#include "platform/video/video.h"
#include "runtime/game.h"
#include "runtime/machine.h"

#ifdef BOF3_PLATFORM_SDL
  #include "platform/audio/out.h"
  #include "platform/input/pad_input.h"
  #include "platform/sdl_platform.h"

  #include <SDL3/SDL_events.h>
  #include <SDL3/SDL_gamepad.h>
  #include <SDL3/SDL_hints.h>
  #include <SDL3/SDL_init.h>
  #include <SDL3/SDL_joystick.h>
  #include <SDL3/SDL_keycode.h>
  #include <SDL3/SDL_scancode.h>
  #include <SDL3/SDL_stdinc.h>
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#define CHECK(expr) ::classic::test::Check((expr), #expr, __FILE__, __LINE__)

namespace classic::test
{
namespace
{

int failures = 0;

void Check(bool ok, const char* expr, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, expr);
        ++failures;
    }
}

Options ParseArgs(std::initializer_list<std::string_view> args)
{
    std::vector<std::string> storage;
    std::vector<char*> argv;
    storage.reserve(args.size());
    argv.reserve(args.size());
    for (const std::string_view arg : args)
    {
        storage.emplace_back(arg);
    }
    for (std::string& arg : storage)
    {
        argv.push_back(arg.data());
    }
    return ParseOptions(static_cast<int>(argv.size()), argv.data());
}

std::uint16_t ReadVramPixel(psx::Video& gpu, std::int16_t x, std::int16_t y)
{
    std::uint32_t pair{};
    gpu.StoreImage({x, y, 1, 1}, &pair);
    return core::ReadLe16(reinterpret_cast<const std::uint8_t*>(&pair));
}

void CheckGpuBasics(psx::Video& gpu)
{
    gpu.HardReset();
    const auto pixel = [&gpu](std::int16_t x, std::int16_t y) { return ReadVramPixel(gpu, x, y); };

    // Translucent quad shared diagonal must be blended exactly once.
    constexpr std::uint32_t quad[] = {0x2A0000F8, 0, 4, 0x40000, 0x40004};
    CHECK(gpu.PushPrim(quad, 5) == 5);
    CHECK(pixel(0, 0) == 15 && pixel(2, 2) == 15 && pixel(3, 3) == 15);
    CHECK(pixel(4, 4) == 0);

    // Textured sprite + mask bit set/check.
    gpu.ClearImage({64, 0, 1, 1}, 8, 0, 0);
    gpu.ClearImage({1, 8, 1, 1}, 0, 248, 0);
    gpu.SetTexpageMode({.tex_x = 1});
    gpu.SetMask(1, 0);
    constexpr std::uint32_t sprite[] = {0x6D000000, 0x100010, 0x02000000};
    CHECK(gpu.PushPrim(sprite, 3) == 3);
    CHECK(pixel(16, 16) == 0x83E0);
    gpu.SetMask(0, 1);
    constexpr std::uint32_t point[] = {0x68FF0000, 0x100010};
    CHECK(gpu.PushPrim(point, 2) == 2);
    CHECK(pixel(16, 16) == 0x83E0);

    // MoveImage + clipping/offset.
    gpu.Reset();
    gpu.MoveImage({16, 16, 1, 1}, 17, 16);
    CHECK(pixel(17, 16) == 0x83E0);
    gpu.SetAreaEnd(3, 3);
    gpu.SetOffset(16, 16);
    CHECK(gpu.PushPrim(quad, 5) == 5);
    CHECK(pixel(16, 16) == 0x83E0);
    CHECK(gpu.PushPrim(quad, 3) == 3);
}

void TestPadConfig()
{
    Config cfg{};
    CHECK(cfg.pad.keymap == host::Keymap::Modern && !cfg.pad.confirm_cancel_swap);
    ParsePlainConfig("keymap = classic\nconfirm_cancel_swap = true\n", cfg);
    CHECK(cfg.pad.keymap == host::Keymap::Classic && cfg.pad.confirm_cancel_swap);
    ParsePlainConfig("keymap = modern\nconfirm_cancel_swap = false\n", cfg);
    CHECK(cfg.pad.keymap == host::Keymap::Modern && !cfg.pad.confirm_cancel_swap);
    CHECK(ParseArgs({"bof3-classic", "--classic-keys"}).classic_keys);
}

void TestPlainConfigAndStrictCli()
{
    Config cfg{};
    ParsePlainConfig("# comment\n"
                     "disc = \"/games/bof3.cue\" # inline\n"
                     "renderer = opengles\n"
                     "save_dir = /saves/dir\n"
                     "card1 = '/saves/slot1.mcr'\n"
                     "card2 = /saves/slot2.mcr\n"
                     "fullscreen = true\n"
                     "unknown_key = ignored\n",
                     cfg);
    CHECK(cfg.disc == std::filesystem::path("/games/bof3.cue"));
    CHECK(cfg.renderer == host::RendererMode::OpenGLES);
    CHECK(cfg.save_dir == std::filesystem::path("/saves/dir"));
    CHECK(cfg.card1 == std::filesystem::path("/saves/slot1.mcr"));
    CHECK(cfg.card2 == std::filesystem::path("/saves/slot2.mcr"));
    CHECK(cfg.fullscreen);

    Config quoted_hash_cfg{};
    ParsePlainConfig("disc = \"/games/bof3 #1.cue\" # trailing comment\n"
                     "save_dir = '/saves/slot #2'\n",
                     quoted_hash_cfg);
    CHECK(quoted_hash_cfg.disc == std::filesystem::path("/games/bof3 #1.cue"));
    CHECK(quoted_hash_cfg.save_dir == std::filesystem::path("/saves/slot #2"));

    Config ren_cfg{};
    ParsePlainConfig("renderer = auto\n", ren_cfg);
    CHECK(ren_cfg.renderer == host::RendererMode::Auto);
    ParsePlainConfig("renderer = vulkan\n", ren_cfg);
    CHECK(ren_cfg.renderer == host::RendererMode::Vulkan);
    ParsePlainConfig("renderer = software\n", ren_cfg);
    CHECK(ren_cfg.renderer == host::RendererMode::Software);

    const Options ok = ParseArgs({"bof3-classic", "/tmp/disc.cue", "--fullscreen"});
    CHECK(!ok.invalid && !ok.help && !ok.version && ok.fullscreen);
    CHECK(ok.disc == std::filesystem::path("/tmp/disc.cue"));
    CHECK(ParseArgs({"bof3-classic", "missing/bIn/"}).disc == "missing/bIn/");
    CHECK(ParseArgs({"bof3-classic", ""}).invalid);

    const Options all =
        ParseArgs({"bof3-classic", "--disc", "/games/bof3.cue", "-f", "--config",
                   "/etc/classic.cfg", "--save-dir", "/saves", "--card1", "/saves/1.mcr", "--card2",
                   "/saves/2.mcr", "--game-module", "/lib/game.so", "--gpu-debug"});
    CHECK(!all.invalid);
    CHECK(all.disc == std::filesystem::path("/games/bof3.cue"));
    CHECK(all.fullscreen);
    CHECK(all.config_path == std::filesystem::path("/etc/classic.cfg"));
    CHECK(all.save_dir == std::filesystem::path("/saves"));
    CHECK(all.card1 == std::filesystem::path("/saves/1.mcr"));
    CHECK(all.card2 == std::filesystem::path("/saves/2.mcr"));
    CHECK(all.game_module == std::filesystem::path("/lib/game.so"));
    CHECK(all.gpu_debug);

    CHECK(ParseArgs({"bof3-classic", "-v"}).version);
    CHECK(ParseArgs({"bof3-classic", "--version"}).version);
    CHECK(ParseArgs({"bof3-classic", "--build-info"}).build_info);
    CHECK(ParseArgs({"bof3-classic", "-h"}).help);

    const BuildInfo& build = GetBuildInfo();
    CHECK(VersionText().starts_with("bof3-classic "));
    CHECK(VersionText().find(build.git_commit) != std::string::npos);
    CHECK(VersionText().find(build.build_type) != std::string::npos);
    CHECK(BuildInfoText().find(build.git_commit_full) != std::string::npos);
    CHECK(BuildInfoText().find(build.compiler) != std::string::npos);
    CHECK(BuildInfoText().find(build.target) != std::string::npos);

    const std::string help = HelpText("bof3-classic");
    CHECK(help.find("--build-info") != std::string::npos);
    CHECK(help.find("--renderer") != std::string::npos);
    CHECK(help.find("vulkan") != std::string::npos);
    CHECK(help.find("opengles") != std::string::npos);
    CHECK(help.find("software") != std::string::npos);
    CHECK(help.find("--disc") != std::string::npos);
    CHECK(help.find("--save-dir") != std::string::npos);
    CHECK(help.find("--fullscreen") != std::string::npos);
    CHECK(help.find("BOF3_RENDERER") == std::string::npos);
    CHECK(help.find("--trace") == std::string::npos);
    CHECK(help.find("--retail-timing") == std::string::npos);

    host::RendererMode parsed_mode = host::RendererMode::Auto;
    CHECK(host::ParseRendererMode("auto", parsed_mode) && parsed_mode == host::RendererMode::Auto);
    CHECK(host::ParseRendererMode("Vulkan", parsed_mode) &&
          parsed_mode == host::RendererMode::Vulkan);
    CHECK(host::ParseRendererMode("opengles", parsed_mode) &&
          parsed_mode == host::RendererMode::OpenGLES);
    CHECK(host::ParseRendererMode("gles", parsed_mode) &&
          parsed_mode == host::RendererMode::OpenGLES);
    CHECK(host::ParseRendererMode("OpenGL", parsed_mode) &&
          parsed_mode == host::RendererMode::OpenGLES);
    CHECK(host::ParseRendererMode("software", parsed_mode) &&
          parsed_mode == host::RendererMode::Software);
    CHECK(!host::ParseRendererMode("bogus", parsed_mode));
    CHECK(!host::ParseRendererMode("", parsed_mode));

    const auto auto_plan = host::ResolveRendererFallbackPlan(host::RendererMode::Auto);
    CHECK(auto_plan.count == 3U);
    CHECK(auto_plan.steps[0] == host::RendererMode::Vulkan);
    CHECK(auto_plan.steps[1] == host::RendererMode::OpenGLES);
    CHECK(auto_plan.steps[2] == host::RendererMode::Software);
    const auto only_vk = host::ResolveRendererFallbackPlan(host::RendererMode::Vulkan);
    CHECK(only_vk.count == 1U && only_vk.steps[0] == host::RendererMode::Vulkan);
    const auto only_gles = host::ResolveRendererFallbackPlan(host::RendererMode::OpenGLES);
    CHECK(only_gles.count == 1U && only_gles.steps[0] == host::RendererMode::OpenGLES);
    const auto only_sw = host::ResolveRendererFallbackPlan(host::RendererMode::Software);
    CHECK(only_sw.count == 1U && only_sw.steps[0] == host::RendererMode::Software);

    const Options ren_eq = ParseArgs({"bof3-classic", "--renderer=opengles"});
    CHECK(!ren_eq.invalid && ren_eq.renderer == host::RendererMode::OpenGLES);

    const Options ren_sep = ParseArgs({"bof3-classic", "--renderer", "software"});
    CHECK(!ren_sep.invalid && ren_sep.renderer == host::RendererMode::Software);

    CHECK(ParseArgs({"bof3-classic", "--renderer=invalid"}).invalid);
    CHECK(ParseArgs({"bof3-classic", "--renderer"}).invalid);
    CHECK(ParseArgs({"bof3-classic", "--help"}).help);

    for (const char* bad_flag : {"--integer-scale", "--headless", "--frames", "--shot", "--vanilla",
                                 "--trace", "--retail-timing"})
    {
        CHECK(ParseArgs({"bof3-classic", bad_flag}).invalid);
    }
}

void TestFaithfulHardwareDefaults()
{
    const float ntsc_aspect = host::ConsoleDisplayAspect(256, 240, false);
    CHECK(std::fabs(ntsc_aspect - (128.0F / 105.0F)) < 1e-4F);

    CHECK(psx::spu_sample_rate == 44100U);

    CHECK(psx::mem_card_size == std::size_t{128U} * 1024U);
    CHECK(psx::mem_card_read_frame_v_blanks == 1 && psx::mem_card_write_frame_v_blanks == 2);
    CHECK(psx::mem_card_load_frames == 16 && psx::mem_card_format_frames == 37);

#ifdef BOF3_PLATFORM_SDL
    CHECK(host::TouchPointToPadBit(0.05F, 0.72F) == psx::pad_bit::left);
    CHECK(host::TouchPointToPadBit(0.95F, 0.72F) == psx::pad_bit::circle);
    CHECK(host::TouchPointToPadBit(0.85F, 0.85F) == psx::pad_bit::cross);
    CHECK(host::TouchPointToPadBit(0.05F, 0.10F) == psx::pad_bit::l2);
    CHECK(host::TouchPointToPadBit(1.00F, 0.10F) == psx::pad_bit::r2);
    CHECK(host::TouchPointToPadBit(0.55F, 0.90F) == psx::pad_bit::start);
    CHECK(host::TouchPointToPadBit(0.50F, 0.50F) == 0U);

    // Diagonal left-stick deflection must trigger both axes.
    CHECK(host::MapAnalogStickToDpad(0, 0) == 0U);
    CHECK(host::MapAnalogStickToDpad(13000, 13000) == (psx::pad_bit::right | psx::pad_bit::down));
    CHECK(host::MapAnalogStickToDpad(-13000, -13000) == (psx::pad_bit::left | psx::pad_bit::up));
#endif
}

void TestDeterministicHBlankGpuModel()
{
    psx::ResetVSyncState();
    const int idle_line = VSync(1);
    CHECK(idle_line > 0 && idle_line < 0xF1);

    psx::ConsumeOneVBlank();
    psx::NoteGpuCycles(200'000U);
    const int normal_line = VSync(1);
    CHECK(normal_line > idle_line && normal_line < 0xF1);

    // Heavy GPU frame deterministically reaches >= 0xF1 and clamps to NTSC 262.
    psx::ConsumeOneVBlank();
    psx::NoteGpuCycles(800'000U);
    const int heavy_line = VSync(1);
    CHECK(heavy_line >= 0xF1 && heavy_line <= 262);
}

void TestSpuHardwareAccuracy()
{
    auto spu_ptr = std::make_unique<psx::Spu>();
    psx::Spu& spu = *spu_ptr;
    spu.Init();

    // 1. Noise LFSR runs continuously at 44.1 kHz and advances even with no noise voices active.
    auto enable_noise_voice = [](psx::Spu& s)
    {
        s.WriteReg(0x180U, 0x3FFFU); // main vol L
        s.WriteReg(0x182U, 0x3FFFU); // main vol R
        s.WriteReg(0x000U, 0x3FFFU); // voice 0 vol L
        s.WriteReg(0x002U, 0x3FFFU); // voice 0 vol R
        s.WriteReg(0x004U, 0x1000U); // voice 0 pitch
        s.WriteReg(0x006U, 0x0200U); // voice 0 start addr
        s.WriteReg(0x008U, 0x00FFU); // fast attack
        s.WriteReg(0x00AU, 0x0000U); // sustain
        s.WriteReg(0x194U, 0x0001U); // noise enable voice 0
        s.WriteReg(0x188U, 0x0001U); // key on voice 0
        s.WriteReg(0x1AAU, 0xC000U | (15U << 10U)); // SPU enable, unmute, max noise shift
    };
    enable_noise_voice(spu);
    std::array<std::int16_t, 64> pcm_first{};
    std::array<std::int16_t, 64> pcm_second{};
    spu.PullSamples(pcm_first.data(), 32, nullptr);
    spu.PullSamples(pcm_second.data(), 32, nullptr);
    CHECK(pcm_first != pcm_second);

    // Silent advance with no noise voice active must still shift the LFSR output.
    spu.Reset(false);
    spu.Init();
    spu.WriteReg(0x1AAU, 0xC000U | (15U << 10U));
    std::array<std::int16_t, 64> pcm_after_silent{};
    spu.PullSamples(pcm_after_silent.data(), 32, nullptr);
    enable_noise_voice(spu);
    spu.PullSamples(pcm_after_silent.data(), 32, nullptr);
    CHECK(pcm_after_silent != pcm_first);

    // 2. Volume sweep: negative phase increase uses (-8 + bits) and reads back at 0x200..0x25E.
    spu.Reset(false);
    spu.Init();
    std::array<std::int16_t, 64> pcm{};
    // Voice 0 left: sweep mode (bit 15), linear (0), increase (0), negative phase (bit 12), shift
    // 0, step 0 -> step = -8 * 2048 = -16384 per tick.
    spu.WriteReg(0x000U, 0x9000U);
    spu.WriteReg(0x002U, 0x3FFFU);
    spu.WriteReg(0x004U, 0x1000U);
    spu.WriteReg(0x006U, 0x0200U); // start addr 0x1000
    spu.WriteReg(0x008U, 0x00FFU); // fast attack
    spu.WriteReg(0x00AU, 0x0000U);
    spu.WriteReg(0x188U, 0x0001U); // key on voice 0
    spu.PullSamples(pcm.data(), 1, nullptr);
    const auto cur_vl = static_cast<std::int16_t>(spu.ReadReg(0x200U));
    CHECK(cur_vl == -16384);

    // 3. SPUSTAT bit 11 tracks capture half directly from capture_pos_.
    spu.Reset(false);
    spu.Init();
    CHECK((spu.ReadReg(0x1AEU) & (1U << 11U)) == 0U);
    std::array<std::int16_t, 512> cap_pcm{};
    spu.PullSamples(cap_pcm.data(), 256, nullptr);
    CHECK((spu.ReadReg(0x1AEU) & (1U << 11U)) != 0U);
    spu.PullSamples(cap_pcm.data(), 256, nullptr);
    CHECK((spu.ReadReg(0x1AEU) & (1U << 11U)) == 0U);
}

void TestPsxRasterizerStandalone()
{
    host::PsxRasterizer raster;
    CheckGpuBasics(raster);

    // Horizontally flipped sprite samples tu .. tu-w+1 (never tu+1).
    raster.HardReset();
    constexpr std::array<std::uint16_t, 6> texels = {0x001FU, 0x03E0U, 0x7C00U,
                                                     0x7FFFU, 0x0010U, 0x0000U};
    std::array<std::uint32_t, 3> packed_tex{};
    for (std::size_t i = 0; i < packed_tex.size(); ++i)
    {
        packed_tex[i] = static_cast<std::uint32_t>(texels[i * 2U]) |
                        (static_cast<std::uint32_t>(texels[(i * 2U) + 1U]) << 16U);
    }
    raster.LoadImage({74, 0, 6, 1}, packed_tex.data());
    raster.SetTexpageMode({.tex_x = 1, .bpp = 2, .tex_flip_x = 1});
    constexpr std::uint32_t flip_sprite[] = {0x65000000U, (20U << 16U) | 20U, 13U,
                                             (1U << 16U) | 4U};
    CHECK(raster.PushPrim(flip_sprite, 4) == 4);
    CHECK(ReadVramPixel(raster, 20, 20) == texels[3]);
    CHECK(ReadVramPixel(raster, 21, 20) == texels[2]);
    CHECK(ReadVramPixel(raster, 22, 20) == texels[1]);
    CHECK(ReadVramPixel(raster, 23, 20) == texels[0]);

    // MoveImage downward overlapping copy must preserve upper rows.
    raster.HardReset();
    raster.ClearImage({0, 10, 4, 1}, 248, 0, 0);
    raster.ClearImage({0, 11, 4, 1}, 0, 248, 0);
    raster.MoveImage({0, 10, 4, 2}, 0, 11);
    CHECK(ReadVramPixel(raster, 0, 11) == 0x001FU);
    CHECK(ReadVramPixel(raster, 0, 12) == 0x03E0U);

    // MoveImage vertical wraparound overlap (single-wrap and bidirectional).
    raster.HardReset();
    raster.ClearImage({0, 510, 4, 1}, 248, 0, 0);
    raster.ClearImage({0, 511, 4, 1}, 0, 248, 0);
    raster.ClearImage({0, 0, 4, 1}, 0, 0, 248);
    raster.ClearImage({0, 1, 4, 1}, 248, 248, 0);
    raster.MoveImage({0, 510, 4, 4}, 0, 511);
    CHECK(ReadVramPixel(raster, 0, 511) == 0x001FU);
    CHECK(ReadVramPixel(raster, 0, 0) == 0x03E0U);
    CHECK(ReadVramPixel(raster, 0, 1) == 0x7C00U);
    CHECK(ReadVramPixel(raster, 0, 2) == 0x03FFU);

    raster.HardReset();
    raster.ClearImage({0, 0, 2, 1}, 248, 0, 0);
    raster.ClearImage({0, 1, 2, 1}, 0, 248, 0);
    raster.ClearImage({0, 509, 2, 1}, 0, 0, 248);
    raster.MoveImage({0, 0, 2, 510}, 0, 500);
    CHECK(ReadVramPixel(raster, 0, 500) == 0x001FU);
    CHECK(ReadVramPixel(raster, 0, 501) == 0x03E0U);
    CHECK(ReadVramPixel(raster, 0, 497) == 0x7C00U);

    // ClearImage({0, 0, 1024, 512}) through gpu.cpp must clear pixel (1023, 511).
    raster.HardReset();
    raster.ClearImage({1023, 511, 1, 1}, 248, 0, 0);
    CHECK(ReadVramPixel(raster, 1023, 511) != 0U);
    psx::Video* const prev_video = psx::SetActiveVideo(&raster);
    RECT full_vram{0, 0, 1024, 512};
    CHECK(ClearImage(&full_vram, 0, 0, 0) == 0);
    psx::SetActiveVideo(prev_video);
    CHECK(ReadVramPixel(raster, 1023, 511) == 0U);

    // 15-bit and 24-bit scanout without SDL.
    raster.ClearImage({0, 0, 32, 32}, 248, 0, 0);
    raster.DisplayArea(0U, 0U);
    raster.SetDisplayMode({.horizontal_resolution = 1});
    raster.DisplayEnable(true);
    const psx::FrameInfo info15 = raster.GetFrameInfo();
    CHECK(info15.display_w == 320 && info15.display_h == 240 && !info15.color_24bit);
    if (info15.display_w < 17 || info15.display_h < 17)
    {
        return;
    }
    const auto display_w = static_cast<std::size_t>(info15.display_w);
    const auto display_h = static_cast<std::size_t>(info15.display_h);
    std::vector<std::uint32_t> xrgb(display_w * display_h, 0U);
    const std::size_t sample_idx = (16U * display_w) + 16U;
    CHECK(xrgb.size() > sample_idx);
    if (xrgb.size() <= sample_idx)
    {
        return;
    }
    const int pitch = info15.display_w * static_cast<int>(sizeof(std::uint32_t));
    raster.ScanoutXrgb8888(xrgb.data(), pitch);
    CHECK(xrgb[0] != 0U);
    CHECK(xrgb[sample_idx] != 0U);

    raster.SetDisplayMode({.horizontal_resolution = 1, .rgb24 = 1});
    const psx::FrameInfo info24 = raster.GetFrameInfo();
    CHECK(info24.color_24bit);
    std::fill(xrgb.begin(), xrgb.end(), 0U);
    raster.ScanoutXrgb8888(xrgb.data(), pitch);
    CHECK(xrgb[0] != 0U);
}

void TestPsxScanoutBitExact()
{
    host::PsxRasterizer raster;
    raster.HardReset();
    std::array<std::uint16_t, 1024> row16{};
    for (std::size_t i = 0U; i < row16.size(); ++i)
    {
        row16[i] = static_cast<std::uint16_t>((i * 257U + 0x1357U) & 0xFFFFU);
    }
    std::array<std::uint32_t, 512> packed{};
    std::memcpy(packed.data(), row16.data(), sizeof(row16));
    raster.LoadImage({0, 0, 1024, 1}, packed.data());

    const auto ref15 = [&](int dx, int x) -> std::uint32_t
    {
        const std::uint32_t w = row16[static_cast<std::size_t>((dx + x) & 1023)];
        const std::uint32_t rgb = ((w & 31U) << 19U) | ((w & 992U) << 6U) | ((w & 31744U) >> 7U);
        return rgb | ((rgb >> 5U) & 0x070707U);
    };
    const auto ref24 = [&](int dx, int x) -> std::uint32_t
    {
        const auto byte = [&](int pos) -> std::uint32_t
        {
            const std::uint32_t w = row16[static_cast<std::size_t>((dx + (pos / 2)) & 1023)];
            return (w >> static_cast<unsigned int>((pos & 1) * 8)) & 255U;
        };
        const int p = x * 3;
        return (byte(p) << 16U) | (byte(p + 1) << 8U) | byte(p + 2);
    };

    for (const int dx : {0, 1020})
    {
        raster.DisplayArea(static_cast<unsigned int>(dx), 0U);
        raster.SetDisplayMode({.horizontal_resolution = 1, .rgb24 = 0});
        std::vector<std::uint32_t> out(320U * 240U, 0U);
        raster.ScanoutXrgb8888(out.data(), 320 * 4);
        for (int x = 0; x < 320; ++x)
        {
            CHECK(out[static_cast<std::size_t>(x)] == ref15(dx, x));
        }

        raster.SetDisplayMode({.horizontal_resolution = 1, .rgb24 = 1});
        std::fill(out.begin(), out.end(), 0U);
        raster.ScanoutXrgb8888(out.data(), 320 * 4);
        for (int x = 0; x < 320; ++x)
        {
            CHECK(out[static_cast<std::size_t>(x)] == ref24(dx, x));
        }
    }
}

class TestPlatform final : public host::Platform
{
public:
    TestPlatform() { psx::SetActiveVideo(&raster_); }

    ~TestPlatform() override
    {
        if (psx::ActiveVideo() == &raster_)
        {
            psx::SetActiveVideo(nullptr);
        }
    }

    TestPlatform(const TestPlatform&) = delete;
    TestPlatform& operator=(const TestPlatform&) = delete;

    [[nodiscard]] psx::Video& Video() noexcept override { return raster_; }

    [[nodiscard]] bool PumpFrame() override
    {
        ++pumps;
        return keep_running;
    }

    [[nodiscard]] std::uint16_t PollPad1() override { return input; }

    void PushAudio(std::span<const std::int16_t> stereo_s16) override
    {
        if (!stereo_s16.empty())
        {
            ++audio_pushes;
        }
    }

    void Present(bool /*flush*/) override
    {
        ++frames;
        const psx::FrameInfo info = raster_.GetFrameInfo();
        display_on = info.display_on;
        width = info.display_w;
        height = info.display_h;
        display_aspect = raster_.DisplayAspect();
        if (info.display_on && info.display_w > 0 && info.display_h > 0)
        {
            const std::size_t count =
                static_cast<std::size_t>(info.display_w) * static_cast<std::size_t>(info.display_h);
            scanout_.resize(count);
            raster_.ScanoutXrgb8888(scanout_.data(),
                                    info.display_w * static_cast<int>(sizeof(std::uint32_t)));
            had_pixels = true;
            first_pixel = scanout_[0];
            return;
        }
        had_pixels = false;
        first_pixel = 0U;
    }

    [[nodiscard]] std::string_view RendererName() const noexcept override { return "software"; }

    [[nodiscard]] bool IsPaused() const noexcept override { return paused; }

    [[nodiscard]] bool ConsumeClockReset() noexcept override
    {
        const bool was = clock_reset;
        clock_reset = false;
        return was;
    }

    void SleepNs(std::int64_t ns) noexcept override
    {
        ++sleep_calls;
        last_sleep_ns = ns;
    }

    std::uint16_t input = 0U;
    bool keep_running = true;
    bool paused = false;
    bool clock_reset = false;
    int pumps = 0;
    int frames = 0;
    int audio_pushes = 0;
    int sleep_calls = 0;
    std::int64_t last_sleep_ns = 0;
    bool display_on = false;
    bool had_pixels = false;
    int width = 0;
    int height = 0;
    float display_aspect = 0.0F;
    std::uint32_t first_pixel = 0U;

private:
    host::PsxRasterizer raster_;
    std::vector<std::uint32_t> scanout_;
};

class DummyDiscSource final : public psx::DiscSource
{
public:
    bool logo_requested = false;

    std::optional<psx::DiscFile> Find(std::string_view path) override
    {
        if (path == "logo.str")
        {
            logo_requested = true;
            return psx::DiscFile{.lba = 0, .size = psx::sector_size};
        }
        return std::nullopt;
    }

    std::span<const std::uint8_t> SectorView(std::uint32_t,
                                             std::span<std::uint8_t, psx::raw_sector_size>) override
    {
        return {};
    }

    [[nodiscard]] std::uint32_t TotalSectors() const override { return 0U; }
};

void SessionTestGameMain()
{
    for (int i = 0; i < 3; ++i)
    {
        VSync(0);
    }
    (void)machine::Machine::PlayLogoMovie();
}

void TestGenericPortAndSession()
{
    auto platform = std::make_unique<TestPlatform>();
    platform->input = static_cast<std::uint16_t>(psx::pad_bit::cross | psx::pad_bit::start);

    auto& video = platform->Video();
    CHECK(psx::ActiveVideo() == &video);
    CHECK(platform->RendererName() == "software");
    CHECK(platform->PumpFrame());
    CHECK(platform->PollPad1() == platform->input);
    CHECK(!platform->IsDriverVsyncActive());

    video.HardReset();
    video.ClearImage({0, 0, 32, 32}, 248, 0, 0);
    video.DisplayArea(0U, 0U);
    video.SetDisplayMode({.horizontal_resolution = 1});
    video.DisplayEnable(false);
    platform->Present(true);
    CHECK(platform->frames == 1);
    CHECK(!platform->display_on && !platform->had_pixels);

    video.DisplayEnable(true);
    platform->Present(true);
    CHECK(platform->frames == 2);
    CHECK(platform->display_on && platform->had_pixels);
    CHECK(platform->width == 320 && platform->height == 240);
    CHECK(platform->first_pixel != 0U);
    CHECK(platform->display_aspect > 1.0F);

    video.SetDisplayMode({.horizontal_resolution = 1, .rgb24 = 1});
    platform->Present(true);
    CHECK(platform->frames == 3);
    CHECK(platform->display_on && platform->had_pixels);
    CHECK(platform->width == 320 && platform->height == 240);
    CHECK(platform->first_pixel != 0U);
    CHECK(platform->display_aspect > 1.0F);

    // PacedLoop deterministic BeginTick / EndTick tests.
    classic::PacedLoop loop;
    constexpr std::int64_t ntsc = static_cast<std::int64_t>(psx::ntsc_period_ns);
    const classic::PacedTick t0 = loop.BeginTick(*platform, false, 1'000'000LL);
    CHECK(!t0.paused && t0.vblanks == 1U && t0.period_ns == ntsc);
    const int sleeps_before_end = platform->sleep_calls;
    loop.EndTick(*platform, t0, true, 1'000'000LL + 2'000'000LL);
    CHECK(platform->sleep_calls == sleeps_before_end + 1);
    CHECK(platform->last_sleep_ns == ntsc - 2'000'000LL);

    // Sub-frame delta sleeps for remainder without advancing vblanks.
    const classic::PacedTick t_short = loop.BeginTick(*platform, false, 1'000'000LL + 5'000'000LL);
    CHECK(!t_short.paused && t_short.vblanks == 0U);
    CHECK(platform->last_sleep_ns == ntsc - 5'000'000LL);

    // Paused platform sleeps background interval and resets clock.
    platform->paused = true;
    const classic::PacedTick t_paused = loop.BeginTick(*platform, false, 50'000'000LL);
    CHECK(t_paused.paused && t_paused.vblanks == 0U);
    CHECK(platform->last_sleep_ns == classic::PacedLoop::background_sleep_ns);
    platform->paused = false;

    // Session StepVBlank and Tick with deterministic clock injection.
    DummyDiscSource disc;
    const machine::Game game{
        .title = "Test",
        .serial = "TEST-00000",
        .boot_exe = "",
        .config_name = "test",
        .logo_movie_path = "logo.str",
        .logo_movie_sectors = 1U,
        .main = &SessionTestGameMain,
    };
    auto machine = machine::Machine::Create(disc, game, platform->Video());
    CHECK(machine != nullptr);
    if (machine)
    {
        classic::Session session(*machine, *platform);
        const int frames_before = platform->frames;
        const machine::VBlankStep step = session.StepVBlank(classic::StepPresent::Present);
        CHECK(step.running && step.vsync == 1U && step.frame == 1U);
        CHECK(platform->frames == frames_before + 1);
        CHECK(platform->audio_pushes >= 1);

        // First deterministic Tick runs 1 VBlank and sleeps 1 period (0 ns spent).
        const int sleeps_before_tick = platform->sleep_calls;
        CHECK(session.Tick(100'000'000LL));
        CHECK(platform->sleep_calls == sleeps_before_tick + 1);
        CHECK(platform->last_sleep_ns == ntsc);

        // Second deterministic Tick 1 period later advances another VBlank.
        CHECK(session.Tick(100'000'000LL + ntsc));

        // Quit during the display VSync, before the movie can read a sector.
        CHECK(session.StepVBlank(classic::StepPresent::Present).running);
        CHECK(disc.logo_requested);

        // Quit from PumpEvents terminates Tick cleanly.
        platform->keep_running = false;
        CHECK(!session.Tick(100'000'000LL + (2 * ntsc)));
        machine.reset();
    }

    platform.reset();
    CHECK(psx::ActiveVideo() == nullptr);
    CHECK(classic::PacedLoop::NowNs() > 0);
}

void TestCueBomAndUnquotedFile()
{
    const std::filesystem::path tmp_dir =
        std::filesystem::temp_directory_path() / "bof3-classic-cue-test";
    std::error_code ec;
    std::filesystem::remove_all(tmp_dir, ec);
    std::filesystem::create_directories(tmp_dir, ec);

    // Build a minimal 18-sector raw MODE2/2352 image with ISO9660 PVD at LBA 16.
    std::vector<std::uint8_t> bin_bytes(18U * psx::raw_sector_size, 0U);
    std::uint8_t* const pvd_raw = bin_bytes.data() + (16U * psx::raw_sector_size);
    pvd_raw[15U] = psx::mode2;
    std::uint8_t* const pvd = pvd_raw + psx::xa_user_offset;
    pvd[0] = 1U;
    pvd[1] = 'C';
    pvd[2] = 'D';
    pvd[3] = '0';
    pvd[4] = '0';
    pvd[5] = '1';
    pvd[6] = 1U;
    std::uint8_t* const root = pvd + 156U;
    root[0] = 34U;
    core::WriteLe32(root + 2U, 17U);
    core::WriteLe32(root + 10U, psx::sector_size);
    root[32U] = 1U;
    root[33U] = 0U;

    const std::filesystem::path bin_path = tmp_dir / "track01.bin";
    const std::filesystem::path cue_path = tmp_dir / "bom_unquoted.cue";
    CHECK(core::WriteFileAtomic(bin_path, bin_bytes).has_value());
    const std::string cue_text = "\xEF\xBB\xBF"
                                 "FILE\ttrack01.bin BINARY\r\n"
                                 "  TRACK 01 MODE2/2352\r\n"
                                 "    INDEX 01 00:00:00\r\n";
    const std::span<const std::uint8_t> cue_span(
        reinterpret_cast<const std::uint8_t*>(cue_text.data()), cue_text.size());
    CHECK(core::WriteFileAtomic(cue_path, cue_span).has_value());

    auto disc = psx::OpenCueImage(cue_path);
    CHECK(disc != nullptr);
    if (disc)
    {
        CHECK(disc->TotalSectors() == 18U);
        disc.reset();
    }
    std::filesystem::remove_all(tmp_dir, ec);
}

#ifdef BOF3_PLATFORM_SDL
void TestSoftwareVideo(host::RendererMode mode = host::RendererMode::Software)
{
    const host::PlatformConfig cfg{
        .title = "Breath of Fire III (Classic)",
        .renderer = mode,
    };
    auto platform_result = host::CreateSdlPlatform(cfg);
    CHECK(platform_result.has_value());
    if (!platform_result)
    {
        std::fprintf(stderr, "%s\n", platform_result.error().c_str());
        return;
    }
    auto platform = std::move(*platform_result);
    CHECK(platform->RendererName() == "software");
    auto& video = platform->Video();
    CHECK(psx::ActiveVideo() == &video);
    CheckGpuBasics(video);

    video.SetDisplayMode({.horizontal_resolution = 1});
    video.DisplayEnable(true);
    platform->Present();
    video.SetDisplayMode({.horizontal_resolution = 1, .rgb24 = 1});
    platform->Present();
    CHECK(!platform->IsPaused());
    platform.reset();
    CHECK(psx::ActiveVideo() == nullptr);
}
#endif

void TestMemCardExplicitPathAndSerial()
{
    psx::DiskCardStore store("/tmp/bof3-default-saves");
    const auto custom = std::filesystem::absolute("custom/cardA.mcr");
    store.SetCardPath(0, custom);
    store.SetCardPath(1, "rel_cardB.mcr");
    CHECK(store.CardPath(0) == custom);
    CHECK(store.CardPath(1) == std::filesystem::path("/tmp/bof3-default-saves/rel_cardB.mcr"));

    CHECK(psx::SerialInSystemCnf("BOOT = cdrom:\\SLUS_004.22;1\r\nTCB = 4\r\n") == "SLUS-00422");
    CHECK(psx::SerialInSystemCnf("BOOT = cdrom:\\SCES_012.34;1") == "SCES-01234");
    CHECK(!psx::SerialInSystemCnf("BOOT = cdrom:\\GAME.EXE;1").has_value());
}

constexpr int card_create_one_block = (1 << 16) | 0x0200;
constexpr int card_write = 0x0002;
constexpr int card_async = 0x8000;

void TestMemCardFailedPersistRollsBackWrite()
{
    const std::filesystem::path tmp_dir =
        std::filesystem::temp_directory_path() / "bof3-classic-memcard-rollback-test";
    std::error_code ec;
    std::filesystem::remove_all(tmp_dir, ec);
    const std::filesystem::path card_path = tmp_dir / "card1.mcr";

    psx::EventKernel& events = psx::ActiveConsole()->events;
    events.Reset();
    const std::int32_t err_event = events.OpenEvent(SwCARD, EvSpERROR, EvMdNOINTR, nullptr);
    CHECK(err_event != -1);
    CHECK(events.EnableEvent(err_event) == 1);

    auto cards = std::make_unique<psx::MemoryCards>();
    cards->Configure(tmp_dir);
    const int fd = cards->Open("bu00:BASLUS-00422FAIL", card_create_one_block | card_async);
    CHECK(fd >= 0);
    const auto initial_disk = core::ReadFileBytes(card_path);
    CHECK(initial_disk.has_value());
    const std::vector<std::uint8_t> before = initial_disk.value_or(std::vector<std::uint8_t>{});
    const std::vector<char> save(psx::mem_card_frame_size * 2, 0x5A);

    // Replace card1.mcr with a non-empty directory so atomic rename fails on every OS.
    std::filesystem::remove(card_path, ec);
    std::filesystem::create_directories(card_path / "blocker", ec);
    CHECK(cards->Write(fd, save.data(), save.size()) == -1);
    CHECK(events.TestEvent(err_event) == 1);
    CHECK(std::ranges::equal(cards->Data(0), before));
    CHECK(cards->Close(fd) == 0);

    // Restore file target and verify retry persists cleanly.
    std::filesystem::remove_all(card_path, ec);
    CHECK(core::WriteFileAtomic(card_path, before).has_value());
    const int retry = cards->Open("bu00:BASLUS-00422FAIL", card_write);
    CHECK(cards->Write(retry, save.data(), save.size()) == static_cast<std::int32_t>(save.size()));
    CHECK(cards->Close(retry) == 0);
    const auto persisted = core::ReadFileBytes(card_path);
    CHECK(persisted.has_value() && std::ranges::equal(*persisted, cards->Data(0)));

    CHECK(events.CloseEvent(err_event) == 1);
    cards.reset();
    std::filesystem::remove_all(tmp_dir, ec);
}

void TestMemCardTruncatedWriteFailsAndShortReadSucceeds()
{
    auto cards = std::make_unique<psx::MemoryCards>();
    const int fd = cards->Open("bu00:BASLUS-00422TAIL", card_create_one_block);
    CHECK(fd >= 0);
    const std::vector<std::uint8_t> before(cards->Data(0).begin(), cards->Data(0).end());
    std::vector<char> tail(psx::mem_card_frame_size * 2, 0x33);
    const auto last_frame =
        static_cast<std::uint32_t>(psx::mem_card_block_size - psx::mem_card_frame_size);

    CHECK(cards->Lseek(fd, last_frame, SEEK_SET) == last_frame);
    CHECK(cards->Write(fd, tail.data(), tail.size()) == -1);
    CHECK(std::ranges::equal(cards->Data(0), before));
    CHECK(cards->Lseek(fd, 0, SEEK_CUR) == last_frame);
    CHECK(cards->Read(fd, tail.data(), tail.size()) ==
          static_cast<std::int32_t>(psx::mem_card_frame_size));
    CHECK(cards->Close(fd) == 0);
}

extern "C"
{
    void PsxBackend_SpuMemRead(unsigned int offset, void* dst, unsigned int size);
    void PsxBackend_SpuMemWrite(unsigned int offset, const void* src, unsigned int size);
    void PsxBackend_SpuDmaWrite(unsigned int offset, const void* src, unsigned int size);
}

void TestSpuDmaTailRounding()
{
    psx::MemoryArenas arenas;
    auto* prev = psx::SetActiveArenas(&arenas);
    auto area_work = arenas.Region(psx::ArenaId::AreaWork);

    std::array<std::uint8_t, 160> stack_src{};
    for (std::size_t i = 0; i < 160U; ++i)
    {
        const auto v = static_cast<std::uint8_t>(0x10U + (i & 0x7FU));
        area_work[i] = v;
        area_work[psx::sector_size + i] = v;
        stack_src[i] = v;
    }

    std::array<std::uint8_t, 160> zeros{};
    std::array<std::uint8_t, 160> out{};

    PsxBackend_SpuMemWrite(0x2000U, zeros.data(), static_cast<unsigned int>(zeros.size()));
    PsxBackend_SpuDmaWrite(0x2000U, area_work.data() + psx::sector_size, 70U);
    PsxBackend_SpuMemRead(0x2000U, out.data(), static_cast<unsigned int>(out.size()));
    CHECK(out[69] == static_cast<std::uint8_t>(0x10U + (69U & 0x7FU)));
    CHECK(out[70] == static_cast<std::uint8_t>(0x10U + (70U & 0x7FU)));
    CHECK(out[127] == static_cast<std::uint8_t>(0x10U + (127U & 0x7FU)));
    CHECK(out[128] == 0U);

    PsxBackend_SpuMemWrite(0x3000U, zeros.data(), static_cast<unsigned int>(zeros.size()));
    PsxBackend_SpuDmaWrite(0x3000U, stack_src.data(), 70U);
    PsxBackend_SpuMemRead(0x3000U, out.data(), static_cast<unsigned int>(out.size()));
    CHECK(out[69] == static_cast<std::uint8_t>(0x10U + (69U & 0x7FU)));
    CHECK(out[70] == 0U);

    PsxBackend_SpuMemWrite(0x4000U, zeros.data(), static_cast<unsigned int>(zeros.size()));
    PsxBackend_SpuDmaWrite(0x4000U, area_work.data(), 70U);
    PsxBackend_SpuMemRead(0x4000U, out.data(), static_cast<unsigned int>(out.size()));
    CHECK(out[69] == static_cast<std::uint8_t>(0x10U + (69U & 0x7FU)));
    CHECK(out[70] == 0U);

    psx::SetActiveArenas(prev);
}

#ifdef BOF3_PLATFORM_SDL
void TestAudioRateControlAndStream()
{
    CHECK(host::ComputeAudioRateRatio(40.0F, 40.0F) == 1.0F);
    CHECK(host::ComputeAudioRateRatio(43.5F, 40.0F) == 1.0F);
    CHECK(host::ComputeAudioRateRatio(36.5F, 40.0F) == 1.0F);
    CHECK(host::ComputeAudioRateRatio(10.0F, 40.0F) < 1.0F);
    CHECK(host::ComputeAudioRateRatio(70.0F, 40.0F) > 1.0F);
    CHECK(host::ComputeAudioRateRatio(0.0F, 40.0F) >= 0.995F);
    CHECK(host::ComputeAudioRateRatio(1000.0F, 40.0F) <= 1.005F);
    CHECK(host::ComputeAudioRateRatio(40.0F, 0.0F) == 1.0F);

    SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
    host::AudioOut audio;
    if (audio.Open())
    {
        CHECK(audio.QueuedMs() >= 30.0F);
        CHECK(audio.DrcRatio() == 1.0F);

        std::vector<std::int16_t> samples(735U * 2U, 1000);
        audio.PushSamples(samples);
        CHECK(audio.QueuedMs() > 0.0F);
        CHECK(audio.DrcRatio() >= 0.995F && audio.DrcRatio() <= 1.005F);

        audio.Close();
    }
}
#endif

void TestMathAndEndianBitExact()
{
    constexpr std::array<std::uint8_t, 8> bytes = {0x78U, 0x56U, 0x34U, 0x12U,
                                                   0xEFU, 0xCDU, 0xABU, 0x90U};
    static_assert(core::ReadLe16(bytes.data()) == 0x5678U);
    static_assert(core::ReadLe32(bytes.data()) == 0x12345678U);
    static_assert(core::ReadLe64(bytes.data()) == 0x90ABCDEF12345678ULL);
    static_assert(core::ReadBe16(bytes.data()) == 0x7856U);
    static_assert(core::ReadBe32(bytes.data()) == 0x78563412U);

    std::array<std::uint8_t, 4> out{};
    core::WriteLe32(out.data(), 0x12345678U);
    CHECK(out[0] == 0x78U && out[1] == 0x56U && out[2] == 0x34U && out[3] == 0x12U);
    core::WriteLe16(out.data(), 0xCAFEU);
    CHECK(out[0] == 0xFEU && out[1] == 0xCAU);

    CHECK(core::Clamp16(40000) == 32767);
    CHECK(core::Clamp16(-40000) == -32768);
    CHECK(core::Clamp16(1234) == 1234);
    CHECK(core::SignExtend<11U>(0x7FFU) == -1);
    CHECK(core::SignExtend<11U>(0x400U) == -1024);
    CHECK(core::SignExtend<11U>(0x3FFU) == 1023);
}

#ifdef BOF3_PLATFORM_SDL
void TestPadKeys()
{
    using namespace psx::pad_bit;
    const auto map =
        [](std::initializer_list<SDL_Scancode> codes, host::Keymap layout = host::Keymap::Modern)
    {
        std::array<bool, SDL_SCANCODE_COUNT> keys{};
        for (const auto code : codes)
        {
            keys[static_cast<std::size_t>(code)] = true;
        }
        return host::MapKeyboard(keys, layout);
    };
    CHECK(map({SDL_SCANCODE_W, SDL_SCANCODE_LEFT}) == (up | left));
    CHECK(map({SDL_SCANCODE_UP, SDL_SCANCODE_A}) == (up | left));
    CHECK(map({SDL_SCANCODE_S, SDL_SCANCODE_D}) == (down | right));
    CHECK(map({SDL_SCANCODE_Q, SDL_SCANCODE_E}) == (l1 | r1));
    CHECK(map({SDL_SCANCODE_W, SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_RETURN},
              host::Keymap::Classic) == (r1 | square | triangle | start));
    CHECK(map({SDL_SCANCODE_LALT, SDL_SCANCODE_RETURN}) == 0U);
    CHECK(map({SDL_SCANCODE_LCTRL, SDL_SCANCODE_Q}) == 0U);
    CHECK(psx::SwapConfirmCancel(map({SDL_SCANCODE_RETURN, SDL_SCANCODE_X})) ==
          (triangle | circle));
    CHECK(psx::SwapConfirmCancel(map({SDL_SCANCODE_BACKSPACE})) == cross);
    CHECK(psx::SwapConfirmCancel(map({SDL_SCANCODE_SPACE, SDL_SCANCODE_V})) == (cross | triangle));

    SDL_Event event{};
    event.type = SDL_EVENT_KEY_DOWN;
    event.key.key = SDLK_ESCAPE;
    CHECK(!host::RequestsQuit(event));
    event.key.key = SDLK_Q;
    CHECK(!host::RequestsQuit(event));
    event.key.mod = SDL_KMOD_CTRL;
    CHECK(host::RequestsQuit(event));
    event.key.key = SDLK_F4;
    event.key.mod = SDL_KMOD_ALT;
    CHECK(host::RequestsQuit(event));
}

void TestHotAddedPadsOpenOnePerPoll()
{
    host::PadInput input;
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    const std::array ids{SDL_AttachVirtualJoystick(&desc), SDL_AttachVirtualJoystick(&desc)};
    for (const SDL_JoystickID id : ids)
    {
        SDL_Event event{};
        event.type = SDL_EVENT_GAMEPAD_ADDED;
        event.gdevice.which = id;
        input.OnEvent(event);
    }
    const auto open = [&ids]
    {
        return static_cast<int>(SDL_GetGamepadFromID(ids[0]) != nullptr) +
               static_cast<int>(SDL_GetGamepadFromID(ids[1]) != nullptr);
    };
    CHECK(open() == 0);
    (void)input.PollPort1();
    CHECK(open() == 1);
    (void)input.PollPort1();
    CHECK(open() == 2);
    for (const SDL_JoystickID id : ids)
    {
        (void)SDL_DetachVirtualJoystick(id);
    }
}
#endif

void TestVectorNormalReturnsSqAndNormalizes()
{
    VECTOR zero{0, 0, 0, 0};
    VECTOR out{1, 2, 3, 0};
    CHECK(VectorNormal(&zero, &out) == 0);
    CHECK(out.vx == 0 && out.vy == 0 && out.vz == 0);

    VECTOR axis{0x100, 0, 0, 0};
    const int32_t axis_sq = VectorNormal(&axis, &out);
    CHECK(axis_sq == 0x10000);
    CHECK(SquareRoot0(axis_sq) == 0x100);
    CHECK(out.vx == 0x1000 && out.vy == 0 && out.vz == 0);

    VECTOR diag{30, 40, 0, 0};
    const int32_t diag_sq = VectorNormal(&diag, &out);
    CHECK(diag_sq == 2500);
    CHECK(SquareRoot0(diag_sq) >= 49 && SquareRoot0(diag_sq) <= 50);
    CHECK(out.vx >= 2450 && out.vx <= 2465);
    CHECK(out.vy >= 3270 && out.vy <= 3285);
    CHECK(out.vz == 0);

    // Aliased in-place normalization matching area103_13.c:148 (VectorNormal(&from, &from)).
    VECTOR aliased{-0x300, 0x400, 0, 0};
    const int32_t aliased_sq = VectorNormal(&aliased, &aliased);
    CHECK(aliased_sq == 0x190000);
    CHECK(SquareRoot0(aliased_sq) >= 0x4FC && SquareRoot0(aliased_sq) <= 0x500);
    CHECK(aliased.vx == -2457 && aliased.vy == 3276 && aliased.vz == 0);

    VECTOR vec3d{100, 200, -300, 0};
    const int32_t vec3d_sq = VectorNormal(&vec3d, &out);
    CHECK(vec3d_sq == 140000);
    CHECK(out.vx == 1097 && out.vy == 2194 && out.vz == -3292);
}

}
}

int main(int argc, char** argv)
{
#ifdef BOF3_PLATFORM_SDL
    if (argc == 2 &&
        (std::string_view(argv[1]) == "--software" || std::string_view(argv[1]) == "--fallback"))
    {
        const host::RendererMode mode = std::string_view(argv[1]) == "--fallback"
                                            ? host::RendererMode::Auto
                                            : host::RendererMode::Software;
        classic::test::TestSoftwareVideo(mode);
        const int code = classic::test::failures == 0 ? 0 : 1;
        SDL_Quit();
        return code;
    }
#else
    (void)argc;
    (void)argv;
#endif
    classic::test::TestPadConfig();
    classic::test::TestPlainConfigAndStrictCli();
    classic::test::TestFaithfulHardwareDefaults();
    classic::test::TestDeterministicHBlankGpuModel();
    classic::test::TestSpuHardwareAccuracy();
    classic::test::TestSpuDmaTailRounding();
    classic::test::TestPsxRasterizerStandalone();
    classic::test::TestPsxScanoutBitExact();
    classic::test::TestGenericPortAndSession();
    classic::test::TestCueBomAndUnquotedFile();
#ifdef BOF3_PLATFORM_SDL
    classic::test::TestAudioRateControlAndStream();
#endif
    classic::test::TestMathAndEndianBitExact();
    classic::test::TestMemCardExplicitPathAndSerial();
#ifdef BOF3_PLATFORM_SDL
    classic::test::TestPadKeys();
    classic::test::TestHotAddedPadsOpenOnePerPoll();
#endif
    classic::test::TestMemCardFailedPersistRollsBackWrite();
    classic::test::TestMemCardTruncatedWriteFailsAndShortReadSucceeds();
    CHECK(psx::CdDrive::CyclesPerVBlank(false) == 566'204ULL);
    CHECK(psx::CdDrive::CyclesPerVBlank(true) == 680'823ULL);
    CHECK(csqrt(0) == 0);
    CHECK(csqrt(4096) == 4096);
    CHECK(csqrt(16384) == 8192);
    classic::test::TestVectorNormalReturnsSqAndNormalizes();
    const int code = classic::test::failures == 0 ? 0 : 1;
    if (code == 0)
    {
        std::printf("classic tests: all passed\n");
    }
#ifdef BOF3_PLATFORM_SDL
    SDL_Quit();
#endif
    return code;
}
