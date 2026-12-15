#pragma once

#include "runtime/game_module.h"

#include <filesystem>
#include <optional>
#include <string>

namespace machine
{

struct SharedLibraryOps
{
    using FunctionPtr = void (*)();

    void* (*open)(const std::filesystem::path& path, std::string& error_out) = nullptr;
    FunctionPtr (*find_function)(void* handle, const char* symbol_name,
                                 std::string& error_out) = nullptr;
    void (*close)(void* handle) noexcept = nullptr;
};

[[nodiscard]] std::string DefaultGameModuleFilename();

class LoadedGameModule
{
public:
    LoadedGameModule() = default;
    ~LoadedGameModule();

    LoadedGameModule(const LoadedGameModule&) = delete;
    LoadedGameModule& operator=(const LoadedGameModule&) = delete;
    LoadedGameModule(LoadedGameModule&& other) noexcept;
    LoadedGameModule& operator=(LoadedGameModule&& other) noexcept;

    [[nodiscard]] static std::filesystem::path ResolvePath(const std::filesystem::path& exe_dir);

    [[nodiscard]] static std::optional<LoadedGameModule> Load(const std::filesystem::path& path,
                                                              const GameModuleHost& host,
                                                              const SharedLibraryOps& ops,
                                                              std::string& error_out);

    [[nodiscard]] const GameModuleDescriptor& Descriptor() const noexcept { return m_descriptor; }

    [[nodiscard]] const Game& GameDescriptor() const noexcept { return *m_descriptor.game; }

    [[nodiscard]] const std::filesystem::path& Path() const noexcept { return m_path; }

    [[nodiscard]] bool IsLoadingTitle() const noexcept
    {
        return m_descriptor.is_loading_title != nullptr && m_descriptor.is_loading_title();
    }

private:
    LoadedGameModule(void* handle, SharedLibraryOps ops, GameModuleDescriptor descriptor,
                     std::filesystem::path path) noexcept;

    void* m_handle = nullptr;
    SharedLibraryOps m_ops{};
    GameModuleDescriptor m_descriptor{};
    std::filesystem::path m_path{};
};

}
