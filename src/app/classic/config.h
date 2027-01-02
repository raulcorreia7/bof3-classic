#pragma once

#include "platform/input/pad_input.h"
#include "platform/video/video.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace classic
{

struct Config
{
    std::filesystem::path disc;
    std::filesystem::path save_dir;
    std::filesystem::path card1;
    std::filesystem::path card2;
    std::optional<host::RendererMode> renderer;
    host::PadSettings pad{};
    bool fullscreen = false;
};

struct Options
{
    std::filesystem::path disc;
    std::filesystem::path config_path;
    std::filesystem::path save_dir;
    std::filesystem::path card1;
    std::filesystem::path card2;
    std::filesystem::path game_module;
    std::optional<host::RendererMode> renderer;
    bool fullscreen = false;
    bool classic_keys = false;
    bool gpu_debug = false;
    bool version = false;
    bool build_info = false;
    bool help = false;
    bool invalid = false;
};

struct BuildInfo
{
    const char* version;
    const char* git_commit;
    const char* git_commit_full;
    const char* build_type;
    const char* compiler;
    const char* target;
};

[[nodiscard]] const BuildInfo& GetBuildInfo() noexcept;

[[nodiscard]] std::string VersionText(std::string_view command = "bof3-classic");
[[nodiscard]] std::string BuildInfoText(std::string_view command = "bof3-classic");

[[nodiscard]] Options ParseOptions(int argc, char** argv);
[[nodiscard]] std::string HelpText(std::string_view exe_name);
void ParsePlainConfig(std::string_view text, Config& out);
[[nodiscard]] Config LoadConfig(const std::filesystem::path& exe_dir,
                                const std::filesystem::path& cfg_dir,
                                const std::filesystem::path& explicit_path = {});

}
