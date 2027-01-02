#include "app/config.h"
#include "app/pacer.h"
#include "base/log.h"
#include "base/os.h"
#include "console/cdrom/disc.h"
#include "console/memcard.h"
#include "platform/input/pad_input.h"
#include "platform/platform.h"
#include "platform/sdl_platform.h"
#include "platform/video/video.h"
#include "runtime/game.h"
#include "runtime/machine.h"

#if defined(BOF3_ANDROID_APP) || defined(BOF3_STATIC_GAME_MODULE)
  #include "game/descriptor.h"
#else
  #include "runtime/game_module.h"
  #include "runtime/game_module_loader.h"
#endif

#ifndef BOF3_VERSION
  #define BOF3_VERSION "0.0.0"
#endif

#include <array>
#include <cstddef>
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

constexpr int usage_exit_code = 2;

std::unique_ptr<psx::DiscSource> ResolveDisc(const Options& opt, const Config& cfg,
                                             const std::filesystem::path& exe_dir,
                                             const machine::Game& game)
{
    const auto locate = [&](std::span<const std::filesystem::path> paths)
    {
        auto disc = psx::LocateDisc(paths, game.boot_exe);
        return (disc && psx::VerifyDisc(*disc, game.serial, game.boot_exe).ok)
                   ? std::move(disc)
                   : std::unique_ptr<psx::DiscSource>{};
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

std::filesystem::path ResolveSaveDirectory(const Options& opt, const Config& cfg,
                                           const std::filesystem::path& cfg_dir)
{
    if (!opt.save_dir.empty())
    {
        return opt.save_dir;
    }
    if (!cfg.save_dir.empty())
    {
        return cfg.save_dir;
    }
    return psx::ResolveSaveDir(cfg_dir);
}

void ConfigureSessionMemCards(const Options& opt, const Config& cfg,
                              const std::filesystem::path& cfg_dir)
{
    psx::ConfigureMemCards(ResolveSaveDirectory(opt, cfg, cfg_dir));
    const std::array<const std::filesystem::path*, 2> cards = {
        !opt.card1.empty() ? &opt.card1 : &cfg.card1,
        !opt.card2.empty() ? &opt.card2 : &cfg.card2,
    };
    for (int slot = 0; slot < 2; ++slot)
    {
        const auto* card_path = cards[static_cast<std::size_t>(slot)];
        if (!card_path->empty())
        {
            psx::SetMemCardPath(slot, *card_path);
        }
    }
}

int RunApp(int argc, char** argv)
{
    const Options opt = ParseOptions(argc, argv);
    const char* exe = argc > 0 ? argv[0] : "bof3-classic";
    if (opt.help || opt.invalid)
    {
        std::fputs(HelpText(exe).c_str(), opt.invalid ? stderr : stdout);
        return opt.invalid ? usage_exit_code : 0;
    }
    if (opt.version || opt.build_info)
    {
        std::fputs((opt.version ? VersionText() : BuildInfoText()).c_str(), stdout);
        return 0;
    }
    const std::filesystem::path exe_dir = host::ExecutableDir();
#if defined(BOF3_ANDROID_APP) || defined(BOF3_STATIC_GAME_MODULE)
    const machine::Game& game = bof3::GameDescriptor();
#else
    const std::filesystem::path module_path =
        machine::LoadedGameModule::ResolvePath(exe_dir, opt.game_module);
    auto game_module = machine::LoadedGameModule::Load(
        module_path, machine::GameModuleHost{.host_version = BOF3_VERSION});
    if (!game_module)
    {
        std::fprintf(stderr, "bof3-classic: %s\n", game_module.error().c_str());
        return usage_exit_code;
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
        return usage_exit_code;
    }

    const char* gpu_debug_env = core::GetEnv("BOF3_GPU_DEBUG");
    const host::PlatformConfig platform_cfg{
        .title = std::format("{} (Classic)", game.title),
        .renderer = opt.renderer.value_or(cfg.renderer.value_or(host::RendererMode::Auto)),
        .pad = {.keymap = opt.classic_keys ? host::Keymap::Classic : cfg.pad.keymap,
                .confirm_cancel_swap = cfg.pad.confirm_cancel_swap},
        .fullscreen = opt.fullscreen || cfg.fullscreen,
        .gpu_debug =
            opt.gpu_debug || (gpu_debug_env != nullptr && std::string_view(gpu_debug_env) == "1"),
    };
    auto platform_result = host::CreateSdlPlatform(platform_cfg);
    if (!platform_result)
    {
        host::ShowErrorDialog(game.title, platform_result.error().empty()
                                              ? "Video initialization failed."
                                              : platform_result.error());
        return 1;
    }
    auto platform = std::move(*platform_result);

    auto machine = machine::Machine::Create(*disc, game, platform->Video());
    if (!machine)
    {
        host::ShowErrorDialog(game.title, "Machine initialization failed.");
        return 1;
    }

    ConfigureSessionMemCards(opt, cfg, cfg_dir);
    Session(*machine, *platform).Run();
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
