#include "game/game.h"
#include "psx/disc.h"
#include "psx/memcard.h"

#include "classic/config.h"
#include "core/log.h"
#include "core/raii.h"
#include "host/audio/audio_out.h"
#include "host/input/pad_input.h"
#include "host/video/video.h"
#include "host/window/host.h"
#include "machine/game.h"
#include "machine/machine.h"
#include "platform/platform.h"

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

void RunPaced(const machine::Game& game, machine::Machine& machine, frontend::IHostVideo& video,
              frontend::IHostAudio& audio, const frontend::IHostInput& input)
{
    auto close_audio = core::MakeScopeExit([&audio] { audio.Close(); });
    (void)audio.Open();

    const char* retail_timing = core::GetEnv("BOF3_RETAIL_TITLE_TIMING");
    const bool quick_title = retail_timing == nullptr || std::string_view(retail_timing) != "1";
    frontend::PacedLoop loop(game.is_pal);
    while (!frontend::QuitRequested())
    {
        frontend::PollHostEvents();
        frontend::ApplyPendingHostFullscreen();
        const bool loading_title = quick_title && bof3::IsLoadingTitle();
        const frontend::PacedPlan plan = loop.BeginTick(loading_title ? kTitleLoadSpeed : 1U);
        if (plan.slept || plan.vblanks == 0U)
        {
            continue;
        }
        bool running = true;
        for (unsigned i = 0U; i < plan.vblanks && running; ++i)
        {
            const machine::VBlankStep step = machine.RunVBlank({.port1 = input.PollPort1()});
            running = step.running;
            const bool loading_continues = loading_title && bof3::IsLoadingTitle();
            if (running)
            {
                audio.PushVBlank(machine.Audio(), loading_continues ? kTitleLoadSpeed : 1U);
            }
            if (loading_title && !loading_continues)
            {
                // Resume normal pacing before the opening sequence advances farther.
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
    const std::string_view err = frontend::LastHostInitError();
    frontend::ShowHostErrorDialog(title,
                                  err.empty() ? "Video initialization failed." : err);
    frontend::ShutdownPlatform();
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
    const machine::Game& game = bof3::GameDescriptor();
    const std::filesystem::path exe_dir = frontend::ExecutableDir();
    const std::filesystem::path cfg_dir =
        frontend::ResolveConfigDir(game.config_name, FindConfigName(exe_dir));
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
    if (!frontend::InitHostPlatform())
    {
        return ReportInitFailure(game.title);
    }
    frontend::IHostVideo& video = frontend::HostVideo();
    auto machine = machine::Machine::Create(*disc, game, video);
    if (!machine)
    {
        return ReportInitFailure(game.title);
    }
    ConfigureCards(cfg, cfg_dir);
    frontend::DefaultPadHost input;
    frontend::AudioOut audio;
    RunPaced(game, *machine, video, audio, input);
    machine.reset();
    frontend::ShutdownPlatform();
    core::Log::Close();
    return 0;
}

} // namespace
} // namespace classic

int main(int argc, char** argv)
{
    return classic::RunApp(argc, argv);
}
