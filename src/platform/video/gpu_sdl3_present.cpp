#include "base/log.h"

#include "gpu_sdl3_internal.h"
#include "platform/video/video.h"

#include <atomic>

namespace host
{

using namespace gpu_detail;

void VulkanVideo::DrawPresentPass(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target_tex,
                                  SDL_GPUTextureFormat target_fmt, SDL_GPUTexture* src_tex,
                                  const SDL_Rect& src_rect, const SDL_Rect& dst_rect)
{
    if (!m_gpu.sampler || dst_rect.w <= 0 || dst_rect.h <= 0 || src_rect.w <= 0 || src_rect.h <= 0)
    {
        return;
    }

    SDL_GPUGraphicsPipeline* pipe = EnsurePresentPipeline(target_fmt);
    if (pipe == nullptr)
    {
        return;
    }

    SDL_GPUColorTargetInfo color_target{};
    color_target.texture = target_tex;
    color_target.clear_color = {0.0F, 0.0F, 0.0F, 1.0F};
    color_target.load_op = SDL_GPU_LOADOP_CLEAR;
    color_target.store_op = SDL_GPU_STOREOP_STORE;
    const ScopedRenderPass pass(SDL_BeginGPURenderPass(cmd, &color_target, 1U, nullptr));
    if (!pass)
    {
        return;
    }
    SDL_BindGPUGraphicsPipeline(pass.Get(), pipe);
    const SDL_GPUViewport viewport{
        .x = static_cast<float>(dst_rect.x),
        .y = static_cast<float>(dst_rect.y),
        .w = static_cast<float>(dst_rect.w),
        .h = static_cast<float>(dst_rect.h),
        .min_depth = 0.0F,
        .max_depth = 1.0F,
    };
    SDL_SetGPUViewport(pass.Get(), &viewport);
    const SDL_GPUTextureSamplerBinding binding{src_tex, m_gpu.sampler.Get()};
    SDL_BindGPUFragmentSamplers(pass.Get(), 0U, &binding, 1U);
    const PresentUbo ubo{
        .src_x = static_cast<float>(src_rect.x),
        .src_y = static_cast<float>(src_rect.y),
        .src_w = static_cast<float>(src_rect.w),
        .src_h = static_cast<float>(src_rect.h),
        .tex_w = static_cast<float>(kVramWidth),
        .tex_h = static_cast<float>(kVramHeight),
        .rgb24_mode = m_gpu.display_rgb24 ? 1.0F : 0.0F,
    };
    SDL_PushGPUFragmentUniformData(cmd, 0U, &ubo, sizeof(ubo));
    SDL_DrawGPUPrimitives(pass.Get(), kPresentTriangleVertices, 1U, 0U, 0U);
}

void VulkanVideo::BlitDisplayToSwapchain(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* swapchain,
                                         SDL_GPUTextureFormat target_fmt, Uint32 sc_w, Uint32 sc_h)
{
    const PresentRect full_src{m_gpu.disp_x, m_gpu.disp_y, m_gpu.disp_w, m_gpu.disp_h};
    const float aspect =
        ConsoleDisplayAspect(m_gpu.disp_horiz, m_gpu.disp_v_lines, m_gpu.display_pal);
    const PresentLayout layout =
        ComputePresentLayout(static_cast<int>(sc_w), static_cast<int>(sc_h), full_src, aspect);
    const SDL_Rect src_rect{layout.src.x, layout.src.y, layout.src.w, layout.src.h};
    const SDL_Rect dst_rect{layout.dst.x, layout.dst.y, layout.dst.w, layout.dst.h};
    DrawPresentPass(cmd, swapchain, target_fmt, m_gpu.vram_1x.Get(), src_rect, dst_rect);
}

void VulkanVideo::PresentToSwapchain(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* swapchain,
                                     SDL_GPUTextureFormat target_fmt, Uint32 sc_w, Uint32 sc_h)
{
    if (!m_gpu.disp_on)
    {
        SDL_GPUColorTargetInfo blank{};
        blank.texture = swapchain;
        blank.clear_color = {0.0F, 0.0F, 0.0F, 1.0F};
        blank.load_op = SDL_GPU_LOADOP_CLEAR;
        blank.store_op = SDL_GPU_STOREOP_STORE;
        const ScopedRenderPass pass(SDL_BeginGPURenderPass(cmd, &blank, 1U, nullptr));
        return;
    }
    BlitDisplayToSwapchain(cmd, swapchain, target_fmt, sc_w, sc_h);
}

bool VulkanVideo::HasVisibleSwapchain() const noexcept
{
    if (!m_gpu.window_claim || m_gpu.window == nullptr)
    {
        return false;
    }
    const SDL_WindowFlags wflags = SDL_GetWindowFlags(m_gpu.window);
    return (wflags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)) == 0U;
}

void VulkanVideo::PresentToVisibleSwapchain(SDL_GPUCommandBuffer* cmd)
{
    SDL_GPUTexture* swapchain = nullptr;
    Uint32 sc_w = 0U;
    Uint32 sc_h = 0U;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, m_gpu.window, &swapchain, &sc_w, &sc_h))
    {
        if (!m_gpu.swapchain_acquire_warned)
        {
            m_gpu.swapchain_acquire_warned = true;
            core::Log::Warn("psyz", "SDL_WaitAndAcquireGPUSwapchainTexture failed: {}",
                            SDL_GetError());
        }
        return;
    }
    m_gpu.swapchain_acquire_warned = false;
    if (swapchain != nullptr && sc_w > 0U && sc_h > 0U)
    {
        const SDL_GPUTextureFormat sc_fmt =
            SDL_GetGPUSwapchainTextureFormat(m_gpu.device.get(), m_gpu.window);
        if (sc_fmt != SDL_GPU_TEXTUREFORMAT_INVALID)
        {
            PresentToSwapchain(cmd, swapchain, sc_fmt, sc_w, sc_h);
        }
    }
}

void VulkanVideo::Present(bool flush_pending)
{
    if (!m_gpu.device)
    {
        return;
    }
    if (m_gpu.surface_lifecycle.load(std::memory_order_acquire) ==
        SurfaceLifecycleState::Backgrounded)
    {
        return;
    }
    ConsumePendingSurfaceResume();
    const bool visible = HasVisibleSwapchain();
    if (flush_pending)
    {
        FlushBuffer();
    }
    if (visible)
    {
        SDL_GPUCommandBuffer* cmd = AcquireCmd();
        if (cmd == nullptr)
        {
            return;
        }
        PresentToVisibleSwapchain(cmd);
    }
    if (m_gpu.cmd != nullptr)
    {
        SubmitFrame();
    }
}

}
