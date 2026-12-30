#include "runtime/game_module_loader.h"

#include "base/os.h"

#include "runtime/game.h"
#include "runtime/game_module.h"

#include <cstring>
#include <filesystem>
#include <format>
#include <optional>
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

void* OpenNativeLibrary(const std::filesystem::path& path, std::string& error_out)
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
        error_out = std::format("LoadLibraryW failed (error {})", GetLastError());
    }
    return handle;
#elif defined(__unix__) || defined(__APPLE__)
    void* const handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (handle == nullptr)
    {
        const char* const err = dlerror();
        error_out = err != nullptr ? err : "dlopen failed";
    }
    return handle;
#else
    (void)path;
    error_out = "dynamic module loading is not supported on this platform";
    return nullptr;
#endif
}

GameModuleInitFn FindNativeInitSymbol(void* handle, const char* symbol, std::string& error_out)
{
#if defined(_WIN32)
    const FARPROC raw = GetProcAddress(static_cast<HMODULE>(handle), symbol);
    if (raw == nullptr)
    {
        error_out = std::format("GetProcAddress failed (error {})", GetLastError());
        return nullptr;
    }
    static_assert(sizeof(GameModuleInitFn) == sizeof(raw));
    return reinterpret_cast<GameModuleInitFn>(reinterpret_cast<std::uintptr_t>(raw));
#elif defined(__unix__) || defined(__APPLE__)
    (void)dlerror();
    void* const raw = dlsym(handle, symbol);
    if (raw == nullptr)
    {
        const char* const err = dlerror();
        error_out = err != nullptr ? err : "symbol not found";
        return nullptr;
    }
    static_assert(sizeof(GameModuleInitFn) == sizeof(raw));
    return reinterpret_cast<GameModuleInitFn>(reinterpret_cast<std::uintptr_t>(raw));
#else
    (void)handle;
    (void)symbol;
    error_out = "dynamic module loading is not supported on this platform";
    return nullptr;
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

LoadedGameModule::LoadedGameModule(void* handle, GameModuleDescriptor descriptor) noexcept
    : m_handle(handle), m_descriptor(descriptor)
{
}

LoadedGameModule::~LoadedGameModule()
{
    CloseNativeLibrary(m_handle);
}

LoadedGameModule::LoadedGameModule(LoadedGameModule&& other) noexcept
    : m_handle(std::exchange(other.m_handle, nullptr)),
      m_descriptor(std::exchange(other.m_descriptor, {}))
{
}

LoadedGameModule& LoadedGameModule::operator=(LoadedGameModule&& other) noexcept
{
    if (this != &other)
    {
        CloseNativeLibrary(m_handle);
        m_handle = std::exchange(other.m_handle, nullptr);
        m_descriptor = std::exchange(other.m_descriptor, {});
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
                                                       std::string& error_out)
{
    error_out.clear();
    const std::string utf8_path = PathToUtf8(path);

    std::string loader_err;
    void* const handle = OpenNativeLibrary(path, loader_err);
    if (handle == nullptr)
    {
        error_out = std::format(R"(failed to load game module "{}": {})", utf8_path,
                                loader_err.empty() ? "unknown error" : loader_err);
        return std::nullopt;
    }

    const GameModuleInitFn init_fn =
        FindNativeInitSymbol(handle, kGameModuleEntrySymbol, loader_err);
    if (init_fn == nullptr)
    {
        CloseNativeLibrary(handle);
        error_out = std::format(R"(game module "{}" missing entry symbol "{}": {})", utf8_path,
                                kGameModuleEntrySymbol,
                                loader_err.empty() ? "symbol not found" : loader_err);
        return std::nullopt;
    }

    GameModuleDescriptor descriptor{};
    if (!init_fn(&host, &descriptor))
    {
        CloseNativeLibrary(handle);
        error_out = std::format(R"(game module "{}" rejected host ABI (version {}))", utf8_path,
                                host.abi_version);
        return std::nullopt;
    }

    if (!ValidateDescriptor(path, host, descriptor, error_out))
    {
        CloseNativeLibrary(handle);
        return std::nullopt;
    }

    return LoadedGameModule(handle, descriptor);
}

}
