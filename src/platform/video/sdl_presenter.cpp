#include "base/log.h"
#include "base/strings.h"

#include "platform/video/psx_raster.h"
#include "platform/video/sdl_video_internal.h"
#include "platform/video/video.h"
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_pixels.h>
#include <SDL3/SDL_rect.h>
#include <SDL3/SDL_render.h>
#include <SDL3/SDL_video.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace host
{
namespace sdl_presenter_detail
{
namespace
{

#ifdef __ANDROID__
constexpr int kMaxPresentFailures = 30;
#else
constexpr int kMaxPresentFailures = 1;
#endif

bool IsOpenGlDriver(std::string_view driver) noexcept
{
    return driver == "opengles2" || driver == "opengl";
}

class SdlRendererVideo final : public PsxRasterizer
{
public:
    SdlRendererVideo(SDL_Window* window, std::string driver_name)
        : m_window(window), m_driver_name(std::move(driver_name))
    {
    }

    bool RecreateRenderer();
    void Present(bool flush = true) override;

    [[nodiscard]] std::string_view RendererName() const noexcept override
    {
        return IsOpenGlDriver(m_driver_name) ? "opengles" : "software";
    }

    [[nodiscard]] bool IsDriverVsyncActive() const noexcept override { return m_vsync_active; }

    void OnSurfaceLost() noexcept override
    {
        m_surface_lost.store(true, std::memory_order_release);
    }

    void OnSurfaceRestored() noexcept override
    {
        m_surface_lost.store(false, std::memory_order_release);
    }

    [[nodiscard]] bool NeedsQuit() const noexcept override { return m_needs_quit; }

private:
    bool RecreateTexture();
    bool RenderFrame();

    std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> m_renderer{nullptr,
                                                                             SDL_DestroyRenderer};
    std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)> m_texture{nullptr,
                                                                          SDL_DestroyTexture};
    SDL_Window* m_window = nullptr;
    std::string m_driver_name;
    std::atomic<bool> m_surface_lost{false};
    bool m_vsync_active = false;
    bool m_needs_quit = false;
    bool m_present_warned = false;
    int m_consecutive_failures = 0;
};

bool SdlRendererVideo::RecreateTexture()
{
    if (!m_renderer)
    {
        return false;
    }
    m_texture.reset(SDL_CreateTexture(m_renderer.get(), SDL_PIXELFORMAT_XRGB8888,
                                      SDL_TEXTUREACCESS_STREAMING, 640, 480));
    if (!m_texture || !SDL_SetTextureScaleMode(m_texture.get(), SDL_SCALEMODE_NEAREST))
    {
        m_texture.reset();
        return false;
    }
    return true;
}

bool SdlRendererVideo::RecreateRenderer()
{
    m_texture.reset();
    m_renderer.reset();
    m_vsync_active = false;
    if (m_window == nullptr)
    {
        return false;
    }
    m_renderer.reset(SDL_CreateRenderer(m_window, m_driver_name.c_str()));
    if (!m_renderer)
    {
        return false;
    }
    const char* actual = SDL_GetRendererName(m_renderer.get());
    if (IsOpenGlDriver(m_driver_name) && actual != nullptr &&
        std::string_view(actual) == "software")
    {
        m_renderer.reset();
        return SDL_SetError("SDL %s renderer fell back to software", m_driver_name.c_str());
    }
    m_vsync_active = SDL_SetRenderVSync(m_renderer.get(), 1);
    if (!RecreateTexture())
    {
        m_vsync_active = false;
        m_renderer.reset();
        return false;
    }
    return true;
}

bool SdlRendererVideo::RenderFrame()
{
    if (!m_renderer || !SDL_RenderClear(m_renderer.get()))
    {
        return false;
    }
    const psx::FrameInfo info = GetFrameInfo();
    if (info.display_on && info.display_w > 0 && info.display_h > 0)
    {
        const SDL_Rect area{0, 0, info.display_w, info.display_h};
        void* buffer = nullptr;
        int pitch = 0;
        if (!SDL_LockTexture(m_texture.get(), &area, &buffer, &pitch))
        {
            return false;
        }
        ScanoutXrgb8888(static_cast<std::uint32_t*>(buffer), pitch);
        SDL_UnlockTexture(m_texture.get());
        int out_w = 0;
        int out_h = 0;
        if (!SDL_GetCurrentRenderOutputSize(m_renderer.get(), &out_w, &out_h))
        {
            return false;
        }
        if (out_w > 0 && out_h > 0)
        {
            const PresentLayout layout = ComputePresentLayout(
                out_w, out_h, {0, 0, info.display_w, info.display_h}, DisplayAspect());
            const SDL_FRect src{0.0F, 0.0F, static_cast<float>(info.display_w),
                                static_cast<float>(info.display_h)};
            const SDL_FRect dst{static_cast<float>(layout.dst.x), static_cast<float>(layout.dst.y),
                                static_cast<float>(layout.dst.w), static_cast<float>(layout.dst.h)};
            if (!SDL_RenderTexture(m_renderer.get(), m_texture.get(), &src, &dst))
            {
                return false;
            }
        }
    }
    return SDL_RenderPresent(m_renderer.get());
}

void SdlRendererVideo::Present(bool /*flush*/)
{
    if (!m_renderer || m_surface_lost.load(std::memory_order_acquire) ||
        (m_window != nullptr &&
         (SDL_GetWindowFlags(m_window) & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)) != 0U))
    {
        return;
    }
    const bool ok = RenderFrame() || [&]
    {
        if (!m_present_warned)
        {
            m_present_warned = true;
            core::Log::Warn("video", "Renderer {} present failed ({}); attempting recovery",
                            RendererName(), SDL_GetError());
        }
        return (RecreateTexture() && RenderFrame()) || (RecreateRenderer() && RenderFrame());
    }();
    if (ok)
    {
        m_present_warned = false;
        m_consecutive_failures = 0;
    }
    else if (++m_consecutive_failures >= kMaxPresentFailures)
    {
        core::Log::Error("video", "Renderer {} presentation failed persistently: {}",
                         RendererName(), SDL_GetError());
        m_needs_quit = true;
    }
}

}
}

