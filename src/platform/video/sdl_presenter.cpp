#include "base/log.h"
#include "base/strings.h"

#include "platform/video/psx_raster.h"
#include "platform/video/video.h"
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_pixels.h>
#include <SDL3/SDL_rect.h>
#include <SDL3/SDL_render.h>
#include <SDL3/SDL_surface.h>
#include <SDL3/SDL_video.h>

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
namespace
{

constexpr int kMaxDisplayWidth = 640;
constexpr int kMaxDisplayHeight = 480;
#ifdef __ANDROID__
constexpr int kMaxConsecutivePresentFailures = 30;
#else
constexpr int kMaxConsecutivePresentFailures = 1;
#endif

constexpr std::string_view FallbackStepName(RendererFallbackStep step) noexcept
{
    switch (step)
    {
    case RendererFallbackStep::Vulkan:
        return "vulkan";
    case RendererFallbackStep::OpenGLES:
        return "opengles";
    case RendererFallbackStep::Software:
        return "software";
    }
    return "software";
}

class SdlRendererVideo final : public IHostVideo
{
public:
    bool Open(SDL_Window* window, const char* renderer_driver, std::string& error_out);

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

    void Reset() override { m_raster.Reset(); }

    void HardReset() override { m_raster.HardReset(); }

    void DisplayEnable(bool on) override { m_raster.DisplayEnable(on); }

    void DisplayArea(unsigned int x, unsigned int y) override { m_raster.DisplayArea(x, y); }

    void DisplayHorizontalRange(unsigned int start, unsigned int end) override
    {
        m_raster.DisplayHorizontalRange(start, end);
    }

    void DisplayVerticalRange(unsigned int start, unsigned int end) override
    {
        m_raster.DisplayVerticalRange(start, end);
    }

    void SetDisplayMode(const psx::VideoDisplayMode& mode) override
    {
        m_raster.SetDisplayMode(mode);
    }

    void SetTexpageMode(const psx::VideoTexpageMode& mode) override
    {
        m_raster.SetTexpageMode(mode);
    }

    void SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                          unsigned int off_y) override
    {
        m_raster.SetTextureWindow(mask_x, mask_y, off_x, off_y);
    }

    void SetAreaStart(int x, int y) override { m_raster.SetAreaStart(x, y); }

    void SetAreaEnd(int x, int y) override { m_raster.SetAreaEnd(x, y); }

    void SetOffset(int x, int y) override { m_raster.SetOffset(x, y); }

    void SetMask(int set_mask, int check_mask) override { m_raster.SetMask(set_mask, check_mask); }

    void ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                    std::uint8_t b) override
    {
        m_raster.ClearImage(rect, r, g, b);
    }

    void LoadImage(const psx::VideoRect& rect, const std::uint32_t* pixels) override
    {
        m_raster.LoadImage(rect, pixels);
    }

    void StoreImage(const psx::VideoRect& rect, std::uint32_t* pixels) override
    {
        m_raster.StoreImage(rect, pixels);
    }

    void MoveImage(const psx::VideoRect& rect, unsigned int dst_x, unsigned int dst_y) override
    {
        m_raster.MoveImage(rect, dst_x, dst_y);
    }

    int PushPrim(const std::uint32_t* packets, int max_len) override
    {
        return m_raster.PushPrim(packets, max_len);
    }

    void FlushBuffer() override { m_raster.FlushBuffer(); }

    int ExequeSync() override { return m_raster.ExequeSync(); }

    [[nodiscard]] psx::FrameInfo GetFrameInfo() const override { return m_raster.GetFrameInfo(); }

private:
    bool RecreateTexture(std::string* error_out = nullptr);
    bool RecreateRenderer(std::string* error_out = nullptr);
    bool Scanout();
    bool RenderFrame();

    PsxRasterizer m_raster;
    std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> m_renderer{nullptr,
                                                                             SDL_DestroyRenderer};
    std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)> m_texture{nullptr,
                                                                          SDL_DestroyTexture};
    SDL_Window* m_window = nullptr;
    std::string m_driver_name = "software";
    std::atomic<bool> m_in_background{false};
    bool m_needs_quit = false;
    bool m_present_warned = false;
    int m_consecutive_present_failures = 0;
};

