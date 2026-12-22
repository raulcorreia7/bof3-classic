#include "app/classic/build_info.h"
#include "app/classic/config.h"
#include "base/log.h"
#include "base/os.h"
#include "base/raii.h"
#include "base/trace.h"
#include "console/cdrom/disc.h"
#include "console/memcard.h"
#include "console/spu/audio.h"

#include "platform/audio/audio_out.h"
#include "platform/input/pad_input.h"
#include "platform/video/video.h"
#include "platform/window/host.h"
#include "platform/window/shared_library.h"
#include "runtime/game.h"
#include "runtime/game_module.h"
#include "runtime/game_module_loader.h"
#include "runtime/machine.h"

#ifdef BOF3_ANDROID_APP
  #include "game/descriptor.h"
#endif

#ifndef BOF3_VERSION
  #define BOF3_VERSION "0.0.0"
#endif

#include <array>
#include <cstdio>
#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>

namespace classic
{
namespace
{

constexpr int kUsageExitCode = 2;
constexpr unsigned kTitleLoadSpeed = 8U;

void TraceVBlankAudio(const host::AudioOut& audio, const machine::VBlankStep& step, unsigned speed)
{
    if (!core::Trace::Get().Enabled())
    {
        return;
    }
    const psx::AudioStats as = audio.Stats();
    core::Trace::Get().Event(
        "audio",
        "vblank={} factor={} fill_ms={:.2f} target_ms={:.2f} hw_ms={:.2f} drc={:.5f} "
        "under={} over={} rate={}",
        step.vsync, speed, as.ring_fill_ms, as.target_fill_ms, as.hardware_period_ms, as.drc_ratio,
        as.underruns, as.overflows, as.device_sample_rate);
}

void ConfigureCards(const Config& cfg, const std::filesystem::path& cfg_dir)
{
    psx::ConfigureMemCards(psx::ResolveSaveDir(cfg_dir, false));
    if (!cfg.card1.empty())
    {
        psx::SetMemCardPath(0, cfg.card1);
    }
    if (!cfg.card2.empty())
    {
        psx::SetMemCardPath(1, cfg.card2);
    }
}

#ifdef BOF3_ANDROID_APP
struct GameModuleBinding
{
    [[nodiscard]] const machine::Game& GameDescriptor() const noexcept
    {
        return bof3::GameDescriptor();
    }

