#include "app/classic/build_info.h"
#include "app/classic/config.h"
#include "app/classic/pacer.h"
#include "base/log.h"
#include "base/os.h"
#include "console/cdrom/disc.h"
#include "console/kernel/vsync.h"
#include "console/memcard.h"

#include "platform/platform.h"
#include "platform/video/video.h"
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
#include <utility>

namespace classic
{
namespace
{

constexpr int kUsageExitCode = 2;

bool EnvEqualsOne(const char* name) noexcept
{
    const char* value = core::GetEnv(name);
    return value != nullptr && std::string_view(value) == "1";
}

void RunPaced(machine::Machine& machine, host::IPlatform& platform)
{
    PacedLoop loop;
    while (platform.PumpFrame())
    {
        const PacedTick tick = loop.BeginTick(platform, psx::IsPalVideoMode());
        if (tick.paused || tick.vblanks == 0U)
        {
            continue;
        }
        bool running = true;
        for (unsigned i = 0U; i < tick.vblanks && running; ++i)
        {
            const machine::VBlankStep step = machine.RunVBlank({.port1 = platform.PollPad1()});
            running = step.running;
            if (running)
            {
                platform.PushAudio(machine.Audio());
            }
        }
        loop.EndTick(platform, tick, true);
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
    const auto locate =
        [&](std::span<const std::filesystem::path> paths) -> std::unique_ptr<psx::IDiscSource>
    {
        auto disc = psx::LocateDisc(paths, game.boot_exe);
        return (disc && psx::VerifyDisc(*disc, game.serial, game.boot_exe).ok) ? std::move(disc)
                                                                               : nullptr;
    };
    if (!opt.disc.empty())
    {
        return locate(std::span(&opt.disc, 1U));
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
    if (auto disc = locate(defaults))
    {
        return disc;
    }
    const std::filesystem::path picked =
        host::PickDiscDialog("Select Breath of Fire III disc (.cue or .bin)");
    return !picked.empty() ? locate(std::span(&picked, 1U)) : nullptr;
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
    const machine::Game& game = bof3::GameDescriptor();
#else
    const std::filesystem::path module_path =
        machine::LoadedGameModule::ResolvePath(exe_dir, opt.game_module);
    const machine::GameModuleHost module_host{.host_version = BOF3_VERSION};
    std::string module_error;
    auto game_module = machine::LoadedGameModule::Load(module_path, module_host, module_error);
    if (!game_module)
    {
        std::fprintf(stderr, "bof3-classic: %s\n", module_error.c_str());
        return kUsageExitCode;
    }
    const machine::Game& game = game_module->GameDescriptor();
#endif
    const std::filesystem::path cfg_dir = host::ResolveConfigDir(game.config_name);
    const Config cfg = LoadConfig(exe_dir, cfg_dir, opt.config_path);
    auto disc = ResolveDisc(opt, cfg, exe_dir, game);
    if (!disc)
    {
        host::ShowErrorDialog(
            game.title,
            std::format("No valid {} ({}) disc image was found.\n\n"
                        "Pass --disc <path-to-.cue-or-.bin>, place your disc in the \"disc\" "
                        "folder next to the game, or set \"disc = ...\" in classic.cfg.",
                        game.title, game.serial));
        return kUsageExitCode;
    }

    const host::PlatformConfig platform_cfg{
        .title = std::format("{} (Classic)", game.title),
        .renderer = opt.renderer.value_or(cfg.renderer.value_or(host::RendererMode::Auto)),
        .fullscreen = opt.fullscreen || cfg.fullscreen,
        .gpu_debug = opt.gpu_debug || EnvEqualsOne("BOF3_GPU_DEBUG"),
    };
    std::string platform_error;
    auto platform = host::CreateSdlPlatform(platform_cfg, platform_error);
    if (!platform)
    {
        host::ShowErrorDialog(game.title, platform_error.empty() ? "Video initialization failed."
                                                                 : platform_error);
        return 1;
    }

    auto machine = machine::Machine::Create(*disc, game, platform->Video());
    if (!machine)
    {
        host::ShowErrorDialog(game.title, "Machine initialization failed.");
        return 1;
    }

    const std::filesystem::path save_dir =
        !opt.save_dir.empty()
            ? opt.save_dir
            : (!cfg.save_dir.empty() ? cfg.save_dir : psx::ResolveSaveDir(cfg_dir));
    psx::ConfigureMemCards(save_dir);
    if (const auto& card1 = !opt.card1.empty() ? opt.card1 : cfg.card1; !card1.empty())
    {
        psx::SetMemCardPath(0, card1);
    }
    if (const auto& card2 = !opt.card2.empty() ? opt.card2 : cfg.card2; !card2.empty())
    {
        psx::SetMemCardPath(1, card2);
    }

    RunPaced(*machine, *platform);
    machine.reset();
    platform.reset();
    core::Log::Flush();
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
