#include "app/classic/build_info.h"
#include "app/classic/config.h"
#include "base/bits.h"
#include "base/clock.h"
#include "base/endian.h"
#include "base/hash.h"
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
#include "console/spu/resampler.h"
#include "console/spu/spu.h"

#include "platform/audio/audio_out.h"
#include "platform/input/pad_input.h"
#include "platform/video/video.h"
#include "platform/window/host.h"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_joystick.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <numbers>
#include <span>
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
                     "card1 = '/saves/slot1.mcr'\n"
                     "card2 = /saves/slot2.mcr\n"
                     "fullscreen = true\n"
                     "integer_scale = yes\n"
                     "unknown_key = ignored\n",
                     cfg);
    CHECK(cfg.disc == std::filesystem::path("/games/bof3.cue"));
    CHECK(cfg.card1 == std::filesystem::path("/saves/slot1.mcr"));
    CHECK(cfg.card2 == std::filesystem::path("/saves/slot2.mcr"));
    CHECK(cfg.fullscreen);

    Config audio_cfg{};
    ParsePlainConfig("fast_forward_audio = pitch_shift\n", audio_cfg);
    CHECK(audio_cfg.fast_forward_audio == 1);
    ParsePlainConfig("fast_forward_audio = mute\n", audio_cfg);
    CHECK(audio_cfg.fast_forward_audio == 2);
    ParsePlainConfig("fast_forward_audio = time_stretch\n", audio_cfg);
    CHECK(audio_cfg.fast_forward_audio == 0);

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

    char arg_ver[] = "--version";
    char* argv_ver[] = {arg0, arg_ver};
    CHECK(ParseOptions(2, argv_ver).version);
    char arg_build[] = "--build-info";
    char* argv_build[] = {arg0, arg_build};
    CHECK(ParseOptions(2, argv_build).build_info);
    const BuildInfo& build = GetBuildInfo();
    CHECK(VersionText().starts_with("bof3-classic "));
    CHECK(VersionText().find(build.git_commit) != std::string::npos);
    CHECK(VersionText().find(build.build_type) != std::string::npos);
    CHECK(BuildInfoText().find(build.git_commit_full) != std::string::npos);
    CHECK(BuildInfoText().find(build.compiler) != std::string::npos);
    CHECK(BuildInfoText().find(build.target) != std::string::npos);
    CHECK(HelpText("bof3-classic").find("--build-info") != std::string::npos);
    CHECK(HelpText("bof3-classic").find("--renderer") != std::string::npos);
    CHECK(HelpText("bof3-classic").find("vulkan") != std::string::npos);
    CHECK(HelpText("bof3-classic").find("software") != std::string::npos);
    CHECK(HelpText("bof3-classic").find("opengles") == std::string::npos);

    host::RendererMode parsed_mode = host::RendererMode::Auto;
    CHECK(host::ParseRendererMode("auto", parsed_mode) && parsed_mode == host::RendererMode::Auto);
    CHECK(host::ParseRendererMode("Vulkan", parsed_mode) &&
          parsed_mode == host::RendererMode::Vulkan);
    CHECK(!host::ParseRendererMode("opengles", parsed_mode));
    CHECK(!host::ParseRendererMode("gles", parsed_mode));
    CHECK(!host::ParseRendererMode("OpenGL", parsed_mode));
    CHECK(host::ParseRendererMode("software", parsed_mode) &&
          parsed_mode == host::RendererMode::Software);
    CHECK(!host::ParseRendererMode("bogus", parsed_mode));
    CHECK(!host::ParseRendererMode("", parsed_mode));

    const auto desktop_auto = host::ResolveRendererFallbackPlan(host::RendererMode::Auto, false);
    CHECK(desktop_auto.count == 2U);
    CHECK(desktop_auto.steps[0] == host::RendererFallbackStep::Vulkan);
    CHECK(desktop_auto.steps[1] == host::RendererFallbackStep::Software);
    const auto mobile_auto = host::ResolveRendererFallbackPlan(host::RendererMode::Auto, true);
    CHECK(mobile_auto.count == 3U);
    CHECK(mobile_auto.steps[0] == host::RendererFallbackStep::Vulkan);
    CHECK(mobile_auto.steps[1] == host::RendererFallbackStep::HardwareGles);
    CHECK(mobile_auto.steps[2] == host::RendererFallbackStep::Software);
    const auto only_vk = host::ResolveRendererFallbackPlan(host::RendererMode::Vulkan, true);
    CHECK(only_vk.count == 1U && only_vk.steps[0] == host::RendererFallbackStep::Vulkan);
    const auto only_sw = host::ResolveRendererFallbackPlan(host::RendererMode::Software, true);
    CHECK(only_sw.count == 1U && only_sw.steps[0] == host::RendererFallbackStep::Software);

    char arg_ren_eq[] = "--renderer=vulkan";
    char* argv_ren_eq[] = {arg0, arg_ren_eq};
    const Options ren_eq = ParseOptions(2, argv_ren_eq);
    CHECK(!ren_eq.invalid && ren_eq.renderer == host::RendererMode::Vulkan);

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
         {"--integer-scale", "--headless", "--frames", "--shot", "--config", "--vanilla", "--disc"})
    {
        std::string copy(bad_flag);
        char* argv_bad[] = {arg0, copy.data()};
        CHECK(ParseOptions(2, argv_bad).invalid);
    }
}