    [[nodiscard]] bool IsLoadingTitle() const noexcept { return bof3::IsLoadingTitle(); }
};
#else
using GameModuleBinding = machine::LoadedGameModule;
#endif

void RunPaced(const GameModuleBinding& module, machine::Machine& machine, host::IHostVideo& video,
              host::AudioOut& audio, const host::DefaultPadHost& input)
{
    auto close_audio = core::MakeScopeExit([&audio] { audio.Close(); });
    (void)audio.Open();

    const machine::Game& game = module.GameDescriptor();
    const char* retail_timing = core::GetEnv("BOF3_RETAIL_TITLE_TIMING");
    const bool quick_title = retail_timing == nullptr || std::string_view(retail_timing) != "1";
    host::PacedLoop loop(game.is_pal);
    while (!host::QuitRequested())
    {
        host::PollHostEvents();
        host::ApplyPendingHostFullscreen();
        const bool loading_title = quick_title && module.IsLoadingTitle();
        const unsigned speed = loading_title ? kTitleLoadSpeed : 1U;
        const host::PacedPlan plan = loop.BeginTick(speed);
        if (plan.slept || plan.vblanks == 0U)
        {
            continue;
        }
        BOF3_TRACE_EVENT("tick_begin", "speed={} vblanks={} loading={}", speed, plan.vblanks,
                         loading_title ? 1 : 0);
        bool running = true;
        for (unsigned i = 0U; i < plan.vblanks && running; ++i)
        {
            const machine::VBlankStep step = machine.RunVBlank({.port1 = input.PollPort1()});
            running = step.running;
            if (running)
            {
                audio.PushVBlank(machine.Audio(), speed);
                TraceVBlankAudio(audio, step, speed);
            }
            if (loading_title && !(quick_title && module.IsLoadingTitle()))
            {
                break;
            }
        }
        (void)loop.EndTick(video, plan, false, true);
        if (!running)
        {
            break;
        }
    }
}

std::unique_ptr<psx::IDiscSource> ResolveDisc(const Options& opt, const Config& cfg,
                                              const std::filesystem::path& exe_dir,
                                              const machine::Game& game)
{
    std::error_code ec;
    const char* env_disc = core::GetEnv("BOF3_DISC");
    const std::array<std::filesystem::path, 4> defaults = {
        env_disc != nullptr ? env_disc : "", cfg.disc, exe_dir, std::filesystem::current_path(ec)};
    const std::array selected = {opt.disc};
    auto disc = opt.disc.empty() ? psx::LocateDisc(defaults, game.boot_exe)
                                 : psx::LocateDisc(selected, game.boot_exe);
    if (!disc || !psx::VerifyDisc(*disc, game.serial, game.boot_exe).ok)
    {
        return nullptr;
    }
    return disc;
}

int ReportInitFailure(std::string_view title)
{
    const std::string_view err = host::LastHostInitError();
    host::ShowHostErrorDialog(title, err.empty() ? "Video initialization failed." : err);
    host::ShutdownPlatform();
    return 1;
}

int RunApp(int argc, char** argv)
{
    const Options opt = ParseOptions(argc, argv);
    const char* exe = argc > 0 ? argv[0] : "bof3-classic";
    if (opt.help || opt.invalid)
    {
        std::fputs(HelpText(exe).c_str(), opt.invalid ? stderr : stdout);
        return opt.invalid ? kUsageExitCode : 0;
    }
    if (opt.version)
    {
        std::fputs(VersionText().c_str(), stdout);
        return 0;
    }
    if (opt.build_info)
    {
        std::fputs(BuildInfoText().c_str(), stdout);
        return 0;
    }
    const std::filesystem::path exe_dir = host::ExecutableDir();
#ifdef BOF3_ANDROID_APP
    const GameModuleBinding game_module{};
    const machine::Game& game = game_module.GameDescriptor();
#else
    const std::filesystem::path module_path = machine::LoadedGameModule::ResolvePath(exe_dir);
    const machine::GameModuleHost module_host{.host_version = BOF3_VERSION};
    const machine::SharedLibraryOps library_ops{
        .open = &host::OpenSharedLibrary,
        .find_function = &host::FindSharedLibraryFunction,
        .close = &host::CloseSharedLibrary,
    };
    std::string module_error;
    auto game_module =
        machine::LoadedGameModule::Load(module_path, module_host, library_ops, module_error);
    if (!game_module)
    {
        std::fprintf(stderr, "bof3-classic: %s\n", module_error.c_str());
        return kUsageExitCode;
    }
    const machine::Game& game = game_module->GameDescriptor();
#endif
    const std::filesystem::path cfg_dir =
        host::ResolveConfigDir(game.config_name, FindConfigName(exe_dir));
    const Config cfg = LoadConfig(exe_dir, cfg_dir);
    auto disc = ResolveDisc(opt, cfg, exe_dir, game);
    if (!disc)
    {
        core::Log::Error("disc", "no valid {} ({}) disc found; pass <DISC> path", game.title,
                         game.serial);
        return kUsageExitCode;
    }
    ApplyFaithfulDefaults(opt.fullscreen || cfg.fullscreen,
                          std::format("{} (Classic)", game.title));
    if (opt.renderer.has_value())
    {
        host::SetRendererPreference(*opt.renderer);
    }
    if (!host::InitHostPlatform())
    {
        return ReportInitFailure(game.title);
    }
    host::IHostVideo& video = host::HostVideo();
    auto machine = machine::Machine::Create(*disc, game, video);
    if (!machine)
    {
        return ReportInitFailure(game.title);
    }
    ConfigureCards(cfg, cfg_dir);
    host::DefaultPadHost input;
    host::AudioOut audio;
    audio.SetFastForwardAudio(cfg.fast_forward_audio);
#ifdef BOF3_ANDROID_APP
    RunPaced(game_module, *machine, video, audio, input);
#else
    RunPaced(*game_module, *machine, video, audio, input);
#endif
    machine.reset();
    host::ShutdownPlatform();
    core::Log::Close();
    return 0;
}

}
}

#ifdef BOF3_ANDROID_APP
extern "C" __attribute__((visibility("default"))) int SDL_main(int argc, char** argv)
#else
int main(int argc, char** argv)
#endif
{
    return classic::RunApp(argc, argv);
}
