#pragma once

#include "runtime/game_module.h"

#include <filesystem>
#include <optional>
#include <string>

namespace machine
{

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

    [[nodiscard]] static std::filesystem::path
    ResolvePath(const std::filesystem::path& exe_dir,
                const std::filesystem::path& explicit_path = {});

    [[nodiscard]] static std::optional<LoadedGameModule>
    Load(const std::filesystem::path& path, const GameModuleHost& host, std::string& error_out);

    [[nodiscard]] explicit operator bool() const noexcept
    {
        return m_handle != nullptr && m_descriptor.game != nullptr;
    }

    [[nodiscard]] const Game& GameDescriptor() const noexcept { return *m_descriptor.game; }

    [[nodiscard]] bool IsLoadingTitle() const noexcept
    {
        return m_descriptor.is_loading_title != nullptr && m_descriptor.is_loading_title();
    }

private:
    LoadedGameModule(void* handle, GameModuleDescriptor descriptor) noexcept;

    void* m_handle = nullptr;
    GameModuleDescriptor m_descriptor{};
};

}
