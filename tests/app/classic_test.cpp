#include "app/classic/build_info.h"
#include "app/classic/config.h"
#include "base/bits.h"
#include "base/endian.h"
#include "console/bus/arena.h"
#include "console/bus/event_sink.h"
#include "console/cdrom/cd.h"
#include "console/cdrom/disc.h"
#include "console/gpu/video.h"
#include "console/kernel/vsync.h"
#include "console/memcard.h"
#include "console/pad_bits.h"
#include "console/psyq/_backend.h"
#include "console/psyq/kernel.h"
#include "console/psyq/libetc.h"
#include "console/psyq/libgte.h"
#include "console/spu/spu.h"

#include "platform/audio/audio_out.h"
#include "platform/input/pad_input.h"
#include "platform/video/psx_raster.h"
#include "platform/video/video.h"
#include "platform/window/host.h"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_joystick.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#define CHECK(expr) ::classic::test::Check((expr), #expr, __FILE__, __LINE__)

namespace classic::test
{
namespace
{

int g_failures = 0;

void Check(bool ok, const char* expr, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, expr);
        ++g_failures;
    }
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
                     "retail_timing = yes\n"
                     "unknown_key = ignored\n",
                     cfg);
    CHECK(cfg.disc == std::filesystem::path("/games/bof3.cue"));
    CHECK(cfg.renderer == host::RendererMode::OpenGLES);
    CHECK(cfg.save_dir == std::filesystem::path("/saves/dir"));
    CHECK(cfg.card1 == std::filesystem::path("/saves/slot1.mcr"));
    CHECK(cfg.card2 == std::filesystem::path("/saves/slot2.mcr"));
    CHECK(cfg.fullscreen);
    CHECK(cfg.retail_timing);

    Config ren_cfg{};
    ParsePlainConfig("renderer = auto\n", ren_cfg);
    CHECK(ren_cfg.renderer == host::RendererMode::Auto);
    ParsePlainConfig("renderer = vulkan\n", ren_cfg);
    CHECK(ren_cfg.renderer == host::RendererMode::Vulkan);
    ParsePlainConfig("renderer = software\n", ren_cfg);
    CHECK(ren_cfg.renderer == host::RendererMode::Software);

    char arg0[] = "bof3-classic";
    char arg1[] = "/tmp/disc.cue";
    char arg2[] = "--fullscreen";
    char* argv_ok[] = {arg0, arg1, arg2};
    const Options ok = ParseOptions(3, argv_ok);
    CHECK(!ok.invalid && !ok.help && !ok.version && ok.fullscreen);
    CHECK(ok.disc == std::filesystem::path("/tmp/disc.cue"));
    char bin[] = "missing/bIn/";
    char* argv_bin[] = {arg0, bin};
    CHECK(ParseOptions(2, argv_bin).disc == bin);
    char empty[] = "";
    char* argv_empty[] = {arg0, empty};
    CHECK(ParseOptions(2, argv_empty).invalid);

    char arg_disc_flag[] = "--disc";
    char arg_disc_val[] = "/games/bof3.cue";
    char arg_f[] = "-f";
    char arg_cfg[] = "--config";
    char arg_cfg_val[] = "/etc/classic.cfg";
    char arg_save[] = "--save-dir";
    char arg_save_val[] = "/saves";
    char arg_c1[] = "--card1";
    char arg_c1_val[] = "/saves/1.mcr";
    char arg_c2[] = "--card2";
    char arg_c2_val[] = "/saves/2.mcr";
    char arg_retail[] = "--retail-timing";
    char arg_mod[] = "--game-module";
    char arg_mod_val[] = "/lib/game.so";
    char arg_trace[] = "--trace";
    char arg_trace_val[] = "/tmp/trace.log";
    char arg_gpu_dbg[] = "--gpu-debug";
    char* argv_all[] = {arg0,        arg_disc_flag, arg_disc_val, arg_f,   arg_cfg,
                        arg_cfg_val, arg_save,      arg_save_val, arg_c1,  arg_c1_val,
                        arg_c2,      arg_c2_val,    arg_retail,   arg_mod, arg_mod_val,
                        arg_trace,   arg_trace_val, arg_gpu_dbg};
    const Options all = ParseOptions(static_cast<int>(std::size(argv_all)), argv_all);
    CHECK(!all.invalid);
    CHECK(all.disc == std::filesystem::path("/games/bof3.cue"));
    CHECK(all.fullscreen);
    CHECK(all.config_path == std::filesystem::path("/etc/classic.cfg"));
    CHECK(all.save_dir == std::filesystem::path("/saves"));
    CHECK(all.card1 == std::filesystem::path("/saves/1.mcr"));
    CHECK(all.card2 == std::filesystem::path("/saves/2.mcr"));
    CHECK(all.retail_timing);
    CHECK(all.game_module == std::filesystem::path("/lib/game.so"));
    CHECK(all.trace_path == std::filesystem::path("/tmp/trace.log"));
    CHECK(all.gpu_debug);

    char arg_v[] = "-v";
    char* argv_v[] = {arg0, arg_v};
    CHECK(ParseOptions(2, argv_v).version);
    char arg_ver[] = "--version";
    char* argv_ver[] = {arg0, arg_ver};
    CHECK(ParseOptions(2, argv_ver).version);
    char arg_build[] = "--build-info";
    char* argv_build[] = {arg0, arg_build};
    CHECK(ParseOptions(2, argv_build).build_info);
    char arg_h[] = "-h";
    char* argv_h[] = {arg0, arg_h};
    CHECK(ParseOptions(2, argv_h).help);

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
    CHECK(auto_plan.steps[0] == host::RendererFallbackStep::Vulkan);
    CHECK(auto_plan.steps[1] == host::RendererFallbackStep::OpenGLES);
    CHECK(auto_plan.steps[2] == host::RendererFallbackStep::Software);
    const auto only_vk = host::ResolveRendererFallbackPlan(host::RendererMode::Vulkan);
    CHECK(only_vk.count == 1U && only_vk.steps[0] == host::RendererFallbackStep::Vulkan);
    const auto only_gles = host::ResolveRendererFallbackPlan(host::RendererMode::OpenGLES);
    CHECK(only_gles.count == 1U && only_gles.steps[0] == host::RendererFallbackStep::OpenGLES);
    const auto only_sw = host::ResolveRendererFallbackPlan(host::RendererMode::Software);
    CHECK(only_sw.count == 1U && only_sw.steps[0] == host::RendererFallbackStep::Software);

    char arg_ren_eq[] = "--renderer=opengles";
    char* argv_ren_eq[] = {arg0, arg_ren_eq};
    const Options ren_eq = ParseOptions(2, argv_ren_eq);
    CHECK(!ren_eq.invalid && ren_eq.renderer == host::RendererMode::OpenGLES);

    char arg_ren[] = "--renderer";
    char arg_ren_val[] = "software";
    char* argv_ren_sep[] = {arg0, arg_ren, arg_ren_val};
    const Options ren_sep = ParseOptions(3, argv_ren_sep);
    CHECK(!ren_sep.invalid && ren_sep.renderer == host::RendererMode::Software);

    char arg_ren_bad[] = "--renderer=invalid";
    char* argv_ren_bad[] = {arg0, arg_ren_bad};
    CHECK(ParseOptions(2, argv_ren_bad).invalid);

    char* argv_ren_missing[] = {arg0, arg_ren};
    CHECK(ParseOptions(2, argv_ren_missing).invalid);

    char arg_help[] = "--help";
    char* argv_help[] = {arg0, arg_help};
    CHECK(ParseOptions(2, argv_help).help);

    for (const char* bad_flag :
         {"--integer-scale", "--headless", "--frames", "--shot", "--vanilla"})
    {
        std::string copy(bad_flag);
        char* argv_bad[] = {arg0, copy.data()};
        CHECK(ParseOptions(2, argv_bad).invalid);
    }
}