bool SdlRendererVideo::RecreateTexture(std::string* error_out)
{
    if (!m_renderer)
    {
        if (error_out != nullptr)
        {
            *error_out = "SDL renderer is not initialized";
        }
        return false;
    }
    m_texture.reset(SDL_CreateTexture(m_renderer.get(), SDL_PIXELFORMAT_XRGB8888,
                                      SDL_TEXTUREACCESS_STREAMING, kMaxDisplayWidth,
                                      kMaxDisplayHeight));
    if (!m_texture || !SDL_SetTextureScaleMode(m_texture.get(), SDL_SCALEMODE_NEAREST))
    {
        if (error_out != nullptr)
        {
            *error_out = std::format("SDL_CreateTexture failed: {}", SDL_GetError());
        }
        m_texture.reset();
        return false;
    }
    return true;
}

bool SdlRendererVideo::RecreateRenderer(std::string* error_out)
{
    m_texture.reset();
    m_renderer.reset();
    if (m_window == nullptr)
    {
        return false;
    }
    const char* driver = m_driver_name.empty() ? "software" : m_driver_name.c_str();
    m_renderer.reset(SDL_CreateRenderer(m_window, driver));
    if (!m_renderer)
    {
        if (error_out != nullptr)
        {
            *error_out = std::format("SDL_CreateRenderer({}) failed: {}", driver, SDL_GetError());
        }
        return false;
    }
    const char* actual_name = SDL_GetRendererName(m_renderer.get());
    if (std::string_view(driver) == "opengles2" && actual_name != nullptr &&
        std::string_view(actual_name) == "software")
    {
        m_renderer.reset();
        if (error_out != nullptr)
        {
            *error_out = "SDL opengles2 renderer fell back to software";
        }
        return false;
    }
    return RecreateTexture(error_out);
}

bool SdlRendererVideo::Open(SDL_Window* window, const char* renderer_driver, std::string& error_out)
{
    m_window = window;
    m_driver_name =
        (renderer_driver != nullptr && renderer_driver[0] != '\0') ? renderer_driver : "software";
    m_consecutive_present_failures = 0;
    m_needs_quit = false;
    if (window == nullptr)
    {
        return true;
    }
    return RecreateRenderer(&error_out);
}

bool SdlRendererVideo::Scanout()
{
    const psx::FrameInfo info = m_raster.GetFrameInfo();
    const int w = info.display_w;
    const int h = info.display_h;
    if (w <= 0 || h <= 0)
    {
        return true;
    }
    const SDL_Rect pixels{0, 0, w, h};
    void* buffer = nullptr;
    int pitch = 0;
    if (!SDL_LockTexture(m_texture.get(), &pixels, &buffer, &pitch))
    {
        return false;
    }
    m_raster.ScanoutXrgb8888(static_cast<std::uint32_t*>(buffer), pitch);
    SDL_UnlockTexture(m_texture.get());

    int width = 0;
    int height = 0;
    if (!SDL_GetCurrentRenderOutputSize(m_renderer.get(), &width, &height))
    {
        return false;
    }
    if (width <= 0 || height <= 0)
    {
        return true;
    }
    const PresentLayout layout =
        ComputePresentLayout(width, height, {0, 0, w, h}, m_raster.DisplayAspect());
    const SDL_FRect src{0.0F, 0.0F, static_cast<float>(w), static_cast<float>(h)};
    const SDL_FRect dst{static_cast<float>(layout.dst.x), static_cast<float>(layout.dst.y),
                        static_cast<float>(layout.dst.w), static_cast<float>(layout.dst.h)};
    return SDL_RenderTexture(m_renderer.get(), m_texture.get(), &src, &dst);
}

