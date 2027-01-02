#include "app/config.h"

#include "app/build_info_git.h"
#include "base/fs.h"
#include "base/strings.h"
#include "platform/input/pad_input.h"
#include "platform/video/video.h"

#ifndef BOF3_VERSION
  #define BOF3_VERSION "0.0.0"
#endif

#ifndef BOF3_GIT_COMMIT
  #define BOF3_GIT_COMMIT "unknown"
#endif

#ifndef BOF3_GIT_COMMIT_FULL
  #define BOF3_GIT_COMMIT_FULL "unknown"
#endif

#ifndef BOF3_BUILD_TYPE
  #define BOF3_BUILD_TYPE "unknown"
#endif

#ifndef BOF3_COMPILER
  #define BOF3_COMPILER "unknown"
#endif

#ifndef BOF3_BUILD_TARGET
  #define BOF3_BUILD_TARGET "unknown"
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

namespace classic
{
namespace
{

struct BoolFlag
{
    std::string_view long_name;
    std::string_view short_name;
    bool Options::* field;
};

struct PathFlag
{
    std::string_view name;
    std::filesystem::path Options::* field;
};

struct CfgPathField
{
    std::string_view key;
    std::filesystem::path Config::* field;
};

constexpr std::array<BoolFlag, 6> bool_flags = {{
    {"--help", "-h", &Options::help},
    {"--version", "-v", &Options::version},
    {"--build-info", {}, &Options::build_info},
    {"--fullscreen", "-f", &Options::fullscreen},
    {"--classic-keys", {}, &Options::classic_keys},
    {"--gpu-debug", {}, &Options::gpu_debug},
}};

constexpr std::array<PathFlag, 6> path_flags = {{
    {"--disc", &Options::disc},
    {"--config", &Options::config_path},
    {"--save-dir", &Options::save_dir},
    {"--card1", &Options::card1},
    {"--card2", &Options::card2},
    {"--game-module", &Options::game_module},
}};

constexpr std::array<CfgPathField, 4> cfg_paths = {{
    {"disc", &Config::disc},
    {"save_dir", &Config::save_dir},
    {"card1", &Config::card1},
    {"card2", &Config::card2},
}};

bool MatchValue(std::span<char*> args, std::size_t& idx, std::string_view flag,
                std::string_view& value, bool& invalid) noexcept
{
    const std::string_view arg(args[idx]);
    if (arg == flag)
    {
        if (idx + 1U >= args.size() || args[idx + 1U][0] == '\0')
        {
            invalid = true;
            return true;
        }
        value = args[++idx];
        return true;
    }
    if (arg.size() > flag.size() && arg.starts_with(flag) && arg[flag.size()] == '=')
    {
        value = arg.substr(flag.size() + 1U);
        invalid = invalid || value.empty();
        return true;
    }
    return false;
}

std::string_view StripComment(std::string_view line) noexcept
{
    char quote = '\0';
    for (std::size_t i = 0U; i < line.size(); ++i)
    {
        const char ch = line[i];
        if (quote != '\0')
        {
            if (ch == quote)
            {
                quote = '\0';
            }
        }
        else if (ch == '"' || ch == '\'')
        {
            quote = ch;
        }
        else if (ch == '#')
        {
            return line.substr(0U, i);
        }
    }
    return line;
}

std::string_view Unquote(std::string_view val) noexcept
{
    const bool quoted = val.size() >= 2U && (val.front() == '"' || val.front() == '\'') &&
                        val.back() == val.front();
    return quoted ? val.substr(1U, val.size() - 2U) : val;
}

void ApplyBool(std::string_view raw, bool& out) noexcept
{
    const auto eq = [raw](std::string_view token) noexcept
    { return core::EqualsIgnoreCaseAscii(raw, token); };
    if (std::ranges::any_of(std::array{"1", "true", "yes", "on"}, eq))
    {
        out = true;
    }
    else if (std::ranges::any_of(std::array{"0", "false", "no", "off"}, eq))
    {
        out = false;
    }
}

}

const BuildInfo& GetBuildInfo() noexcept
{
    static constexpr BuildInfo info{
        .version = BOF3_VERSION,
        .git_commit = BOF3_GIT_COMMIT,
        .git_commit_full = BOF3_GIT_COMMIT_FULL,
        .build_type = BOF3_BUILD_TYPE,
        .compiler = BOF3_COMPILER,
        .target = BOF3_BUILD_TARGET,
    };
    return info;
}

std::string VersionText(std::string_view command)
{
    const BuildInfo& build = GetBuildInfo();
    return std::format("{} {} ({} {})\n", command, build.version, build.git_commit,
                       build.build_type);
}

std::string BuildInfoText(std::string_view command)
{
    const BuildInfo& build = GetBuildInfo();
    return std::format("{} {}\nCommit: {}\nBuild type: {}\nCompiler: {}\nTarget: {}\n", command,
                       build.version, build.git_commit_full, build.build_type, build.compiler,
                       build.target);
}

Options ParseOptions(int argc, char** argv)
{
    Options opt;
    const std::span<char*> args(argv, argc > 0 ? static_cast<std::size_t>(argc) : 0U);
    for (std::size_t i = 1U; i < args.size(); ++i)
    {
        const std::string_view arg(args[i]);
        if (const auto it = std::ranges::find_if(
                bool_flags, [arg](const BoolFlag& f)
                { return arg == f.long_name || (!f.short_name.empty() && arg == f.short_name); });
            it != bool_flags.end())
        {
            opt.*(it->field) = true;
            continue;
        }
        std::string_view value;
        if (const auto it =
                std::ranges::find_if(path_flags, [&](const PathFlag& f)
                                     { return MatchValue(args, i, f.name, value, opt.invalid); });
            it != path_flags.end())
        {
            if (!value.empty())
            {
                opt.*(it->field) = value;
            }
            continue;
        }
        if (MatchValue(args, i, "--renderer", value, opt.invalid))
        {
            host::RendererMode mode = host::RendererMode::Auto;
            if (!value.empty() && host::ParseRendererMode(value, mode))
            {
                opt.renderer = mode;
            }
            else
            {
                opt.invalid = true;
            }
        }
        else if (!arg.empty() && !arg.starts_with('-') && opt.disc.empty())
        {
            opt.disc = arg;
        }
        else
        {
            opt.invalid = true;
        }
    }
    return opt;
}

std::string HelpText(std::string_view exe_name)
{
    return std::format(
        "Usage: {} [OPTIONS] [DISC]\n\n"
        "Breath of Fire III Classic: faithful native port of the PlayStation original.\n\n"
        "Options:\n"
        "  --disc PATH          Path to your .cue file, .bin track, or extracted disc folder\n"
        "  --config PATH        Load settings from a specific classic.cfg file\n"
        "  --save-dir PATH      Folder where memory card files are stored\n"
        "  --card1 PATH         Path to memory card 1 file (.mcr)\n"
        "  --card2 PATH         Path to memory card 2 file (.mcr)\n"
        "  --game-module PATH   Path to the compiled game module library (dynamic builds)\n"
        "  --renderer MODE      Graphics mode: auto, vulkan, opengles, or software\n"
        "      --classic-keys   Use the classic emulator keyboard layout\n"
        "  -f, --fullscreen     Start in fullscreen mode (press F11 or Alt+Enter to toggle)\n"
        "  --gpu-debug          Turn on extra graphics diagnostics for troubleshooting\n"
        "  -v, --version        Show version, commit, and build type\n"
        "  --build-info         Show full build and compiler details\n"
        "  -h, --help           Show this help message\n\n"
        "Examples:\n"
        "  {} \"disc/Breath of Fire III (USA).cue\"\n"
        "  {} --disc \"C:\\Games\\BOF3\\Breath of Fire III (USA).cue\" --fullscreen\n\n"
        "If no disc path is given, the game looks in classic.cfg, the disc folder beside\n"
        "the executable, and the current folder, then opens a file picker on desktop.\n",
        exe_name, exe_name, exe_name);
}

namespace
{
void ApplyConfigField(Config& out, std::string_view key, std::string_view val)
{
    if (const auto it = std::ranges::find_if(cfg_paths, [key](const CfgPathField& e)
                                             { return core::EqualsIgnoreCaseAscii(key, e.key); });
        it != cfg_paths.end())
    {
        out.*(it->field) = Unquote(val);
    }
    else if (core::EqualsIgnoreCaseAscii(key, "renderer"))
    {
        host::RendererMode mode = host::RendererMode::Auto;
        if (host::ParseRendererMode(Unquote(val), mode))
        {
            out.renderer = mode;
        }
    }
    else if (core::EqualsIgnoreCaseAscii(key, "keymap"))
    {
        const auto layout = Unquote(val);
        if (core::EqualsIgnoreCaseAscii(layout, "classic"))
        {
            out.pad.keymap = host::Keymap::Classic;
        }
        else if (core::EqualsIgnoreCaseAscii(layout, "modern"))
        {
            out.pad.keymap = host::Keymap::Modern;
        }
    }
    else if (core::EqualsIgnoreCaseAscii(key, "confirm_cancel_swap"))
    {
        ApplyBool(val, out.pad.confirm_cancel_swap);
    }
    else if (core::EqualsIgnoreCaseAscii(key, "fullscreen"))
    {
        ApplyBool(val, out.fullscreen);
    }
}
}

void ParsePlainConfig(std::string_view text, Config& out)
{
    for (std::size_t pos = 0U; pos < text.size();)
    {
        const std::size_t nl = text.find('\n', pos);
        std::string_view line = text.substr(pos, nl == std::string_view::npos ? nl : nl - pos);
        pos = nl == std::string_view::npos ? text.size() : nl + 1U;
        line = StripComment(line);
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos)
        {
            continue;
        }
        const std::string_view key = core::TrimAscii(line.substr(0, eq));
        const std::string_view val = core::TrimAscii(line.substr(eq + 1U));
        ApplyConfigField(out, key, val);
    }
}

Config LoadConfig(const std::filesystem::path& exe_dir, const std::filesystem::path& cfg_dir,
                  const std::filesystem::path& explicit_path)
{
    Config cfg;
    std::filesystem::path path = explicit_path;
    if (path.empty())
    {
        std::error_code ec;
        for (const auto& dir : {exe_dir, cfg_dir})
        {
            const std::filesystem::path candidate = dir / "classic.cfg";
            if (!dir.empty() && std::filesystem::is_regular_file(candidate, ec))
            {
                path = candidate;
                break;
            }
        }
    }
    if (!path.empty())
    {
        if (const auto bytes = core::ReadFileBytes(path))
        {
            ParsePlainConfig({reinterpret_cast<const char*>(bytes->data()), bytes->size()}, cfg);
        }
    }
    return cfg;
}

}