void TestFaithfulHardwareDefaults()
{
    ApplyFaithfulDefaults(false, "Breath of Fire III (Classic)");

    const float ntsc_aspect = host::ConsoleDisplayAspect(256, 240, false);
    CHECK(std::fabs(ntsc_aspect - (128.0F / 105.0F)) < 1e-4F);

    CHECK(psx::kSpuSampleRate == 44100U);

    CHECK(psx::kMemCardSize == std::size_t{128U} * 1024U);
    CHECK(psx::kMemCardReadFrameVBlanks == 1 && psx::kMemCardWriteFrameVBlanks == 2);
    CHECK(psx::kMemCardLoadFrames == 16 && psx::kMemCardFormatFrames == 37);

    CHECK(host::TouchPointToPadBit(0.05F, 0.72F) == psx::PadBit::kLeft);
    CHECK(host::TouchPointToPadBit(0.95F, 0.72F) == psx::PadBit::kCircle);
    CHECK(host::TouchPointToPadBit(0.85F, 0.85F) == psx::PadBit::kCross);
    CHECK(host::TouchPointToPadBit(0.05F, 0.10F) == psx::PadBit::kL2);
    CHECK(host::TouchPointToPadBit(0.55F, 0.90F) == psx::PadBit::kStart);
    CHECK(host::TouchPointToPadBit(0.50F, 0.50F) == 0U);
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

    // 3. SPUSTAT bit 11 tracks capture half directly from m_capture_pos.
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
    raster.HardReset();
    const auto pixel = [&raster](std::int16_t x, std::int16_t y)
    {
        std::uint32_t pair{};
        raster.StoreImage({x, y, 1, 1}, &pair);
        return core::ReadLe16(reinterpret_cast<const std::uint8_t*>(&pair));
    };

    // Translucent quad shared diagonal must be blended exactly once.
    constexpr std::uint32_t kQuad[] = {0x2A0000F8, 0, 4, 0x40000, 0x40004};
    CHECK(raster.PushPrim(kQuad, 5) == 5);
    CHECK(pixel(0, 0) == 15 && pixel(2, 2) == 15 && pixel(3, 3) == 15);
    CHECK(pixel(4, 4) == 0);

    // Textured sprite + mask bit set/check.
    raster.ClearImage({64, 0, 1, 1}, 8, 0, 0);
    raster.ClearImage({1, 8, 1, 1}, 0, 248, 0);
    raster.SetTexpageMode({.tex_x = 1});
    raster.SetMask(1, 0);
    constexpr std::uint32_t kSprite[] = {0x6D000000, 0x100010, 0x02000000};
    CHECK(raster.PushPrim(kSprite, 3) == 3);
    CHECK(pixel(16, 16) == 0x83E0);
    raster.SetMask(0, 1);
    constexpr std::uint32_t kPoint[] = {0x68FF0000, 0x100010};
    CHECK(raster.PushPrim(kPoint, 2) == 2);
    CHECK(pixel(16, 16) == 0x83E0);

    // MoveImage + clipping/offset.
    raster.Reset();
    raster.MoveImage({16, 16, 1, 1}, 17, 16);
    CHECK(pixel(17, 16) == 0x83E0);
    raster.SetAreaEnd(3, 3);
    raster.SetOffset(16, 16);
    CHECK(raster.PushPrim(kQuad, 5) == 5);
    CHECK(pixel(16, 16) == 0x83E0);
    CHECK(raster.PushPrim(kQuad, 3) == 3);

    // 15-bit and 24-bit scanout without SDL.
    raster.DisplayArea(0U, 0U);
    raster.SetDisplayMode({.horizontal_resolution = 1});
    raster.DisplayEnable(true);
    const psx::FrameInfo info15 = raster.GetFrameInfo();
    CHECK(info15.display_w == 320 && info15.display_h == 240 && !info15.color_24bit);
    std::vector<std::uint32_t> xrgb(static_cast<std::size_t>(info15.display_w) *
                                        static_cast<std::size_t>(info15.display_h),
                                    0U);
    const int pitch = info15.display_w * static_cast<int>(sizeof(std::uint32_t));
    raster.ScanoutXrgb8888(xrgb.data(), pitch);
    CHECK(xrgb[0] != 0U);
    CHECK(xrgb[(16U * static_cast<std::size_t>(info15.display_w)) + 16U] != 0U);

    raster.SetDisplayMode({.horizontal_resolution = 1, .rgb24 = 1});
    const psx::FrameInfo info24 = raster.GetFrameInfo();
    CHECK(info24.color_24bit);
    std::fill(xrgb.begin(), xrgb.end(), 0U);
    raster.ScanoutXrgb8888(xrgb.data(), pitch);
    CHECK(xrgb[0] != 0U);
}

