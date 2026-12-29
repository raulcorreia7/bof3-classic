#pragma once

#include "platform/window/host.h"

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
    bool fullscreen = false;
    bool retail_timing = false;
};

struct Options
{
    std::filesystem::path disc;
    std::filesystem::path config_path;
    std::filesystem::path save_dir;
    std::filesystem::path card1;
    std::filesystem::path card2;
    std::filesystem::path game_module;
    std::filesystem::path trace_path;
    std::optional<host::RendererMode> renderer;
    bool fullscreen = false;
    bool retail_timing = false;
    bool gpu_debug = false;
    bool version = false;
    bool build_info = false;
    bool help = false;
    bool invalid = false;
};

[[nodiscard]] Options ParseOptions(int argc, char** argv);
[[nodiscard]] std::string HelpText(std::string_view exe_name);
void ParsePlainConfig(std::string_view text, Config& out);
[[nodiscard]] std::string_view FindConfigName(const std::filesystem::path& dir);
[[nodiscard]] Config LoadConfig(const std::filesystem::path& exe_dir,
                                const std::filesystem::path& cfg_dir,
                                const std::filesystem::path& explicit_path = {});
void ApplyFaithfulDefaults(bool fullscreen, std::string_view title);

}
