#pragma once

#include "platform/video/video.h"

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

[[nodiscard]] std::unique_ptr<IHostVideo> CreateSdlHostVideo(const SdlVideoInitOptions& opts,
                                                             std::string& error_out);
[[nodiscard]] std::unique_ptr<IHostVideo> CreateVulkanVideo(SDL_Window* window, bool gpu_debug,
                                                            std::string& error_out);
[[nodiscard]] std::unique_ptr<IHostVideo>
CreateSdlRendererVideo(SDL_Window* window, const char* driver_name, std::string& error_out);

}
