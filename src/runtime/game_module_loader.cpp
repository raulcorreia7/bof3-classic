#include "runtime/game_module_loader.h"

#include "base/os.h"

#include "runtime/game.h"
#include "runtime/game_module.h"

#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace machine
{
namespace
{

std::string PathToUtf8(const std::filesystem::path& path)
{
    const std::u8string utf8 = path.u8string();
    return {reinterpret_cast<const char*>(utf8.data()), utf8.size()};
}

bool ValidateDescriptor(const std::filesystem::path& path, const GameModuleHost& host,
                        const GameModuleDescriptor& desc, std::string& error_out)
{
    const std::string display = PathToUtf8(path);
    if (desc.magic != kGameModuleMagic)
    {
        error_out = std::format(R"(game module "{}" magic mismatch (expected {:#x}, got {:#x}))",
                                display, kGameModuleMagic, desc.magic);
        return false;
    }
    if (desc.abi_version != kGameModuleAbiVersion)
    {
        error_out = std::format(R"(game module "{}" ABI version mismatch (expected {}, got {}))",
                                display, kGameModuleAbiVersion, desc.abi_version);
        return false;
    }
    if (desc.struct_size != sizeof(GameModuleDescriptor) || desc.game_struct_size != sizeof(Game))
    {
        error_out = std::format(R"(game module "{}" ABI layout mismatch)", display);
        return false;
    }
    if (desc.module_id != host.module_id)
    {
        error_out = std::format(R"(game module "{}" id mismatch (expected "{}", got "{}"))",
                                display, host.module_id, desc.module_id);
        return false;
    }
    if (desc.module_version.empty())
    {
        error_out = std::format(R"(game module "{}" reported empty module_version)", display);
        return false;
    }
    if (desc.game == nullptr || desc.game->main == nullptr || desc.game->on_boot == nullptr ||
        desc.is_loading_title == nullptr)
    {
        error_out = std::format(R"(game module "{}" returned incomplete callbacks)", display);
        return false;
    }
    return true;
}

}

std::string DefaultGameModuleFilename()
{
#if defined(_WIN32)
    constexpr std::string_view kSuffix = ".dll";
#elif defined(__APPLE__) && defined(__MACH__)
    constexpr std::string_view kSuffix = ".dylib";
#else
    constexpr std::string_view kSuffix = ".so";
#endif
    return std::string("game").append(kSuffix);
}

LoadedGameModule::LoadedGameModule(void* handle, SharedLibraryOps ops,
                                   GameModuleDescriptor descriptor,
                                   std::filesystem::path path) noexcept
    : m_handle(handle), m_ops(ops), m_descriptor(descriptor), m_path(std::move(path))
{
}

LoadedGameModule::~LoadedGameModule()
{
    if (m_handle != nullptr && m_ops.close != nullptr)
    {
        m_ops.close(m_handle);
    }
}

LoadedGameModule::LoadedGameModule(LoadedGameModule&& other) noexcept
    : m_handle(other.m_handle), m_ops(other.m_ops), m_descriptor(other.m_descriptor),
      m_path(std::move(other.m_path))
{
    other.m_handle = nullptr;
    other.m_ops = {};
    other.m_descriptor = {};
}

LoadedGameModule& LoadedGameModule::operator=(LoadedGameModule&& other) noexcept
{
    if (this != &other)
    {
        if (m_handle != nullptr && m_ops.close != nullptr)
        {
            m_ops.close(m_handle);
        }
        m_handle = other.m_handle;
        m_ops = other.m_ops;
        m_descriptor = other.m_descriptor;
        m_path = std::move(other.m_path);
        other.m_handle = nullptr;
        other.m_ops = {};
        other.m_descriptor = {};
    }
    return *this;
}

std::filesystem::path LoadedGameModule::ResolvePath(const std::filesystem::path& exe_dir,
                                                    const std::filesystem::path& explicit_path)
{
    if (!explicit_path.empty())
    {
        return explicit_path;
    }
    if (const char* override_path = core::GetEnv("BOF3_GAME_MODULE");
        override_path != nullptr && override_path[0] != '\0')
    {
        return {override_path};
    }
    const std::string filename = DefaultGameModuleFilename();
    return exe_dir.empty() ? std::filesystem::path(filename) : exe_dir / filename;
}

std::optional<LoadedGameModule> LoadedGameModule::Load(const std::filesystem::path& path,
                                                       const GameModuleHost& host,
                                                       const SharedLibraryOps& ops,
                                                       std::string& error_out)
{
    error_out.clear();
    const std::string utf8_path = PathToUtf8(path);
    if (ops.open == nullptr || ops.find_function == nullptr || ops.close == nullptr)
    {
        error_out = "shared library loader callbacks are not configured";
        return std::nullopt;
    }

    std::string loader_err;
    void* const handle = ops.open(path, loader_err);
    if (handle == nullptr)
    {
        error_out = std::format(R"(failed to load game module "{}": {})", utf8_path,
                                loader_err.empty() ? "unknown error" : loader_err);
        return std::nullopt;
    }

    const SharedLibraryOps::FunctionPtr raw_entry =
        ops.find_function(handle, kGameModuleEntrySymbol, loader_err);
    if (raw_entry == nullptr)
    {
        ops.close(handle);
        error_out = std::format(R"(game module "{}" missing entry symbol "{}": {})", utf8_path,
                                kGameModuleEntrySymbol,
                                loader_err.empty() ? "symbol not found" : loader_err);
        return std::nullopt;
    }

    auto init_fn = reinterpret_cast<GameModuleInitFn>(raw_entry);
    GameModuleDescriptor descriptor{};
    if (!init_fn(&host, &descriptor))
    {
        ops.close(handle);
        error_out = std::format(R"(game module "{}" rejected host ABI (version {}))", utf8_path,
                                host.abi_version);
        return std::nullopt;
    }

    if (!ValidateDescriptor(path, host, descriptor, error_out))
    {
        ops.close(handle);
        return std::nullopt;
    }

    return LoadedGameModule(handle, ops, descriptor, path);
}

}