void TestSoftwareVideo()
{
    host::SetRendererPreference(host::RendererMode::Software);
    const bool ready = host::InitHostPlatform();
    CHECK(ready);
    if (!ready)
    {
        std::fprintf(stderr, "%s\n", std::string(host::LastHostInitError()).c_str());
        host::ClearRendererPreference();
        host::ShutdownHostPlatform();
        return;
    }
    CHECK(host::ActiveRendererName() == "software");
    auto& video = host::HostVideo();
    CHECK(video.RendererName() == "software");
    CHECK(psx::ActiveVideo() == &video);
    CHECK(!video.NeedsQuit());
    video.HardReset();
    const auto pixel = [&video](std::int16_t x, std::int16_t y)
    {
        std::uint32_t pair{};
        video.StoreImage({x, y, 1, 1}, &pair);
        return core::ReadLe16(reinterpret_cast<const std::uint8_t*>(&pair));
    };

    // The translucent quad's shared diagonal must be blended exactly once.
    constexpr std::uint32_t kQuad[] = {0x2A0000F8, 0, 4, 0x40000, 0x40004};
    CHECK(video.PushPrim(kQuad, 5) == 5);
    CHECK(pixel(0, 0) == 15 && pixel(2, 2) == 15 && pixel(3, 3) == 15);
    CHECK(pixel(4, 4) == 0);

    video.ClearImage({64, 0, 1, 1}, 8, 0, 0);
    video.ClearImage({1, 8, 1, 1}, 0, 248, 0);
    video.SetTexpageMode({.tex_x = 1});
    video.SetMask(1, 0);
    constexpr std::uint32_t kSprite[] = {0x6D000000, 0x100010, 0x02000000};
    CHECK(video.PushPrim(kSprite, 3) == 3);
    CHECK(pixel(16, 16) == 0x83E0);
    video.SetMask(0, 1);
    constexpr std::uint32_t kPoint[] = {0x68FF0000, 0x100010};
    CHECK(video.PushPrim(kPoint, 2) == 2);
    CHECK(pixel(16, 16) == 0x83E0);

    video.Reset();
    video.MoveImage({16, 16, 1, 1}, 17, 16);
    CHECK(pixel(17, 16) == 0x83E0);
    video.SetAreaEnd(3, 3);
    video.SetOffset(16, 16);
    CHECK(video.PushPrim(kQuad, 5) == 5);
    CHECK(pixel(16, 16) == 0x83E0);
    CHECK(video.PushPrim(kQuad, 3) == 3);

    video.SetDisplayMode({.horizontal_resolution = 1});
    video.DisplayEnable(true);
    video.Present(true);
    video.SetDisplayMode({.horizontal_resolution = 1, .rgb24 = 1});
    video.Present(true);
    CHECK(!video.NeedsQuit());
    CHECK(!host::QuitRequested());
    host::ClearRendererPreference();
    host::ShutdownHostPlatform();
    CHECK(host::ActiveRendererName().empty());
    CHECK(psx::ActiveVideo() == nullptr);
}

