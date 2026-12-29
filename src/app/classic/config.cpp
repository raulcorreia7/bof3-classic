#include "app/classic/config.h"

#include "base/fs.h"
#include "base/strings.h"

#include "platform/window/host.h"

#include <array>
#include <cstddef>
#include <filesystem>
#include <format>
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

constexpr std::array<BoolFlag, 6> kBoolFlags = {{
    {"--help", "-h", &Options::help},
    {"--version", "-v", &Options::version},
    {"--build-info", {}, &Options::build_info},
    {"--fullscreen", "-f", &Options::fullscreen},
    {"--retail-timing", {}, &Options::retail_timing},
    {"--gpu-debug", {}, &Options::gpu_debug},
}};

constexpr std::array<PathFlag, 7> kPathFlags = {{
    {"--disc", &Options::disc},
    {"--config", &Options::config_path},
    {"--save-dir", &Options::save_dir},
    {"--card1", &Options::card1},
    {"--card2", &Options::card2},
    {"--game-module", &Options::game_module},
    {"--trace", &Options::trace_path},
}};

struct CfgPathField
{
    std::string_view key;
    std::filesystem::path Config::* field;
};

constexpr std::array<CfgPathField, 4> kCfgPaths = {{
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
        if (value.empty())
        {
            invalid = true;
        }
        return true;
    }
    return false;
}

std::string_view Unquote(std::string_view val) noexcept
{
    const bool quoted = val.size() >= 2U && (val.front() == '"' || val.front() == '\'') &&
                        val.back() == val.front();
    return quoted ? val.substr(1U, val.size() - 2U) : val;
}

void ApplyBool(std::string_view raw, bool& out)
{
    const std::string v = core::LowerAscii(raw);
    if (v == "1" || v == "true" || v == "yes" || v == "on")
    {
        out = true;
    }
    else if (v == "0" || v == "false" || v == "no" || v == "off")
    {
        out = false;
    }
}

void ApplyConfigEntry(std::string_view key, std::string_view val, Config& out)
{
    for (const CfgPathField& entry : kCfgPaths)
    {
        if (key == entry.key)
        {
            out.*(entry.field) = Unquote(val);
            return;
        }
    }
    if (key == "renderer")
    {
        host::RendererMode mode = host::RendererMode::Auto;
        if (host::ParseRendererMode(Unquote(val), mode))
        {
            out.renderer = mode;
        }
    }
    else if (key == "fullscreen")
    {
        ApplyBool(val, out.fullscreen);
    }
    else if (key == "retail_timing")
    {
        ApplyBool(val, out.retail_timing);
    }
}

void ReadConfigFile(const std::filesystem::path& path, Config& out)
{
    if (const auto bytes = core::ReadFileBytes(path))
    {
        ParsePlainConfig({reinterpret_cast<const char*>(bytes->data()), bytes->size()}, out);
    }
}

}

Options ParseOptions(int argc, char** argv)
{
    Options opt;
    const std::span<char*> args(argv, argc > 0 ? static_cast<std::size_t>(argc) : 0U);
    for (std::size_t i = 1U; i < args.size(); ++i)
    {
        const std::string_view arg(args[i]);
        bool handled = false;
        for (const BoolFlag& flag : kBoolFlags)
        {
            if (arg == flag.long_name || (!flag.short_name.empty() && arg == flag.short_name))
            {
                opt.*(flag.field) = true;
                handled = true;
                break;
            }
        }
        if (handled)
        {
            continue;
        }
        std::string_view value;
        for (const PathFlag& flag : kPathFlags)
        {
            if (MatchValue(args, i, flag.name, value, opt.invalid))
            {
                if (!value.empty())
                {
                    opt.*(flag.field) = value;
                }
                handled = true;
                break;
            }
        }
        if (handled)
        {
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
        "  --game-module PATH   Path to the compiled game module library\n"
        "  --renderer MODE      Graphics mode: auto, vulkan, opengles, or software\n"
        "  -f, --fullscreen     Start in fullscreen mode (press F11 or Alt+Enter to toggle)\n"
        "  --retail-timing      Keep original PlayStation title-screen loading speed\n"
        "  --gpu-debug          Turn on extra graphics diagnostics for troubleshooting\n"
        "  --trace PATH         Write a frame and audio timing log to PATH\n"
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

void ParsePlainConfig(std::string_view text, Config& out)
{
    for (std::size_t pos = 0U; pos < text.size();)
    {
        const std::size_t nl = text.find('\n', pos);
        std::string_view line = text.substr(pos, nl == std::string_view::npos ? nl : nl - pos);
        pos = nl == std::string_view::npos ? text.size() : nl + 1U;
        line = line.substr(0, line.find('#'));
        const std::size_t eq = line.find('=');
        if (eq != std::string_view::npos)
        {
            ApplyConfigEntry(core::LowerAscii(core::TrimAscii(line.substr(0, eq))),
                             core::TrimAscii(line.substr(eq + 1U)), out);
        }
    }
}

std::string_view FindConfigName(const std::filesystem::path& dir)
{
    std::error_code ec;
    return (!dir.empty() && std::filesystem::is_regular_file(dir / "classic.cfg", ec))
               ? std::string_view("classic.cfg")
               : std::string_view{};
}

Config LoadConfig(const std::filesystem::path& exe_dir, const std::filesystem::path& cfg_dir,
                  const std::filesystem::path& explicit_path)
{
    Config cfg;
    if (!explicit_path.empty())
    {
        ReadConfigFile(explicit_path, cfg);
        return cfg;
    }
    for (const auto& dir : {exe_dir, cfg_dir})
    {
        if (const auto name = FindConfigName(dir); !name.empty())
        {
            ReadConfigFile(dir / name, cfg);
            break;
        }
    }
    return cfg;
}

void ApplyFaithfulDefaults(bool fullscreen, std::string_view title)
{
    const std::string title_str(title);
    host::SetHeadlessMode(false);
    host::SetWindowTitle(title_str.c_str());
    if (fullscreen)
    {
        host::SetFullscreen(true);
    }
}

}
