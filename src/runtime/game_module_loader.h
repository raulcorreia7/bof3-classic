#pragma once

#include "runtime/game_module.h"

#include <expected>
#include <filesystem>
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

    [[nodiscard]] static std::expected<LoadedGameModule, std::string>
    Load(const std::filesystem::path& path, const GameModuleHost& host);

    [[nodiscard]] explicit operator bool() const noexcept
    {
        return handle_ != nullptr && descriptor_.game != nullptr;
    }

    [[nodiscard]] const Game& GameDescriptor() const noexcept { return *descriptor_.game; }

    [[nodiscard]] bool IsLoadingTitle() const noexcept
    {
        return descriptor_.is_loading_title != nullptr && descriptor_.is_loading_title();
    }

private:
    LoadedGameModule(void* handle, GameModuleDescriptor descriptor) noexcept;

    void* handle_ = nullptr;
    GameModuleDescriptor descriptor_{};
};

}