void TestMemCardExplicitPathAndSerial()
{
    psx::CDiskCardStore store("/tmp/bof3-default-saves");
    const auto custom = std::filesystem::absolute("custom/cardA.mcr");
    store.SetCardPath(0, custom);
    store.SetCardPath(1, "rel_cardB.mcr");
    CHECK(store.CardPath(0) == custom);
    CHECK(store.CardPath(1) == std::filesystem::path("/tmp/bof3-default-saves/rel_cardB.mcr"));

    CHECK(psx::SerialInSystemCnf("BOOT = cdrom:\\SLUS_004.22;1\r\nTCB = 4\r\n") == "SLUS-00422");
    CHECK(psx::SerialInSystemCnf("BOOT = cdrom:\\SCES_012.34;1") == "SCES-01234");
    CHECK(!psx::SerialInSystemCnf("BOOT = cdrom:\\GAME.EXE;1").has_value());
}

class CFailingCardStore final : public psx::ICardStore
{
public:
    psx::CardReadStatus Read(int, std::vector<std::uint8_t>&) override
    {
        return psx::CardReadStatus::Missing;
    }

    bool Write(int port, std::span<const std::uint8_t> data) override
    {
        if (fail)
        {
            return false;
        }
        saved[static_cast<std::size_t>(port)].assign(data.begin(), data.end());
        return true;
    }

