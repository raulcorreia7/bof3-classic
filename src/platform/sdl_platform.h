#pragma once

#include "platform/platform.h"

#include <expected>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

union SDL_Event;

namespace host
{

[[nodiscard]] bool RequestsQuit(const SDL_Event& event) noexcept;

[[nodiscard]] std::expected<std::unique_ptr<Platform>, std::string>
CreateSdlPlatform(const PlatformConfig& cfg);

void ShowErrorDialog(std::string_view title, std::string_view message);
[[nodiscard]] std::filesystem::path PickDiscDialog(std::string_view title);
[[nodiscard]] std::filesystem::path ExecutableDir();
[[nodiscard]] std::filesystem::path ResolveConfigDir(std::string_view config_name);

}
