#pragma once

#include "console/gpu/video.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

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

struct RendererFallbackPlan
{
    std::array<RendererMode, 3> steps{};
    std::size_t count = 0U;
};

[[nodiscard]] constexpr RendererFallbackPlan ResolveRendererFallbackPlan(RendererMode mode) noexcept
{
    if (mode == RendererMode::Auto)
    {
        return {{{RendererMode::Vulkan, RendererMode::OpenGLES, RendererMode::Software}}, 3U};
    }
    RendererFallbackPlan plan{};
    plan.steps[0] = mode;
    plan.count = 1U;
    return plan;
}

[[nodiscard]] constexpr std::string_view RendererModeName(RendererMode mode) noexcept
{
    switch (mode)
    {
    case RendererMode::Auto:
        return "auto";
    case RendererMode::Vulkan:
        return "vulkan";
    case RendererMode::OpenGLES:
        return "opengles";
    case RendererMode::Software:
        return "software";
    }
    return "auto";
}

[[nodiscard]] bool ParseRendererMode(std::string_view text, RendererMode& out) noexcept;
[[nodiscard]] PresentLayout ComputePresentLayout(int win_w, int win_h, PresentRect full_src,
                                                 float display_aspect) noexcept;
[[nodiscard]] float ConsoleDisplayAspect(int width, int height, bool is_pal) noexcept;

class IHostVideo : public psx::IVideo
{
public:
    virtual void Present(bool flush = true) = 0;

    [[nodiscard]] virtual bool NeedsQuit() const noexcept { return false; }

    [[nodiscard]] virtual std::string_view RendererName() const noexcept = 0;

    [[nodiscard]] virtual bool IsDriverVsyncActive() const noexcept { return false; }

    virtual void OnSurfaceLost() {}

    virtual void OnSurfaceRestored() {}
};

}