    bool fail = false;
    std::array<std::vector<std::uint8_t>, psx::kMemCardPortCount> saved{};
};

class CCardEvents final : public psx::IEventSink
{
public:
    void Raise(std::uint32_t desc, std::uint32_t spec) override { events.emplace_back(desc, spec); }

    std::vector<std::pair<std::uint32_t, std::uint32_t>> events;
};

constexpr int kCardCreateOneBlock = (1 << 16) | 0x0200;
constexpr int kCardWrite = 0x0002;
constexpr int kCardAsync = 0x8000;

void TestMemCardFailedPersistRollsBackWrite()
{
    CFailingCardStore store;
    CCardEvents sink;
    auto cards = std::make_unique<psx::MemoryCards>();
    cards->SetStore(&store);
    cards->SetEventSink(&sink);
    const int fd = cards->Open("bu00:BASLUS-00422FAIL", kCardCreateOneBlock | kCardAsync);
    CHECK(fd >= 0);
    const std::vector<std::uint8_t> before = store.saved[0];
    const std::vector<char> save(psx::kMemCardFrameSize * 2, 0x5A);

    store.fail = true;
    CHECK(cards->Write(fd, save.data(), save.size()) == -1);
    CHECK(sink.events == std::vector{std::pair(static_cast<std::uint32_t>(SwCARD),
                                               static_cast<std::uint32_t>(EvSpERROR))});
    CHECK(std::ranges::equal(cards->Data(0), before));
    store.fail = false;
    CHECK(cards->Close(fd) == 0);
    CHECK(store.saved[0] == before);

    const int retry = cards->Open("bu00:BASLUS-00422FAIL", kCardWrite);
    CHECK(cards->Write(retry, save.data(), save.size()) == static_cast<std::int32_t>(save.size()));
    CHECK(cards->Close(retry) == 0);
    CHECK(std::ranges::equal(store.saved[0], cards->Data(0)));
    cards->SetStore(nullptr);
}

void TestMemCardTruncatedWriteFailsAndShortReadSucceeds()
{
    auto cards = std::make_unique<psx::MemoryCards>();
    const int fd = cards->Open("bu00:BASLUS-00422TAIL", kCardCreateOneBlock);
    CHECK(fd >= 0);
    const std::vector<std::uint8_t> before(cards->Data(0).begin(), cards->Data(0).end());
    std::vector<char> tail(psx::kMemCardFrameSize * 2, 0x33);
    const auto last_frame =
        static_cast<std::uint32_t>(psx::kMemCardBlockSize - psx::kMemCardFrameSize);

    CHECK(cards->Lseek(fd, last_frame, SEEK_SET) == last_frame);
    CHECK(cards->Write(fd, tail.data(), tail.size()) == -1);
    CHECK(std::ranges::equal(cards->Data(0), before));
    CHECK(cards->Lseek(fd, 0, SEEK_CUR) == last_frame);
    CHECK(cards->Read(fd, tail.data(), tail.size()) ==
          static_cast<std::int32_t>(psx::kMemCardFrameSize));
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
        area_work[psx::kSectorSize + i] = v;
        stack_src[i] = v;
    }

    std::array<std::uint8_t, 160> zeros{};
    std::array<std::uint8_t, 160> out{};

    PsxBackend_SpuMemWrite(0x2000U, zeros.data(), static_cast<unsigned int>(zeros.size()));
    PsxBackend_SpuDmaWrite(0x2000U, area_work.data() + psx::kSectorSize, 70U);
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