void TestFaithfulHardwareDefaults()
{
    ApplyFaithfulDefaults(false, "Breath of Fire III (Classic)");
    CHECK(!host::IsDriverVsyncActive());
    CHECK(!psx::IsFastCdLoadEnabled());

    const float ntsc_aspect = host::ConsoleDisplayAspect(256, 240, false);
    CHECK(std::fabs(ntsc_aspect - (128.0F / 105.0F)) < 1e-4F);

    const core::TickRate ntsc = core::TickRateFor(core::VideoStandard::Ntsc);
    CHECK(ntsc.num == 29913 && ntsc.den == 500);

    CHECK(psx::kSpuSampleRate == 44100U);
    host::AudioOut audio;
    CHECK(!audio.IsLowPassEnabled());
    CHECK(!audio.IsOutputMuted());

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

    psx::ConsumeOneVBlank();
    psx::NoteGpuCycles(750'000U);
    std::vector<std::uint8_t> snap;
    CHECK(psx::CaptureVSyncSnapshot(snap));
    psx::ConsumeOneVBlank();
    CHECK(psx::RestoreVSyncSnapshot(snap));
    CHECK(VSync(1) >= 0xF1);
}

void TestSpuHardwareAccuracy()
{
    auto spu_ptr = std::make_unique<psx::Spu>();
    psx::Spu& spu = *spu_ptr;
    spu.Init();

    // 1. Noise LFSR runs continuously at 44.1 kHz even with no noise voices active.
    spu.WriteReg(0x1AAU, 0xC000U | (15U << 10U)); // SPU enable, unmute, max noise shift
    std::array<std::int16_t, 64> pcm{};
    spu.PullSamples(pcm.data(), 32, nullptr);
    std::vector<std::uint8_t> s1(psx::Spu::SnapshotSize());
    CHECK(spu.CaptureSnapshot(s1.data(), s1.size()));
    spu.PullSamples(pcm.data(), 32, nullptr);
    std::vector<std::uint8_t> s2(psx::Spu::SnapshotSize());
    CHECK(spu.CaptureSnapshot(s2.data(), s2.size()));
    CHECK(s1 != s2);

    // 2. Volume sweep: negative phase increase uses (-8 + bits) and reads back at 0x200..0x25E.
    spu.Reset(false);
    spu.Init();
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
    CHECK(&video != &host::DefaultVideo());
    CHECK(psx::ActiveVideo() == &video);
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

    const std::array<std::uint8_t, 4> le_bytes = {0x34U, 0x12U, 0xFEU, 0xCAU};
    std::array<std::uint16_t, 2> words{};
    core::CopyLe16ToNative(le_bytes, words);
    CHECK(words[0] == 0x1234U && words[1] == 0xCAFEU);
    CHECK(core::Fnv1a64Le16(std::span<const std::uint16_t>(words)) == core::Fnv1a64(le_bytes));
    const std::array<std::int16_t, 2> s16_words = {static_cast<std::int16_t>(0x1234),
                                                   static_cast<std::int16_t>(0xCAFE)};
    CHECK(core::Fnv1a64Le16(std::span<const std::int16_t>(s16_words)) == core::Fnv1a64(le_bytes));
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

void TestResamplerDrcCallbackFreeze()
{
    constexpr std::uint32_t kRate = 48000U;
    constexpr std::uint32_t kSubChunk = 256U;
    constexpr std::array<std::uint32_t, 3> kPeriods{256U, 1024U, 2048U};
    std::vector<std::int16_t> in(4096U * 2U, 12000);
    std::vector<std::int16_t> out(kSubChunk * 2U, 0);

    for (const std::uint32_t period : kPeriods)
    {
        psx::AudioRingResampler resampler;
        resampler.Configure(kRate, period);
        const std::uint32_t prefill = resampler.TargetFillFrames();
        for (std::uint32_t pushed = 0U; pushed < prefill;)
        {
            const std::uint32_t n = std::min<std::uint32_t>(2048U, prefill - pushed);
            CHECK(resampler.Push(in.data(), n) == n);
            pushed += n;
        }
        // Latch the callback step once and verify it stays frozen across chunk pulls.
        resampler.ReserveCallbackFrames(period);
        resampler.Pull(out.data(), kSubChunk, false, 1.0F);
        const float latched_ratio = resampler.Stats().drc_ratio;
        CHECK(std::fabs(latched_ratio - 1.0F) <= 0.005F);
        CHECK(resampler.Stats().underruns == 0U);
        for (std::uint32_t done = kSubChunk; done < period; done += kSubChunk)
        {
            resampler.Pull(out.data(), std::min(kSubChunk, period - done), false, 1.0F);
            CHECK(resampler.Stats().drc_ratio == latched_ratio);
            CHECK(resampler.Stats().underruns == 0U);
        }
    }
}

void TestResamplerUnderrunFadeOutAndRecovery()
{
    constexpr std::uint32_t kRate = 44100U;
    constexpr std::uint32_t kPeriod = 512U;
    constexpr std::int16_t kAmplitude = 16000;
    constexpr int kMaxAllowedStep = 600;
    psx::AudioRingResampler resampler;
    resampler.Configure(kRate, kPeriod);

    const std::uint32_t prefill = resampler.TargetFillFrames();
    std::vector<std::int16_t> tone(static_cast<std::size_t>(prefill) * 2U, kAmplitude);
    CHECK(resampler.Push(tone.data(), prefill) == prefill);

    // Pull past the initial 64-frame fade-in so output reaches steady full amplitude.
    std::vector<std::int16_t> out(static_cast<std::size_t>(kPeriod) * 2U, 0);
    resampler.ReserveCallbackFrames(kPeriod);
    resampler.Pull(out.data(), kPeriod, false, 1.0F);
    CHECK(resampler.Stats().underruns == 0U);
    CHECK(std::abs(out[(static_cast<std::size_t>(kPeriod) - 1U) * 2U] - kAmplitude) <= 16);

    // Drain the ring without pushing to trigger an underrun and verify smooth fade-out.
    std::vector<std::int16_t> drain(static_cast<std::size_t>(prefill + kPeriod) * 2U, 0);
    std::int16_t prev_sample = out[(static_cast<std::size_t>(kPeriod) - 1U) * 2U];
    std::uint32_t offset = 0U;
    while (offset < prefill + kPeriod)
    {
        const std::uint32_t chunk = std::min(kPeriod, (prefill + kPeriod) - offset);
        resampler.ReserveCallbackFrames(chunk);
        resampler.Pull(drain.data() + (static_cast<std::size_t>(offset) * 2U), chunk, false, 1.0F);
        offset += chunk;
    }
    CHECK(resampler.Stats().underruns == 1U);
    for (std::uint32_t i = 0U; i < prefill + kPeriod; ++i)
    {
        const std::int16_t cur = drain[static_cast<std::size_t>(i) * 2U];
        CHECK(std::abs(static_cast<int>(cur) - static_cast<int>(prev_sample)) <= kMaxAllowedStep);
        prev_sample = cur;
    }
    // Tail of underrun must be silent.
    CHECK(drain[(static_cast<std::size_t>(prefill + kPeriod) - 1U) * 2U] == 0);

    // Refill above threshold and verify click-free fade-in recovery.
    CHECK(resampler.Push(tone.data(), prefill) == prefill);
    resampler.ReserveCallbackFrames(kPeriod);
    resampler.Pull(out.data(), kPeriod, false, 1.0F);
    CHECK(out[0] > 0 && out[0] < kAmplitude / 4);
    prev_sample = 0;
    for (std::uint32_t i = 0U; i < kPeriod; ++i)
    {
        const std::int16_t cur = out[static_cast<std::size_t>(i) * 2U];
        CHECK(std::abs(static_cast<int>(cur) - static_cast<int>(prev_sample)) <= kMaxAllowedStep);
        prev_sample = cur;
    }
    CHECK(std::abs(out[(static_cast<std::size_t>(kPeriod) - 1U) * 2U] - kAmplitude) <= 16);
}

void TestResamplerOverrunDropsOldestAndBoundsLatency()
{
    constexpr std::uint32_t kRate = 44100U;
    constexpr std::uint32_t kPeriod = 512U;
    constexpr std::int16_t kOldSample = 2000;
    constexpr std::int16_t kNewSample = 20000;
    psx::AudioRingResampler resampler;
    resampler.Configure(kRate, kPeriod);

    const std::uint32_t target = resampler.TargetFillFrames();
    const std::uint32_t high_water = resampler.HighWaterFrames();
    std::vector<std::int16_t> old_buf(static_cast<std::size_t>(high_water) * 2U, kOldSample);
    std::vector<std::int16_t> new_buf(static_cast<std::size_t>(target) * 2U, kNewSample);
    CHECK(resampler.Push(old_buf.data(), high_water) == high_water);
    CHECK(resampler.Push(new_buf.data(), target) == target);
    CHECK(resampler.FillFrames() > high_water);

    std::vector<std::int16_t> out(static_cast<std::size_t>(kPeriod) * 2U, 0);
    resampler.ReserveCallbackFrames(kPeriod);
    resampler.Pull(out.data(), kPeriod, false, 1.0F);

    CHECK(resampler.Stats().overflows >= 1U);
    CHECK(resampler.FillFrames() <= target);
    // After dropping oldest frames and completing the 64-frame crossfade, output is the new tone.
    CHECK(std::abs(out[(static_cast<std::size_t>(kPeriod) - 1U) * 2U] - kNewSample) <= 16);
}

void TestResamplerDrcDriftConvergenceAndSmoothing()
{
    constexpr std::uint32_t kRate = 48000U;
    constexpr std::uint32_t kPeriod = 512U;
    constexpr float kMaxSlewPerCallback = 0.00005F;
    std::vector<std::int16_t> in(2048U * 2U, 8000);
    std::vector<std::int16_t> out(static_cast<std::size_t>(kPeriod) * 2U, 0);

    for (const double drift : {1.0001, 0.9999, 1.0025, 0.9975})
    {
        psx::AudioRingResampler resampler;
        resampler.Configure(kRate, kPeriod);
        const std::uint32_t target = resampler.TargetFillFrames();
        CHECK(resampler.Push(in.data(), target) == target);

        const double nominal_push =
            (static_cast<double>(kPeriod) * psx::AudioRingResampler::kSourceRate) / kRate;
        const int callbacks = std::fabs(drift - 1.0) > 0.001 ? 800 : 300;
        double push_accum = 0.0;
        float prev_ratio = 1.0F;
        for (int cb = 0; cb < callbacks; ++cb)
        {
            resampler.ReserveCallbackFrames(kPeriod);
            resampler.Pull(out.data(), kPeriod, false, 1.0F);
            const float ratio = resampler.Stats().drc_ratio;
            CHECK(std::fabs(ratio - prev_ratio) <= kMaxSlewPerCallback);
            CHECK(ratio >= 0.994F && ratio <= 1.006F);
            prev_ratio = ratio;

            push_accum += nominal_push * drift;
            const auto to_push = static_cast<std::uint32_t>(push_accum);
            push_accum -= static_cast<double>(to_push);
            CHECK(resampler.Push(in.data(), to_push) == to_push);
        }
        CHECK(resampler.Stats().underruns == 0U);
        CHECK(resampler.Stats().overflows == 0U);
        if (drift > 1.001)
        {
            CHECK(resampler.Stats().drc_ratio > 1.0005F);
        }
        else if (drift < 0.999)
        {
            CHECK(resampler.Stats().drc_ratio < 0.9995F);
        }
    }
}

void TestResamplerFlushAndReconfigureReset()
{
    constexpr std::uint32_t kRate = 44100U;
    constexpr std::uint32_t kPeriod = 512U;
    psx::AudioRingResampler resampler;
    resampler.Configure(kRate, kPeriod);
    const std::uint32_t target = resampler.TargetFillFrames();
    std::vector<std::int16_t> tone(static_cast<std::size_t>(target) * 2U, 10000);
    std::vector<std::int16_t> out(static_cast<std::size_t>(kPeriod) * 2U, 0);

    CHECK(resampler.Push(tone.data(), target) == target);
    resampler.Flush();
    // Reconfigure before any Pull consumes the flush epoch: stale flush must not drop fresh audio.
    resampler.Configure(kRate, kPeriod);
    CHECK(resampler.Push(tone.data(), target) == target);
    resampler.ReserveCallbackFrames(kPeriod);
    resampler.Pull(out.data(), kPeriod, false, 1.0F);
    CHECK(resampler.Stats().underruns == 0U);
    CHECK(std::abs(out[(static_cast<std::size_t>(kPeriod) - 1U) * 2U] - 10000) <= 16);
    CHECK(resampler.Push(nullptr, 64U) == 0U);
    CHECK(resampler.PushDecimated(nullptr, 64U, 2U) == 0U);
}

struct ResamplerTone
{
    double snr_db = 0.0;
    double gain = 0.0;
};

ResamplerTone MeasureResamplerTone(std::uint32_t rate, double freq)
{
    psx::AudioRingResampler r;
    r.Configure(rate, 512U);
    std::uint64_t src = 0U;
    std::vector<std::int16_t> in(4096U * 2U);
    auto push = [&](std::uint32_t n)
    {
        for (std::uint32_t i = 0U; i < n; ++i)
        {
            const double v = 12000.0 * std::sin(2.0 * std::numbers::pi * freq *
                                                (static_cast<double>(src + i) / 44100.0));
            in[static_cast<std::size_t>(i) * 2U] = static_cast<std::int16_t>(std::llround(v));
            in[(static_cast<std::size_t>(i) * 2U) + 1U] = in[static_cast<std::size_t>(i) * 2U];
        }
        CHECK(r.Push(in.data(), n) == n);
        src += n;
    };
    push(r.TargetFillFrames());
    std::vector<float> out(512U * 2U, 0.0F);
    std::vector<double> captured;
    captured.reserve(4096U * 2U);
    double acc = 0.0;
    while (captured.size() < 4096U * 2U)
    {
        r.ReserveCallbackFrames(512U);
        r.PullFloat(out.data(), 512U, false, 1.0F);
        for (std::size_t i = 0U; i < 512U * 2U; ++i)
        {
            captured.push_back(static_cast<double>(out[i]) * 32768.0);
        }
        acc += (44100.0 / static_cast<double>(rate)) * 512.0;
        const auto n = static_cast<std::uint32_t>(acc);
        acc -= static_cast<double>(n);
        push(n);
    }
    constexpr std::size_t kSkip = 256U;
    constexpr std::size_t kWindow = 2048U;
    double sum_s = 0.0;
    double sum_c = 0.0;
    double sum_ss = 0.0;
    double sum_cc = 0.0;
    double sum_sc = 0.0;
    for (std::size_t i = 0U; i < kWindow; ++i)
    {
        const double angle = 2.0 * std::numbers::pi * freq * static_cast<double>(kSkip + i) /
                             static_cast<double>(rate);
        const double s = std::sin(angle);
        const double c = std::cos(angle);
        const double y = captured[((kSkip + i) * 2U)];
        sum_s += y * s;
        sum_c += y * c;
        sum_ss += s * s;
        sum_cc += c * c;
        sum_sc += s * c;
    }
    const double det = std::max(1e-12, (sum_ss * sum_cc) - (sum_sc * sum_sc));
    const double a = ((sum_s * sum_cc) - (sum_c * sum_sc)) / det;
    const double b = ((sum_c * sum_ss) - (sum_s * sum_sc)) / det;
    double sig = 0.0;
    double err = 0.0;
    for (std::size_t i = 0U; i < kWindow; ++i)
    {
        const double angle = 2.0 * std::numbers::pi * freq * static_cast<double>(kSkip + i) /
                             static_cast<double>(rate);
        const double fit = (a * std::sin(angle)) + (b * std::cos(angle));
        const double y = captured[((kSkip + i) * 2U)];
        sig += fit * fit;
        err += (y - fit) * (y - fit);
    }
    return {.snr_db = 10.0 * std::log10(sig / std::max(err, 1e-9)),
            .gain = std::hypot(a, b) / 12000.0};
}

void TestResamplerSincQuality()
{
    for (const double freq : {1000.0, 8000.0, 16000.0})
    {
        const ResamplerTone tone = MeasureResamplerTone(48000U, freq);
        CHECK(tone.snr_db > 70.0);
        CHECK(std::fabs(tone.gain - 1.0) < 0.01);
    }
}

void TestResamplerSteadyStartupNoPitchGlide()
{
    constexpr std::array kPeriods{512U, 2048U};
    const std::array<double, 2> hz = {
        static_cast<double>(psx::kPalRateNum) / static_cast<double>(psx::kPalRateDen),
        static_cast<double>(psx::kNtscRateNum) / static_cast<double>(psx::kNtscRateDen)};
    std::vector<std::int16_t> in(2048U * 2U, 12000);
    std::vector<std::int16_t> out(2048U * 2U, 0);
    for (const std::uint32_t period : kPeriods)
    {
        for (const double rate_hz : hz)
        {
            psx::AudioRingResampler r;
            r.Configure(48000U, period);
            double t = 0.0;
            double next_tick = 0.0;
            double next_pull = static_cast<double>(period) / 48000.0;
            double remaining = 0.0;
            double max_skew = 0.0;
            while (t < 2.5)
            {
                if (next_tick <= next_pull)
                {
                    t = next_tick;
                    remaining += 44100.0 / rate_hz;
                    const auto frames = static_cast<std::uint32_t>(remaining);
                    remaining -= static_cast<double>(frames);
                    CHECK(r.Push(in.data(), frames) == frames);
                    next_tick += 1.0 / rate_hz;
                }
                else
                {
                    t = next_pull;
                    r.ReserveCallbackFrames(period);
                    r.Pull(out.data(), period, false, 1.0F);
                    max_skew = std::max(max_skew,
                                        std::fabs(static_cast<double>(r.Stats().drc_ratio) - 1.0));
                    next_pull += static_cast<double>(period) / 48000.0;
                }
            }
            const psx::ResamplerStats st = r.Stats();
            CHECK(st.underruns == 0U);
            CHECK(st.overflows == 0U);
            CHECK(max_skew <= 0.0005);
            CHECK(st.target_fill_ms > 20.0F);
        }
    }
}

void TestResamplerFastForwardDecimator()
{
    constexpr std::uint32_t kPeriod = 512U;
    constexpr std::array kSpeeds{2U, 4U, 16U, 32U};
    constexpr double kPal =
        static_cast<double>(psx::kPalRateNum) / static_cast<double>(psx::kPalRateDen);
    std::vector<std::int16_t> in(2048U * 2U, 12000);
    std::vector<std::int16_t> out(kPeriod * 2U, 0);

    for (const unsigned speed : kSpeeds)
    {
        psx::AudioRingResampler r;
        r.Configure(48000U, kPeriod);
        double t = 0.0;
        double next_tick = 0.0;
        double next_pull = static_cast<double>(kPeriod) / 48000.0;
        double remaining = 0.0;
        double max_skew = 0.0;
        while (t < 1.5)
        {
            if (next_tick <= next_pull)
            {
                t = next_tick;
                for (unsigned v = 0U; v < speed; ++v)
                {
                    remaining += 44100.0 / kPal;
                    const auto frames = static_cast<std::uint32_t>(remaining);
                    remaining -= static_cast<double>(frames);
                    (void)r.PushDecimated(in.data(), frames, speed);
                }
                next_tick += 1.0 / kPal;
            }
            else
            {
                t = next_pull;
                r.ReserveCallbackFrames(kPeriod);
                r.Pull(out.data(), kPeriod, false, 1.0F);
                max_skew =
                    std::max(max_skew, std::fabs(static_cast<double>(r.Stats().drc_ratio) - 1.0));
                next_pull += static_cast<double>(kPeriod) / 48000.0;
            }
        }
        CHECK(r.Stats().underruns == 0U);
        CHECK(r.Stats().overflows == 0U);
        CHECK(max_skew <= 0.0005);
    }

    std::vector<std::int16_t> decim_in(8192U * 2U);
    for (const double freq : {1000.0, 12000.0})
    {
        for (std::size_t i = 0U; i < 8192U; ++i)
        {
            const double v = 12000.0 * std::sin(2.0 * std::numbers::pi * freq *
                                                (static_cast<double>(i) / 44100.0));
            decim_in[i * 2U] = static_cast<std::int16_t>(std::llround(v));
            decim_in[(i * 2U) + 1U] = decim_in[i * 2U];
        }
        psx::AudioRingResampler r;
        r.Configure(44100U, kPeriod);
        const std::uint32_t accepted = r.PushDecimated(decim_in.data(), 8192U, 4U);
        CHECK(accepted > 1500U);
        std::vector<std::int16_t> decim_out(1024U * 2U, 0);
        r.ReserveCallbackFrames(512U);
        r.Pull(decim_out.data(), 1024U, false, 1.0F);
        double sum_sq = 0.0;
        std::size_t count = 0U;
        for (std::size_t i = 256U; i < 1024U; ++i)
        {
            const double s = static_cast<double>(decim_out[i * 2U]);
            sum_sq += s * s;
            ++count;
        }
        const double rms = std::sqrt(sum_sq / static_cast<double>(count));
        if (freq < 2000.0)
        {
            CHECK(rms > 6000.0);
        }
        else
        {
            CHECK(rms < 300.0);
        }
    }

    // Mode changes 1x -> 4x -> 1x must not underrun or click at the boundary.
    psx::AudioRingResampler r;
    r.Configure(48000U, kPeriod);
    double t = 0.0;
    double next_tick = 0.0;
    double next_pull = static_cast<double>(kPeriod) / 48000.0;
    double remaining = 0.0;
    while (t < 4.0)
    {
        const unsigned speed = (t >= 1.0 && t < 2.0) || (t >= 3.0) ? 4U : 1U;
        if (next_tick <= next_pull)
        {
            t = next_tick;
            for (unsigned v = 0U; v < speed; ++v)
            {
                remaining += 44100.0 / kPal;
                const auto frames = static_cast<std::uint32_t>(remaining);
                remaining -= static_cast<double>(frames);
                if (speed > 1U)
                {
                    (void)r.PushDecimated(in.data(), frames, speed);
                }
                else
                {
                    CHECK(r.Push(in.data(), frames) == frames);
                }
            }
            next_tick += 1.0 / kPal;
        }
        else
        {
            t = next_pull;
            r.ReserveCallbackFrames(kPeriod);
            r.Pull(out.data(), kPeriod, false, 1.0F);
            next_pull += static_cast<double>(kPeriod) / 48000.0;
        }
    }
    CHECK(r.Stats().underruns == 0U);
    CHECK(r.Stats().overflows == 0U);
}

void TestResamplerLatencyTargetChanges()
{
    psx::AudioRingResampler r;
    r.Configure(48000U, 512U);
    const std::uint32_t configured = r.TargetFillFrames();
    CHECK(configured > 0U);
    CHECK(r.Stats().target_fill_ms > 20.0F);
    r.SetLatencyTargetMs(75);
    const std::uint32_t high = r.TargetFillFrames();
    CHECK(high > configured);
    CHECK(r.Stats().target_fill_ms > 60.0F);
    r.SetLatencyTargetMs(55);
    const std::uint32_t mid = r.TargetFillFrames();
    CHECK(mid < high);
    r.SetLatencyTargetMs(10);
    CHECK(r.TargetFillFrames() == configured);

    std::vector<std::int16_t> in(static_cast<std::size_t>(high) * 2U, 12000);
    CHECK(r.Push(in.data(), high) == high);
    std::vector<std::int16_t> out(512U * 2U, 0);
    r.SetLatencyTargetMs(75);
    r.ReserveCallbackFrames(512U);
    r.Pull(out.data(), 512U, false, 1.0F);
    CHECK(r.Stats().underruns == 0U);
    r.SetLatencyTargetMs(10);
    CHECK(r.TargetFillFrames() == configured);
    r.ReserveCallbackFrames(512U);
    r.Pull(out.data(), 512U, false, 1.0F);
    CHECK(r.Stats().underruns == 0U);
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity, readability-function-size)
void TestResamplerTimeStretch()
{
    constexpr std::uint32_t kRate = 44100U;
    constexpr std::uint32_t kPeriod = 512U;
    constexpr double kPal =
        static_cast<double>(psx::kPalRateNum) / static_cast<double>(psx::kPalRateDen);
    std::vector<std::int16_t> in(std::size_t{2048U} * 2U);
    std::vector<std::int16_t> out(std::size_t{kPeriod} * 2U);
    for (const unsigned speed : {2U, 4U, 8U, 16U, 32U})
    {
        psx::AudioRingResampler r;
        r.Configure(kRate, kPeriod);
        std::uint64_t src = 0U;
        std::vector<double> captured;
        double t = 0.0;
        double next_tick = 0.0;
        double next_pull = static_cast<double>(kPeriod) / static_cast<double>(kRate);
        double remaining = 0.0;
        auto push_chunk = [&](std::uint32_t frames)
        {
            for (std::uint32_t i = 0U; i < frames; ++i)
            {
                const double v = 12000.0 * std::sin(2.0 * std::numbers::pi * 440.0 *
                                                    (static_cast<double>(src + i) / 44100.0));
                in[static_cast<std::size_t>(i) * 2U] = static_cast<std::int16_t>(std::llround(v));
                in[(static_cast<std::size_t>(i) * 2U) + 1U] = in[static_cast<std::size_t>(i) * 2U];
            }
            src += frames;
            if (speed > 1U)
            {
                (void)r.PushTimeStretched(in.data(), frames, speed);
            }
            else
            {
                CHECK(r.Push(in.data(), frames) == frames);
            }
        };
        while (t < 3.0)
        {
            if (next_tick <= next_pull)
            {
                t = next_tick;
                for (unsigned v = 0U; v < speed; ++v)
                {
                    remaining += 44100.0 / kPal;
                    const auto frames = static_cast<std::uint32_t>(remaining);
                    remaining -= static_cast<double>(frames);
                    push_chunk(frames);
                }
                next_tick += 1.0 / kPal;
            }
            else
            {
                t = next_pull;
                r.ReserveCallbackFrames(kPeriod);
                r.Pull(out.data(), kPeriod, false, 1.0F);
                if (t > 0.8)
                {
                    for (std::uint32_t i = 0U; i < kPeriod; ++i)
                    {
                        captured.push_back(
                            static_cast<double>(out[static_cast<std::size_t>(i) * 2U]));
                    }
                }
                next_pull += static_cast<double>(kPeriod) / static_cast<double>(kRate);
            }
        }
        const psx::ResamplerStats st = r.Stats();
        CHECK(st.underruns == 0U);
        CHECK(st.overflows == 0U);
        CHECK(std::fabs(static_cast<double>(st.drc_ratio) - 1.0) <= 0.0005);
        const std::size_t n = std::min<std::size_t>(8192U, captured.size());
        CHECK(n >= 4096U);
        const std::size_t start = (captured.size() - n) / 2U;
        double a440 = 0.0;
        double b440 = 0.0;
        double a1760 = 0.0;
        double b1760 = 0.0;
        for (std::size_t i = 0U; i < n; ++i)
        {
            const double w440 = 2.0 * std::numbers::pi * 440.0 * static_cast<double>(i) / 44100.0;
            const double w1760 = 2.0 * std::numbers::pi * 1760.0 * static_cast<double>(i) / 44100.0;
            a440 += captured[start + i] * std::cos(w440);
            b440 += captured[start + i] * std::sin(w440);
            a1760 += captured[start + i] * std::cos(w1760);
            b1760 += captured[start + i] * std::sin(w1760);
        }
        const double amp440 = 2.0 * std::hypot(a440, b440) / static_cast<double>(n);
        const double amp1760 = 2.0 * std::hypot(a1760, b1760) / static_cast<double>(n);
        CHECK(amp440 > 6000.0);
        CHECK(amp1760 < 200.0);
    }

    // Mode changes between realtime, time-stretched, and pitch-shifted feeds stay click-free.
    psx::AudioRingResampler r;
    r.Configure(kRate, kPeriod);
    std::uint64_t src = 0U;
    double t = 0.0;
    double next_tick = 0.0;
    double next_pull = static_cast<double>(kPeriod) / static_cast<double>(kRate);
    double remaining = 0.0;
    while (t < 4.0)
    {
        const bool stretch = t >= 1.0 && t < 2.0;
        const bool pitch = t >= 2.0 && t < 3.0;
        const unsigned speed = stretch || pitch ? 4U : 1U;
        if (next_tick <= next_pull)
        {
            t = next_tick;
            for (unsigned v = 0U; v < speed; ++v)
            {
                remaining += 44100.0 / kPal;
                const auto frames = static_cast<std::uint32_t>(remaining);
                remaining -= static_cast<double>(frames);
                for (std::uint32_t i = 0U; i < frames; ++i)
                {
                    const double sample =
                        12000.0 * std::sin(2.0 * std::numbers::pi * 440.0 *
                                           (static_cast<double>(src + i) / 44100.0));
                    in[static_cast<std::size_t>(i) * 2U] =
                        static_cast<std::int16_t>(std::llround(sample));
                    in[(static_cast<std::size_t>(i) * 2U) + 1U] =
                        in[static_cast<std::size_t>(i) * 2U];
                }
                src += frames;
                if (stretch)
                {
                    (void)r.PushTimeStretched(in.data(), frames, speed);
                }
                else if (pitch)
                {
                    (void)r.PushDecimated(in.data(), frames, speed);
                }
                else
                {
                    CHECK(r.Push(in.data(), frames) == frames);
                }
            }
            next_tick += 1.0 / kPal;
        }
        else
        {
            t = next_pull;
            r.ReserveCallbackFrames(kPeriod);
            r.Pull(out.data(), kPeriod, false, 1.0F);
            next_pull += static_cast<double>(kPeriod) / static_cast<double>(kRate);
        }
    }
    CHECK(r.Stats().underruns == 0U);
    CHECK(r.Stats().overflows == 0U);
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
    classic::test::TestResamplerDrcCallbackFreeze();
    classic::test::TestResamplerUnderrunFadeOutAndRecovery();
    classic::test::TestResamplerOverrunDropsOldestAndBoundsLatency();
    classic::test::TestResamplerDrcDriftConvergenceAndSmoothing();
    classic::test::TestResamplerFlushAndReconfigureReset();
    classic::test::TestResamplerSincQuality();
    classic::test::TestResamplerSteadyStartupNoPitchGlide();
    classic::test::TestResamplerFastForwardDecimator();
    classic::test::TestResamplerLatencyTargetChanges();
    classic::test::TestResamplerTimeStretch();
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
