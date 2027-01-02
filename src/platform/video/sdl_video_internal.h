#pragma once

#include "console/gpu/video.h"
#include "platform/video/video.h"

#include <expected>
#include <memory>
#include <string>

struct SDL_Window;

namespace host
{

struct SdlVideoInitOptions
{
    SDL_Window* window = nullptr;
    RendererMode requested = RendererMode::Auto;
    bool gpu_debug = false;
};

[[nodiscard]] std::expected<std::unique_ptr<psx::Video>, std::string>
CreateSdlHostVideo(const SdlVideoInitOptions& opts);
[[nodiscard]] std::expected<std::unique_ptr<psx::Video>, std::string>
CreateVulkanVideo(SDL_Window* window, bool gpu_debug);
[[nodiscard]] std::expected<std::unique_ptr<psx::Video>, std::string>
CreateSdlRendererVideo(SDL_Window* window, const char* driver_name);

}
