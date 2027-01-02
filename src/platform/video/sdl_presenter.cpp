#include "base/log.h"
#include "console/gpu/video.h"
#include "platform/video/psx_raster.h"
#include "platform/video/sdl_video_internal.h"
#include "platform/video/video.h"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_pixels.h>
#include <SDL3/SDL_rect.h>
#include <SDL3/SDL_render.h>
#include <SDL3/SDL_surface.h>
#include <SDL3/SDL_video.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace host
{
namespace
{

#ifdef __ANDROID__
constexpr int max_present_failures = 30;
#else
constexpr int max_present_failures = 1;
#endif

bool IsOpenGlDriver(std::string_view driver) noexcept
{
    return driver == "opengles2" || driver == "opengl";
}

class SdlRendererVideo final : public PsxRasterizer
{
public:
    SdlRendererVideo(SDL_Window* window, std::string driver_name)
        : window_(window), driver_name_(std::move(driver_name))
    {
    }

    bool RecreateRenderer()
    {
        texture_.reset();
        renderer_.reset(window_ != nullptr ? SDL_CreateRenderer(window_, driver_name_.c_str())
                                           : nullptr);
        vsync_active_ = false;
        if (!renderer_)
        {
            return false;
        }
        if (const char* actual = SDL_GetRendererName(renderer_.get());
            IsOpenGlDriver(driver_name_) && actual != nullptr &&
            std::string_view(actual) == "software")
        {
            renderer_.reset();
            return SDL_SetError("SDL %s renderer fell back to software", driver_name_.c_str());
        }
        vsync_active_ = SDL_SetRenderVSync(renderer_.get(), 1);
        if (!RecreateTexture())
        {
            vsync_active_ = false;
            renderer_.reset();
            return false;
        }
        return true;
    }

    void Present(bool /*flush*/ = true) override
    {
        if (!renderer_ || surface_lost_.load(std::memory_order_acquire) ||
            (window_ != nullptr &&
             (SDL_GetWindowFlags(window_) & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)) != 0U))
        {
            return;
        }
        const bool ok = RenderFrame() || [&]
        {
            if (!present_warned_)
            {
                present_warned_ = true;
                core::Log::Warn("video", "Renderer {} present failed ({}); attempting recovery",
                                RendererName(), SDL_GetError());
            }
            return (RecreateTexture() && RenderFrame()) || (RecreateRenderer() && RenderFrame());
        }();
        if (ok)
        {
            present_warned_ = false;
            consecutive_failures_ = 0;
        }
        else if (++consecutive_failures_ >= max_present_failures)
        {
            core::Log::Error("video", "Renderer {} presentation failed persistently: {}",
                             RendererName(), SDL_GetError());
            needs_quit_ = true;
        }
    }

    [[nodiscard]] std::string_view RendererName() const noexcept override
    {
        return IsOpenGlDriver(driver_name_) ? "opengles" : "software";
    }

    [[nodiscard]] bool IsDriverVsyncActive() const noexcept override { return vsync_active_; }

    void OnSurfaceLost() noexcept override { surface_lost_.store(true, std::memory_order_release); }

    void OnSurfaceRestored() noexcept override
    {
        surface_lost_.store(false, std::memory_order_release);
    }

    [[nodiscard]] bool NeedsQuit() const noexcept override { return needs_quit_; }

private:
    bool RecreateTexture()
    {
        texture_.reset(renderer_ ? SDL_CreateTexture(renderer_.get(), SDL_PIXELFORMAT_XRGB8888,
                                                     SDL_TEXTUREACCESS_STREAMING, 640, 480)
                                 : nullptr);
        if (!texture_ || !SDL_SetTextureScaleMode(texture_.get(), SDL_SCALEMODE_NEAREST))
        {
            texture_.reset();
            return false;
        }
        return true;
    }

    bool RenderFrame()
    {
        if (!renderer_ || !SDL_RenderClear(renderer_.get()))
        {
            return false;
        }
        const psx::FrameInfo info = GetFrameInfo();
        if (info.display_on && info.display_w > 0 && info.display_h > 0)
        {
            const SDL_Rect area{0, 0, info.display_w, info.display_h};
            void* buffer = nullptr;
            int pitch = 0;
            if (!SDL_LockTexture(texture_.get(), &area, &buffer, &pitch))
            {
                return false;
            }
            ScanoutXrgb8888(static_cast<std::uint32_t*>(buffer), pitch);
            SDL_UnlockTexture(texture_.get());
            int out_w = 0;
            int out_h = 0;
            if (!SDL_GetCurrentRenderOutputSize(renderer_.get(), &out_w, &out_h))
            {
                return false;
            }
            if (out_w > 0 && out_h > 0)
            {
                const PresentLayout layout = ComputePresentLayout(
                    out_w, out_h, {0, 0, info.display_w, info.display_h}, DisplayAspect());
                const SDL_FRect src{0.0F, 0.0F, static_cast<float>(info.display_w),
                                    static_cast<float>(info.display_h)};
                const SDL_FRect dst{
                    static_cast<float>(layout.dst.x), static_cast<float>(layout.dst.y),
                    static_cast<float>(layout.dst.w), static_cast<float>(layout.dst.h)};
                if (!SDL_RenderTexture(renderer_.get(), texture_.get(), &src, &dst))
                {
                    return false;
                }
            }
        }
        return SDL_RenderPresent(renderer_.get());
    }

    std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> renderer_{nullptr,
                                                                            SDL_DestroyRenderer};
    std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)> texture_{nullptr,
                                                                         SDL_DestroyTexture};
    SDL_Window* window_ = nullptr;
    std::string driver_name_;
    std::atomic<bool> surface_lost_{false};
    bool vsync_active_ = false;
    bool needs_quit_ = false;
    bool present_warned_ = false;
    int consecutive_failures_ = 0;
};

