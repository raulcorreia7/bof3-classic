#pragma once

#include "console/gpu/video.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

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

[[nodiscard]] constexpr std::pair<int, int>
DecodeDisplayResolution(const psx::VideoDisplayMode& mode) noexcept
{
    constexpr std::array<int, 4> kWidths = {256, 320, 512, 640};
    return {mode.horizontal_resolution_384 != 0U ? 384 : kWidths[mode.horizontal_resolution & 3U],
            mode.vertical_resolution != 0U ? 480 : 240};
}

[[nodiscard]] constexpr std::uint16_t PackTpageMode(const psx::VideoTexpageMode& mode) noexcept
{
    return static_cast<std::uint16_t>((mode.tex_x & 0xFU) | ((mode.tex_y & 1U) << 4U) |
                                      ((mode.semi_transparency & 3U) << 5U) |
                                      ((mode.bpp & 3U) << 7U));
}

[[nodiscard]] constexpr std::uint32_t PackTextureWindow(unsigned int mask_x, unsigned int mask_y,
                                                        unsigned int off_x,
                                                        unsigned int off_y) noexcept
{
    const std::uint32_t mx = 0xFFU & ~((mask_x & 0x1FU) << 3U);
    const std::uint32_t my = 0xFFU & ~((mask_y & 0x1FU) << 3U);
    const std::uint32_t ox = (off_x & mask_x & 0x1FU) << 3U;
    const std::uint32_t oy = (off_y & mask_y & 0x1FU) << 3U;
    return mx | (my << 8U) | (ox << 16U) | (oy << 24U);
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
