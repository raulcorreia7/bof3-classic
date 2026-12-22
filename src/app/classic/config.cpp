#include "app/classic/config.h"

#include "base/fs.h"
#include "base/strings.h"
#include "console/cdrom/cd.h"

#include "platform/window/host.h"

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
    if (key == "disc")
    {
        out.disc = Unquote(val);
    }
    else if (key == "card1")
    {
        out.card1 = Unquote(val);
    }
    else if (key == "card2")
    {
        out.card2 = Unquote(val);
    }
    else if (key == "fullscreen")
    {
        ApplyBool(val, out.fullscreen);
    }
    else if (key == "fast_forward_audio")
    {
        const std::string v = core::LowerAscii(Unquote(val));
        if (v == "pitch_shift")
        {
            out.fast_forward_audio = 1;
        }
        else if (v == "mute")
        {
            out.fast_forward_audio = 2;
        }
        else
        {
            out.fast_forward_audio = 0;
        }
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
        if (arg == "-h" || arg == "--help")
        {
            opt.help = true;
        }
        else if (arg == "--version")
        {
            opt.version = true;
        }
        else if (arg == "--build-info")
        {
            opt.build_info = true;
        }
        else if (arg == "--fullscreen")
        {
            opt.fullscreen = true;
        }
        else if (arg.starts_with("--renderer="))
        {
            host::RendererMode mode = host::RendererMode::Auto;
            if (host::ParseRendererMode(arg.substr(std::string_view("--renderer=").size()), mode))
            {
                opt.renderer = mode;
            }
            else
            {
                opt.invalid = true;
            }
        }
        else if (arg == "--renderer")
        {
            host::RendererMode mode = host::RendererMode::Auto;
            if (i + 1U < args.size())
            {
                ++i;
                if (host::ParseRendererMode(args[i], mode))
                {
                    opt.renderer = mode;
                }
                else
                {
                    opt.invalid = true;
                }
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
        "Usage: {} [DISC] [--fullscreen] [--renderer=MODE] [--version] [--build-info] [--help]\n\n"
        "Faithful PlayStation 1 port of Breath of Fire III.\n\n"
        "Arguments:\n"
        "  DISC             .cue, raw .bin data track or extracted disc folder\n"
        "  --fullscreen     Start in fullscreen (toggle: F11 / Alt+Enter)\n"
        "  --renderer=MODE  Video backend: auto, vulkan, opengles, gles, opengl or software\n"
        "  --version        Print version, commit and build type\n"
        "  --build-info     Print version, full commit, build type, compiler and target\n"
        "  -h, --help       Show this help\n\n"
        "Environment:\n"
        "  BOF3_RENDERER    auto (Vulkan -> OpenGL ES/OpenGL -> software), vulkan,\n"
        "                   opengles, gles, opengl or software\n",
        exe_name);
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
    for (const auto* name : {"classic.cfg", "chocolate.cfg"})
    {
        if (!dir.empty() && std::filesystem::is_regular_file(dir / name, ec))
        {
            return name;
        }
    }
    return {};
}

Config LoadConfig(const std::filesystem::path& exe_dir, const std::filesystem::path& cfg_dir)
{
    Config cfg;
    for (const auto& dir : {exe_dir, cfg_dir})
    {
        if (const auto name = FindConfigName(dir); !name.empty())
        {
            if (const auto bytes = core::ReadFileBytes(dir / name))
            {
                ParsePlainConfig({reinterpret_cast<const char*>(bytes->data()), bytes->size()},
                                 cfg);
            }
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
    psx::SetFastCdLoad(false);
    if (fullscreen)
    {
        host::SetFullscreen(true);
    }
}

}
