#pragma once

#include "console/gpu/video.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

struct SDL_Window;

namespace host
{

struct PresentRect
{
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;

    [[nodiscard]] constexpr bool operator==(const PresentRect&) const noexcept = default;
};

struct PresentLayout
{
    PresentRect src{};
    PresentRect dst{};

    [[nodiscard]] constexpr bool operator==(const PresentLayout&) const noexcept = default;
};

enum class RendererMode : std::uint8_t
{
    Auto,
    Vulkan,
    OpenGLES,
    Software,
};

enum class RendererFallbackStep : std::uint8_t
{
    Vulkan,
    OpenGLES,
    Software,
};

struct RendererFallbackPlan
{
    std::array<RendererFallbackStep, 3> steps{};
    std::size_t count = 0U;
};

[[nodiscard]] constexpr RendererFallbackPlan ResolveRendererFallbackPlan(RendererMode mode) noexcept
{
    RendererFallbackPlan plan{};
    auto push = [&plan](RendererFallbackStep step) noexcept { plan.steps[plan.count++] = step; };
    switch (mode)
    {
    case RendererMode::Auto:
        push(RendererFallbackStep::Vulkan);
        push(RendererFallbackStep::OpenGLES);
        push(RendererFallbackStep::Software);
        break;
    case RendererMode::Vulkan:
        push(RendererFallbackStep::Vulkan);
        break;
    case RendererMode::OpenGLES:
        push(RendererFallbackStep::OpenGLES);
        break;
    case RendererMode::Software:
        push(RendererFallbackStep::Software);
        break;
    }
    return plan;
}

[[nodiscard]] bool ParseRendererMode(std::string_view value, RendererMode& out) noexcept;
[[nodiscard]] PresentLayout ComputePresentLayout(int win_w, int win_h, PresentRect full_src,
                                                 float display_aspect) noexcept;
[[nodiscard]] float ConsoleDisplayAspect(int disp_horiz, int disp_v_lines, bool is_pal) noexcept;

class IHostVideo : public psx::IVideo
{
public:
    virtual void Present(bool flush_pending = true) = 0;
    [[nodiscard]] virtual std::string_view RendererName() const noexcept = 0;

    virtual void OnResize(int /*width*/, int /*height*/) {}

    virtual void OnDisplayChanged() {}

    virtual void OnBeforeSurfaceChange() {}

    virtual void OnLifecycle(bool /*in_background*/) noexcept {}

    [[nodiscard]] virtual bool NeedsQuit() const noexcept { return false; }
};

struct VideoInitOptions
{
    SDL_Window* window = nullptr;
    bool headless = false;
    bool gpu_debug = false;
    RendererMode mode = RendererMode::Auto;
};

[[nodiscard]] std::unique_ptr<IHostVideo> CreateVideoBackend(const VideoInitOptions& options,
                                                             std::string& error_out);
[[nodiscard]] std::unique_ptr<IHostVideo> CreateVulkanVideo(const VideoInitOptions& options,
                                                            std::string& error_out);
[[nodiscard]] std::unique_ptr<IHostVideo>
CreateSdlRendererVideo(SDL_Window* window, const char* renderer_driver, std::string& error_out);

}