bool ParseRendererMode(std::string_view text, RendererMode& out) noexcept
{
    static constexpr std::array<std::pair<std::string_view, RendererMode>, 6> kAliases = {{
        {"auto", RendererMode::Auto},
        {"vulkan", RendererMode::Vulkan},
        {"opengles", RendererMode::OpenGLES},
        {"gles", RendererMode::OpenGLES},
        {"opengl", RendererMode::OpenGLES},
        {"software", RendererMode::Software},
    }};
    const std::string_view trimmed = core::TrimAscii(text);
    for (const auto& [name, mode] : kAliases)
    {
        if (core::EqualsIgnoreCaseAscii(trimmed, name))
        {
            out = mode;
            return true;
        }
    }
    return false;
}

std::unique_ptr<IHostVideo> CreateSdlRendererVideo(SDL_Window* window, const char* driver_name,
                                                   std::string& error_out)
{
    error_out.clear();
    const char* driver =
        (driver_name != nullptr && driver_name[0] != '\0') ? driver_name : "software";
    if (window == nullptr && std::string_view(driver) != "software")
    {
        error_out = std::format("SDL renderer ({}) requires a window.", driver);
        return nullptr;
    }
    auto video = std::make_unique<sdl_presenter_detail::SdlRendererVideo>(window, driver);
    if (window != nullptr && !video->RecreateRenderer())
    {
        error_out = std::format("SDL renderer ({}) failed: {}", driver, SDL_GetError());
        return nullptr;
    }
    return video;
}

std::unique_ptr<IHostVideo> CreateSdlHostVideo(const SdlVideoInitOptions& opts,
                                               std::string& error_out)
{
    error_out.clear();
    const RendererFallbackPlan plan = ResolveRendererFallbackPlan(opts.requested);
    std::string combined;

    for (std::size_t i = 0U; i < plan.count; ++i)
    {
        std::string step_error;
        std::unique_ptr<IHostVideo> video;
        const RendererMode step = plan.steps[i];
        switch (step)
        {
        case RendererMode::Vulkan:
            video = CreateVulkanVideo(opts.window, opts.gpu_debug, step_error);
            break;
        case RendererMode::OpenGLES:
            video = CreateSdlRendererVideo(opts.window, "opengles2", step_error);
#ifndef __ANDROID__
            if (!video && opts.window != nullptr)
            {
                std::string gl_error;
                video = CreateSdlRendererVideo(opts.window, "opengl", gl_error);
                if (!video)
                {
                    step_error = std::format("{}; {}", step_error, gl_error);
                }
            }
#endif
            break;
        case RendererMode::Software:
        case RendererMode::Auto:
            video = CreateSdlRendererVideo(opts.window, "software", step_error);
            break;
        }
        if (video)
        {
            return video;
        }
        const std::string_view name = RendererModeName(step);
        if (i + 1U < plan.count)
        {
            core::Log::Warn("video", "Renderer {} unavailable ({}); falling back", name,
                            step_error);
        }
        combined += std::format("{}{}: {}", combined.empty() ? "" : "; ", name, step_error);
    }

    error_out = std::move(combined);
    return nullptr;
}

}
