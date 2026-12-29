#include "base/log.h"
#include "base/strings.h"

#include "platform/video/psx_raster.h"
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

class SdlRendererVideo final : public PsxRasterizer
{
public:
    SdlRendererVideo(SDL_Window* window, std::string driver_name)
        : m_window(window), m_driver_name(std::move(driver_name))
    {
    }

    bool RecreateRenderer();
    void Present(bool flush_pending = true) override;

    [[nodiscard]] std::string_view RendererName() const noexcept override
    {
        return m_driver_name == "opengles2" ? "opengles" : "software";
    }

    void OnLifecycle(bool in_background) noexcept override
    {
        m_in_background.store(in_background, std::memory_order_release);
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
    std::atomic<bool> m_in_background{false};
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
    if (m_driver_name == "opengles2" && actual != nullptr && std::string_view(actual) == "software")
    {
        m_renderer.reset();
        return SDL_SetError("SDL opengles2 renderer fell back to software");
    }
    return RecreateTexture();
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

void SdlRendererVideo::Present(bool /*flush_pending*/)
{
    if (!m_renderer || m_in_background.load(std::memory_order_acquire) ||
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

bool ParseRendererMode(std::string_view value, RendererMode& out) noexcept
{
    static constexpr std::array<std::pair<std::string_view, RendererMode>, 6> kAliases = {{
        {"auto", RendererMode::Auto},
        {"vulkan", RendererMode::Vulkan},
        {"opengles", RendererMode::OpenGLES},
        {"gles", RendererMode::OpenGLES},
        {"opengl", RendererMode::OpenGLES},
        {"software", RendererMode::Software},
    }};
    const std::string_view trimmed = core::TrimAscii(value);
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

std::unique_ptr<IHostVideo> CreateSdlRendererVideo(SDL_Window* window, const char* renderer_driver,
                                                   std::string& error_out)
{
    error_out.clear();
    const char* driver =
        (renderer_driver != nullptr && renderer_driver[0] != '\0') ? renderer_driver : "software";
    auto video = std::make_unique<sdl_presenter_detail::SdlRendererVideo>(window, driver);
    if (window != nullptr && !video->RecreateRenderer())
    {
        error_out = std::format("SDL renderer ({}) failed: {}", driver, SDL_GetError());
        return nullptr;
    }
    return video;
}

std::unique_ptr<IHostVideo> CreateVideoBackend(const VideoInitOptions& options,
                                               std::string& error_out)
{
    error_out.clear();
    const RendererFallbackPlan plan = ResolveRendererFallbackPlan(options.mode);
    std::string combined;
    SDL_Window* const sdl_window = options.headless ? nullptr : options.window;

    for (std::size_t i = 0U; i < plan.count; ++i)
    {
        std::string step_error;
        std::unique_ptr<IHostVideo> video;
        std::string_view name = "software";
        switch (plan.steps[i])
        {
        case RendererFallbackStep::Vulkan:
            name = "vulkan";
            video = CreateVulkanVideo(options, step_error);
            break;
        case RendererFallbackStep::OpenGLES:
            name = "opengles";
            video = CreateSdlRendererVideo(sdl_window, "opengles2", step_error);
            break;
        case RendererFallbackStep::Software:
            video = CreateSdlRendererVideo(sdl_window, "software", step_error);
            break;
        }
        if (video)
        {
            return video;
        }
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