bool SdlRendererVideo::RenderFrame()
{
    const bool display_on = m_raster.GetFrameInfo().display_on;
    return m_renderer && SDL_RenderClear(m_renderer.get()) && (!display_on || Scanout()) &&
           SDL_RenderPresent(m_renderer.get());
}

void SdlRendererVideo::Present(bool /*flush_pending*/)
{
    if (!m_renderer || m_in_background.load(std::memory_order_acquire))
    {
        return;
    }
    if (m_window != nullptr)
    {
        const SDL_WindowFlags flags = SDL_GetWindowFlags(m_window);
        if ((flags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)) != 0U)
        {
            return;
        }
    }
    if (RenderFrame())
    {
        m_present_warned = false;
        m_consecutive_present_failures = 0;
        return;
    }
    if (!m_present_warned)
    {
        m_present_warned = true;
        core::Log::Warn("video", "Renderer {} present failed ({}); attempting recovery",
                        RendererName(), SDL_GetError());
    }
    if ((RecreateTexture() && RenderFrame()) || (RecreateRenderer() && RenderFrame()))
    {
        m_present_warned = false;
        m_consecutive_present_failures = 0;
        return;
    }
    if (++m_consecutive_present_failures >= kMaxConsecutivePresentFailures)
    {
        core::Log::Error("video", "Renderer {} presentation failed persistently: {}",
                         RendererName(), SDL_GetError());
        m_needs_quit = true;
    }
}

}

bool ParseRendererMode(std::string_view value, RendererMode& out) noexcept
{
    const std::string_view trimmed = core::TrimAscii(value);
    if (core::EqualsIgnoreCaseAscii(trimmed, "auto"))
    {
        out = RendererMode::Auto;
        return true;
    }
    if (core::EqualsIgnoreCaseAscii(trimmed, "vulkan"))
    {
        out = RendererMode::Vulkan;
        return true;
    }
    if (core::EqualsIgnoreCaseAscii(trimmed, "opengles") ||
        core::EqualsIgnoreCaseAscii(trimmed, "gles") ||
        core::EqualsIgnoreCaseAscii(trimmed, "opengl"))
    {
        out = RendererMode::OpenGLES;
        return true;
    }
    if (core::EqualsIgnoreCaseAscii(trimmed, "software"))
    {
        out = RendererMode::Software;
        return true;
    }
    return false;
}

std::unique_ptr<IHostVideo> CreateSdlRendererVideo(SDL_Window* window, const char* renderer_driver,
                                                   std::string& error_out)
{
    error_out.clear();
    auto video = std::make_unique<SdlRendererVideo>();
    if (!video->Open(window, renderer_driver, error_out))
    {
        return nullptr;
    }
    return video;
}

std::unique_ptr<IHostVideo> CreateVideoBackend(const VideoInitOptions& options,
                                               std::string& error_out)
{
    error_out.clear();
    const RendererFallbackPlan plan = ResolveRendererFallbackPlan(options.mode);
    std::string combined_errors;
    SDL_Window* const sdl_window = options.headless ? nullptr : options.window;

    for (std::size_t i = 0U; i < plan.count; ++i)
    {
        const RendererFallbackStep step = plan.steps[i];
        std::string step_error;
        std::unique_ptr<IHostVideo> video;
        switch (step)
        {
        case RendererFallbackStep::Vulkan:
            video = CreateVulkanVideo(options, step_error);
            break;
        case RendererFallbackStep::OpenGLES:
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
        const std::string_view name = FallbackStepName(step);
        if (i + 1U < plan.count)
        {
            core::Log::Warn("video", "Renderer {} unavailable ({}); falling back", name,
                            step_error);
        }
        if (!combined_errors.empty())
        {
            combined_errors += "; ";
        }
        combined_errors += std::format("{}: {}", name, step_error);
    }

    error_out = std::move(combined_errors);
    return nullptr;
}

}