std::expected<std::unique_ptr<psx::Video>, std::string>
TryCreateSdlRendererStep(const SdlVideoInitOptions& opts, RendererMode step)
{
    const std::array<const char*, 2> drivers =
        step == RendererMode::OpenGLES
            ? std::array<const char*, 2>{
                  "opengles2",
#ifndef __ANDROID__
                  opts.window != nullptr ? "opengl" : nullptr,
#else
                  nullptr,
#endif
              }
            : std::array<const char*, 2>{"software", nullptr};
    std::string step_error;
    for (const char* driver : drivers)
    {
        if (driver == nullptr)
        {
            break;
        }
        auto video = CreateSdlRendererVideo(opts.window, driver);
        if (video)
        {
            return video;
        }
        step_error += std::format("{}{}", step_error.empty() ? "" : "; ", video.error());
    }
    return std::unexpected(std::move(step_error));
}

}

std::expected<std::unique_ptr<psx::Video>, std::string>
CreateSdlRendererVideo(SDL_Window* window, const char* driver_name)
{
    const char* driver =
        (driver_name != nullptr && driver_name[0] != '\0') ? driver_name : "software";
    if (window == nullptr && std::string_view(driver) != "software")
    {
        return std::unexpected(std::format("SDL renderer ({}) requires a window.", driver));
    }
    auto video = std::make_unique<SdlRendererVideo>(window, driver);
    if (window != nullptr && !video->RecreateRenderer())
    {
        return std::unexpected(std::format("SDL renderer ({}) failed: {}", driver, SDL_GetError()));
    }
    return video;
}

std::expected<std::unique_ptr<psx::Video>, std::string>
CreateSdlHostVideo(const SdlVideoInitOptions& opts)
{
    const RendererFallbackPlan plan = ResolveRendererFallbackPlan(opts.requested);
    std::string combined;

    for (std::size_t i = 0U; i < plan.count; ++i)
    {
        const RendererMode step = plan.steps[i];
        auto video = step == RendererMode::Vulkan ? CreateVulkanVideo(opts.window, opts.gpu_debug)
                                                  : TryCreateSdlRendererStep(opts, step);
        if (video)
        {
            return video;
        }
        const std::string_view name = RendererModeName(step);
        if (i + 1U < plan.count)
        {
            core::Log::Warn("video", "Renderer {} unavailable ({}); falling back", name,
                            video.error());
        }
        combined += std::format("{}{}: {}", combined.empty() ? "" : "; ", name, video.error());
    }

    return std::unexpected(std::move(combined));
}

}
