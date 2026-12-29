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
#include <span>
#include <string>
#include <string_view>
#include <system_error>

namespace classic
{
namespace
{

constexpr int kUsageExitCode = 2;
constexpr unsigned kTitleLoadSpeed = 8U;

bool EnvEqualsOne(const char* name) noexcept
{
    const char* value = core::GetEnv(name);
    return value != nullptr && std::string_view(value) == "1";
}

void TraceVBlankAudio(const host::AudioOut& audio, const machine::VBlankStep& step, unsigned speed)
{
    if (!core::Trace::Get().Enabled())
    {
        return;
    }
    const psx::AudioStats as = audio.Stats();
    core::Trace::Get().Event(
        "audio",
        "vblank={} factor={} fill_ms={:.2f} target_ms={:.2f} drc={:.5f} under={} over={} rate={}",
        step.vsync, speed, as.ring_fill_ms, as.target_fill_ms, as.drc_ratio, as.underruns,
        as.overflows, as.device_sample_rate);
}

void ConfigureCards(const Options& opt, const Config& cfg, const std::filesystem::path& cfg_dir)
{
    const std::filesystem::path save_dir =
        !opt.save_dir.empty()
            ? opt.save_dir
            : (!cfg.save_dir.empty() ? cfg.save_dir : psx::ResolveSaveDir(cfg_dir, false));
    psx::ConfigureMemCards(save_dir);
    const std::filesystem::path card1 = !opt.card1.empty() ? opt.card1 : cfg.card1;
    const std::filesystem::path card2 = !opt.card2.empty() ? opt.card2 : cfg.card2;
    if (!card1.empty())
    {
        psx::SetMemCardPath(0, card1);
    }
    if (!card2.empty())
    {
        psx::SetMemCardPath(1, card2);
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
              host::AudioOut& audio, const host::DefaultPadHost& input, bool retail_timing)
{
    auto close_audio = core::MakeScopeExit([&audio] { audio.Close(); });
    (void)audio.Open();

    const machine::Game& game = module.GameDescriptor();
    const bool quick_title = !retail_timing;
    host::PacedLoop loop(game.is_pal);
    while (!host::QuitRequested() && !video.NeedsQuit())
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
        loop.EndTick(video, plan, true);
        if (!running)
        {
            break;
        }
    }
}

std::unique_ptr<psx::IDiscSource> TryLocateVerified(std::span<const std::filesystem::path> paths,
                                                    const machine::Game& game)
{
    auto disc = psx::LocateDisc(paths, game.boot_exe);
    if (!disc || !psx::VerifyDisc(*disc, game.serial, game.boot_exe).ok)
    {
        return nullptr;
    }
    return disc;
}

std::unique_ptr<psx::IDiscSource> ResolveDisc(const Options& opt, const Config& cfg,
                                              const std::filesystem::path& exe_dir,
                                              const machine::Game& game)
{
    if (!opt.disc.empty())
    {
        const std::array selected = {opt.disc};
        return TryLocateVerified(selected, game);
    }
    std::error_code ec;
    const char* env_disc = core::GetEnv("BOF3_DISC");
    const std::array<std::filesystem::path, 5> defaults = {
        cfg.disc,
        env_disc != nullptr ? std::filesystem::path(env_disc) : std::filesystem::path{},
        exe_dir / "disc",
        exe_dir,
        std::filesystem::current_path(ec),
    };
    if (auto disc = TryLocateVerified(defaults, game))
    {
        return disc;
    }
    const std::filesystem::path picked =
        host::PickDiscFileDialog("Select Breath of Fire III disc (.cue or .bin)");
    if (!picked.empty())
    {
        const std::array chosen = {picked};
        return TryLocateVerified(chosen, game);
    }
    return nullptr;
}

int ReportInitFailure(std::string_view title)
{
    const std::string_view err = host::LastHostInitError();
    host::ShowHostErrorDialog(title, err.empty() ? "Video initialization failed." : err);
    host::ShutdownHostPlatform();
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
    if (!opt.trace_path.empty())
    {
        core::Trace::Get().Open(opt.trace_path.string());
    }
    const std::filesystem::path exe_dir = host::ExecutableDir();
#ifdef BOF3_ANDROID_APP
    const GameModuleBinding game_module{};
    const machine::Game& game = game_module.GameDescriptor();
#else
    const std::filesystem::path module_path =
        machine::LoadedGameModule::ResolvePath(exe_dir, opt.game_module);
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
    const Config cfg = LoadConfig(exe_dir, cfg_dir, opt.config_path);
    auto disc = ResolveDisc(opt, cfg, exe_dir, game);
    if (!disc)
    {
        const std::string msg = std::format(
            "No valid {} ({}) disc image was found.\n\n"
            "Pass --disc <path-to-.cue-or-.bin>, place your disc in the \"disc\" folder next to "
            "the game, or set \"disc = ...\" in classic.cfg.",
            game.title, game.serial);
        host::ShowHostErrorDialog(game.title, msg);
        return kUsageExitCode;
    }
    ApplyFaithfulDefaults(opt.fullscreen || cfg.fullscreen,
                          std::format("{} (Classic)", game.title));
    if (opt.renderer.has_value())
    {
        host::SetRendererPreference(*opt.renderer);
    }
    else if (cfg.renderer.has_value())
    {
        host::SetRendererPreference(*cfg.renderer);
    }
    host::SetGpuDebug(opt.gpu_debug || EnvEqualsOne("BOF3_GPU_DEBUG"));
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
    ConfigureCards(opt, cfg, cfg_dir);
    const bool retail_timing =
        opt.retail_timing || cfg.retail_timing || EnvEqualsOne("BOF3_RETAIL_TITLE_TIMING");
    host::DefaultPadHost input;
    host::AudioOut audio;
#ifdef BOF3_ANDROID_APP
    RunPaced(game_module, *machine, video, audio, input, retail_timing);
#else
    RunPaced(*game_module, *machine, video, audio, input, retail_timing);
#endif
    machine.reset();
    host::ShutdownHostPlatform();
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