void TestAudioRateControlAndStream()
{
    CHECK(host::ComputeAudioRateRatio(40.0F, 40.0F) == 1.0F);
    CHECK(host::ComputeAudioRateRatio(10.0F, 40.0F) < 1.0F);
    CHECK(host::ComputeAudioRateRatio(70.0F, 40.0F) > 1.0F);
    CHECK(host::ComputeAudioRateRatio(0.0F, 40.0F) >= 0.995F);
    CHECK(host::ComputeAudioRateRatio(1000.0F, 40.0F) <= 1.005F);
    CHECK(host::ComputeAudioRateRatio(40.0F, 0.0F) == 1.0F);

    SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
    host::AudioOut audio;
    if (audio.Open())
    {
        std::vector<std::int16_t> samples(735U * 2U, 1000);
        audio.PushVBlank(samples, 1U);
        const psx::AudioStats after_1x = audio.Stats();
        CHECK(after_1x.device_sample_rate == psx::kSpuSampleRate);
        CHECK(after_1x.ring_fill_ms > 0.0F);
        CHECK(after_1x.drc_ratio >= 0.995F && after_1x.drc_ratio <= 1.005F);

        audio.PushVBlank(samples, 8U);
        const psx::AudioStats after_8x = audio.Stats();
        CHECK(after_8x.ring_fill_ms == after_1x.ring_fill_ms);

        audio.Close();
    }
}

void TestMathAndEndianBitExact()
{
    constexpr std::array<std::uint8_t, 8> kBytes = {0x78U, 0x56U, 0x34U, 0x12U,
                                                    0xEFU, 0xCDU, 0xABU, 0x90U};
    static_assert(core::ReadLe16(kBytes.data()) == 0x5678U);
    static_assert(core::ReadLe32(kBytes.data()) == 0x12345678U);
    static_assert(core::ReadLe64(kBytes.data()) == 0x90ABCDEF12345678ULL);
    static_assert(core::ReadBe16(kBytes.data()) == 0x7856U);
    static_assert(core::ReadBe32(kBytes.data()) == 0x78563412U);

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

void TestHotAddedPadsOpenOnePerPoll()
{
    host::DefaultPadHost input;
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

}
}

int main(int argc, char** argv)
{
    if (argc == 2 && std::string_view(argv[1]) == "--software")
    {
        classic::test::TestSoftwareVideo();
        const int code = classic::test::g_failures == 0 ? 0 : 1;
        SDL_Quit();
        return code;
    }
    classic::test::TestPlainConfigAndStrictCli();
    classic::test::TestFaithfulHardwareDefaults();
    classic::test::TestDeterministicHBlankGpuModel();
    classic::test::TestSpuHardwareAccuracy();
    classic::test::TestSpuDmaTailRounding();
    classic::test::TestPsxRasterizerStandalone();
    classic::test::TestAudioRateControlAndStream();
    classic::test::TestMathAndEndianBitExact();
    classic::test::TestMemCardExplicitPathAndSerial();
    classic::test::TestHotAddedPadsOpenOnePerPoll();
    classic::test::TestMemCardFailedPersistRollsBackWrite();
    classic::test::TestMemCardTruncatedWriteFailsAndShortReadSucceeds();
    CHECK(psx::CdDrive::CyclesPerVBlank(false) == 566'204ULL);
    CHECK(psx::CdDrive::CyclesPerVBlank(true) == 680'823ULL);
    CHECK(csqrt(0) == 0);
    CHECK(csqrt(4096) == 4096);
    CHECK(csqrt(16384) == 8192);
    const int code = classic::test::g_failures == 0 ? 0 : 1;
    if (code == 0)
    {
        std::printf("classic tests: all passed\n");
    }
    SDL_Quit();
    return code;
}
