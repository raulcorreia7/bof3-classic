#include "runtime/game_module_loader.h"

#include "base/os.h"
#include "runtime/game.h"
#include "runtime/game_module.h"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <utility>

#if defined(_WIN32)
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
#elif defined(__unix__) || defined(__APPLE__)
  #include <dlfcn.h>
#endif

namespace machine
{
namespace
{

std::string PathToUtf8(const std::filesystem::path& path)
{
    const std::u8string utf8 = path.u8string();
    return {reinterpret_cast<const char*>(utf8.data()), utf8.size()};
}

std::expected<void*, std::string> OpenNativeLibrary(const std::filesystem::path& path)
{
#if defined(_WIN32)
    DWORD prev_mode = 0;
    const BOOL changed = SetThreadErrorMode(
        SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX, &prev_mode);
    HMODULE handle = LoadLibraryW(path.c_str());
    if (changed != 0)
    {
        SetThreadErrorMode(prev_mode, nullptr);
    }
    if (handle == nullptr)
    {
        return std::unexpected(std::format("LoadLibraryW failed (error {})", GetLastError()));
    }
    return handle;
#elif defined(__unix__) || defined(__APPLE__)
    void* const handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (handle == nullptr)
    {
        const char* const err = dlerror();
        return std::unexpected(err != nullptr ? err : "dlopen failed");
    }
    return handle;
#else
    (void)path;
    return std::unexpected("dynamic module loading is not supported on this platform");
#endif
}

std::expected<GameModuleInitFn, std::string> FindNativeInitSymbol(void* handle, const char* symbol)
{
#if defined(_WIN32)
    const FARPROC raw = GetProcAddress(static_cast<HMODULE>(handle), symbol);
    if (raw == nullptr)
    {
        return std::unexpected(std::format("GetProcAddress failed (error {})", GetLastError()));
    }
    static_assert(sizeof(GameModuleInitFn) == sizeof(raw));
    return reinterpret_cast<GameModuleInitFn>(reinterpret_cast<std::uintptr_t>(raw));
#elif defined(__unix__) || defined(__APPLE__)
    (void)dlerror();
    void* const raw = dlsym(handle, symbol);
    if (raw == nullptr)
    {
        const char* const err = dlerror();
        return std::unexpected(err != nullptr ? err : "symbol not found");
    }
    static_assert(sizeof(GameModuleInitFn) == sizeof(raw));
    return reinterpret_cast<GameModuleInitFn>(reinterpret_cast<std::uintptr_t>(raw));
#else
    (void)handle;
    (void)symbol;
    return std::unexpected("dynamic module loading is not supported on this platform");
#endif
}

void CloseNativeLibrary(void* handle) noexcept
{
    if (handle == nullptr)
    {
        return;
    }
#if defined(_WIN32)
    FreeLibrary(static_cast<HMODULE>(handle));
#elif defined(__unix__) || defined(__APPLE__)
    (void)dlclose(handle);
#else
    (void)handle;
#endif
}

std::expected<void, std::string> ValidateDescriptor(const std::filesystem::path& path,
                                                    const GameModuleHost& host,
                                                    const GameModuleDescriptor& desc)
{
    const std::string display = PathToUtf8(path);
    if (desc.magic != game_module_magic)
    {
        return std::unexpected(
            std::format(R"(game module "{}" magic mismatch (expected {:#x}, got {:#x}))", display,
                        game_module_magic, desc.magic));
    }
    if (desc.abi_version != game_module_abi_version)
    {
        return std::unexpected(
            std::format(R"(game module "{}" ABI version mismatch (expected {}, got {}))", display,
                        game_module_abi_version, desc.abi_version));
    }
    if (desc.struct_size != sizeof(GameModuleDescriptor) || desc.game_struct_size != sizeof(Game))
    {
        return std::unexpected(std::format(R"(game module "{}" ABI layout mismatch)", display));
    }
    if (desc.module_id != host.module_id)
    {
        return std::unexpected(
            std::format(R"(game module "{}" id mismatch (expected "{}", got "{}"))", display,
                        host.module_id, desc.module_id));
    }
    if (desc.module_version.empty())
    {
        return std::unexpected(
            std::format(R"(game module "{}" reported empty module_version)", display));
    }
    if (desc.game == nullptr || desc.game->main == nullptr || desc.game->on_boot == nullptr ||
        desc.is_loading_title == nullptr)
    {
        return std::unexpected(
            std::format(R"(game module "{}" returned incomplete callbacks)", display));
    }
    return {};
}

}

std::string DefaultGameModuleFilename()
{
#if defined(_WIN32)
    constexpr std::string_view suffix = ".dll";
#elif defined(__APPLE__) && defined(__MACH__)
    constexpr std::string_view suffix = ".dylib";
#else
    constexpr std::string_view suffix = ".so";
#endif
    return std::string("game").append(suffix);
}

LoadedGameModule::LoadedGameModule(void* handle, GameModuleDescriptor descriptor) noexcept
    : handle_(handle), descriptor_(descriptor)
{
}

LoadedGameModule::~LoadedGameModule()
{
    CloseNativeLibrary(handle_);
}

LoadedGameModule::LoadedGameModule(LoadedGameModule&& other) noexcept
    : handle_(std::exchange(other.handle_, nullptr)),
      descriptor_(std::exchange(other.descriptor_, {}))
{
}

LoadedGameModule& LoadedGameModule::operator=(LoadedGameModule&& other) noexcept
{
    if (this != &other)
    {
        CloseNativeLibrary(handle_);
        handle_ = std::exchange(other.handle_, nullptr);
        descriptor_ = std::exchange(other.descriptor_, {});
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

std::expected<LoadedGameModule, std::string>
LoadedGameModule::Load(const std::filesystem::path& path, const GameModuleHost& host)
{
    const std::string utf8_path = PathToUtf8(path);

    const auto handle = OpenNativeLibrary(path);
    if (!handle)
    {
        return std::unexpected(
            std::format(R"(failed to load game module "{}": {})", utf8_path,
                        handle.error().empty() ? "unknown error" : handle.error()));
    }

    const auto init_fn = FindNativeInitSymbol(*handle, game_module_entry_symbol);
    if (!init_fn)
    {
        CloseNativeLibrary(*handle);
        return std::unexpected(
            std::format(R"(game module "{}" missing entry symbol "{}": {})", utf8_path,
                        game_module_entry_symbol,
                        init_fn.error().empty() ? "symbol not found" : init_fn.error()));
    }

    GameModuleDescriptor descriptor{};
    if (!(*init_fn)(&host, &descriptor))
    {
        CloseNativeLibrary(*handle);
        return std::unexpected(std::format(R"(game module "{}" rejected host ABI (version {}))",
                                           utf8_path, host.abi_version));
    }

    if (const auto valid = ValidateDescriptor(path, host, descriptor); !valid)
    {
        CloseNativeLibrary(*handle);
        return std::unexpected(valid.error());
    }

    return LoadedGameModule(*handle, descriptor);
}

}
