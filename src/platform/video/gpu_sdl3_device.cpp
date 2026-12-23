#include "base/log.h"
#include "base/os.h"
#include "console/backend.h"
#include "console/gpu/video.h"
#include "console/psyq/libgpu.h"

#include "gpu_sdl3_internal.h"
#include "platform/video/psx_spv.h"
#include "platform/video/video.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <format>
#include <span>

namespace host
{
namespace gpu_detail
{

namespace
{
GpuContext s_active_gpu;

struct SpvShaderDesc
{
    const std::uint8_t* spv = nullptr;
    std::size_t spv_len = 0;
    SDL_GPUShaderStage stage = SDL_GPU_SHADERSTAGE_VERTEX;
    std::uint32_t samplers = 0;
    std::uint32_t uniform_buffers = 0;
};

GpuShaderHandle CreateSpvShader(const SpvShaderDesc& desc)
{
    SDL_GPUDevice* dev = ActiveGpu().device.get();
    if ((SDL_GetGPUShaderFormats(dev) & SDL_GPU_SHADERFORMAT_SPIRV) == 0U)
    {
        core::Log::Error("psyz", "SDL_GPU device does not support Vulkan SPIR-V shaders");
        return {};
    }
    SDL_GPUShaderCreateInfo info{};
    info.stage = desc.stage;
    info.format = SDL_GPU_SHADERFORMAT_SPIRV;
    info.code = desc.spv;
    info.code_size = desc.spv_len;
    info.entrypoint = "main";
    info.num_samplers = desc.samplers;
    info.num_uniform_buffers = desc.uniform_buffers;
    SDL_GPUShader* shader = SDL_CreateGPUShader(dev, &info);
    if (shader == nullptr)
    {
        core::Log::Error("psyz", "SDL_CreateGPUShader: {}", SDL_GetError());
        return {};
    }
    return {dev, shader};
}

GpuPipelineHandle CreateGraphicsPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs,
                                         SDL_GPUTextureFormat format, SDL_GPUPrimitiveType prim,
                                         Uint32 pitch,
                                         std::span<const SDL_GPUVertexAttribute> attribs)
{
    SDL_GPUDevice* dev = ActiveGpu().device.get();
    const SDL_GPUVertexBufferDescription vb_desc{.slot = 0,
                                                 .pitch = pitch,
                                                 .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
                                                 .instance_step_rate = 0};
    SDL_GPUColorTargetDescription target{};
    target.format = format;
    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.rasterizer_state.enable_depth_clip = true;
    info.vertex_shader = vs;
    info.fragment_shader = fs;
    if (!attribs.empty())
    {
        info.vertex_input_state.vertex_buffer_descriptions = &vb_desc;
        info.vertex_input_state.num_vertex_buffers = 1;
        info.vertex_input_state.vertex_attributes = attribs.data();
        info.vertex_input_state.num_vertex_attributes = static_cast<Uint32>(attribs.size());
    }
    info.primitive_type = prim;
    info.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
    info.target_info.color_target_descriptions = &target;
    info.target_info.num_color_targets = 1;
    info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUGraphicsPipeline* pipe = SDL_CreateGPUGraphicsPipeline(dev, &info);
    if (pipe == nullptr)
    {
        core::Log::Error("psyz", "SDL_CreateGPUGraphicsPipeline: {}", SDL_GetError());
        return {};
    }
    return {dev, pipe};
}

GpuPipelineHandle CreatePsxPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs)
{
    static constexpr std::array<SDL_GPUVertexAttribute, 6> kAttribs = {{
        {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT2, static_cast<Uint32>(offsetof(GpuVertex, x))},
        {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT2, static_cast<Uint32>(offsetof(GpuVertex, u))},
        {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_USHORT2, static_cast<Uint32>(offsetof(GpuVertex, clut))},
        {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM,
         static_cast<Uint32>(offsetof(GpuVertex, r))},
        {4, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4, static_cast<Uint32>(offsetof(GpuVertex, twin))},
        {5, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT4, static_cast<Uint32>(offsetof(GpuVertex, u_min))},
    }};
    return CreateGraphicsPipeline(vs, fs, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                  SDL_GPU_PRIMITIVETYPE_TRIANGLELIST, sizeof(GpuVertex), kAttribs);
}

GpuPipelineHandle CreateClearPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs)
{
    static constexpr std::array<SDL_GPUVertexAttribute, 2> kAttribs = {{
        {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT2, static_cast<Uint32>(offsetof(ClearVertex, x))},
        {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM,
         static_cast<Uint32>(offsetof(ClearVertex, r))},
    }};
    return CreateGraphicsPipeline(vs, fs, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                  SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP, sizeof(ClearVertex),
                                  kAttribs);
}

bool CreatePipelines()
{
    const GpuShaderHandle psx_vs = CreateSpvShader(
        {host::kPsxVertSpv, host::kPsxVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1});
    const GpuShaderHandle psx_fs = CreateSpvShader(
        {host::kPsxFragSpv, host::kPsxFragSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 1});
    const GpuShaderHandle clr_vs = CreateSpvShader(
        {host::kClearVertSpv, host::kClearVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1});
    const GpuShaderHandle clr_fs = CreateSpvShader(
        {host::kClearFragSpv, host::kClearFragSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 0});
    if (psx_vs && psx_fs && clr_vs && clr_fs)
    {
        ActiveGpu().psx_pipe = CreatePsxPipeline(psx_vs.Get(), psx_fs.Get());
        ActiveGpu().clear_pipe = CreateClearPipeline(clr_vs.Get(), clr_fs.Get());
    }
    return ActiveGpu().psx_pipe && ActiveGpu().clear_pipe;
}

void ReleaseGpuResources()
{
    SubmitCmd();
    SDL_WaitForGPUIdle(ActiveGpu().device.get());
    for (GpuFenceHandle& fence : ActiveGpu().frame_fences)
    {
        fence.Reset();
    }
    ActiveGpu().readback_fence.Reset();
    ActiveGpu().readback_count = 0;
    ActiveGpu().readback_used = 0;
    ActiveGpu().psx_pipe.Reset();
    ActiveGpu().clear_pipe.Reset();
    ActiveGpu().present_pipe.Reset();
    ActiveGpu().present_pipe_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    ActiveGpu().rgb24_tex.Reset();
    ActiveGpu().rgb24_tex_w = 0;
    ActiveGpu().rgb24_tex_h = 0;
    ActiveGpu().vram_1x.Reset();
    ActiveGpu().vram_sample.Reset();
    ActiveGpu().sampler.Reset();
    ActiveGpu().vbuf.Reset();
    ActiveGpu().ibuf.Reset();
    ActiveGpu().clear_vbuf.Reset();
    ActiveGpu().vtx_transfer.Reset();
    ActiveGpu().upload_transfer.Reset();
    ActiveGpu().download_transfer.Reset();
    ActiveGpu().upload_used = 0;
    ActiveGpu().upload_needs_cycle = true;
    ActiveGpu().vtx_transfer_used = 0;
    ActiveGpu().vtx_transfer_cycle = true;
    ActiveGpu().vbuf_used = 0;
    ActiveGpu().vbuf_cycle = true;
    ActiveGpu().ibuf_used = 0;
    ActiveGpu().ibuf_cycle = true;
    ReleaseRgb24Shadow();
}

struct VulkanDeviceProfile
{
    std::uint32_t api_major = 0U;
    std::uint32_t api_minor = 0U;
    bool use_anisotropy = false;
    bool use_vulkan_options = true;
};

constexpr std::array<VulkanDeviceProfile, 5> kVulkanFallbackProfiles = {{
    {.api_major = 1U, .api_minor = 1U, .use_anisotropy = true, .use_vulkan_options = true},
    {.api_major = 1U, .api_minor = 1U, .use_anisotropy = false, .use_vulkan_options = true},
    {.api_major = 1U, .api_minor = 0U, .use_anisotropy = true, .use_vulkan_options = true},
    {.api_major = 1U, .api_minor = 0U, .use_anisotropy = false, .use_vulkan_options = true},
    {.api_major = 0U, .api_minor = 0U, .use_anisotropy = false, .use_vulkan_options = false},
}};

void SetBaseGpuDeviceProperties(SDL_PropertiesID props, bool debug_mode, bool anisotropy) noexcept
{
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, debug_mode);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN, false);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_DEPTH_CLAMPING_BOOLEAN, false);
    SDL_SetBooleanProperty(
        props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN, false);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_ANISOTROPY_BOOLEAN,
                           anisotropy);
}

SDL_GPUDevice* TryCreateVulkanProfile(const VulkanDeviceProfile& profile, bool debug_mode)
{
    const SDL_PropertiesID props = SDL_CreateProperties();
    if (props == 0)
    {
        return nullptr;
    }
    SetBaseGpuDeviceProperties(props, debug_mode, profile.use_anisotropy);
    SDL_SetStringProperty(props, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, "vulkan");
    SDL_GPUVulkanOptions vk_opts{};
    if (profile.use_vulkan_options)
    {
        vk_opts.vulkan_api_version = (profile.api_major << 22U) | (profile.api_minor << 12U);
        SDL_SetPointerProperty(props, SDL_PROP_GPU_DEVICE_CREATE_VULKAN_OPTIONS_POINTER, &vk_opts);
    }
    SDL_GPUDevice* dev = SDL_CreateGPUDeviceWithProperties(props);
    SDL_DestroyProperties(props);
    return dev;
}

SDL_GPUDevice* TryCreateGenericSpirvDevice(bool debug_mode)
{
    const SDL_PropertiesID props = SDL_CreateProperties();
    if (props == 0)
    {
        return nullptr;
    }
    SetBaseGpuDeviceProperties(props, debug_mode, false);
    SDL_GPUDevice* dev = SDL_CreateGPUDeviceWithProperties(props);
    SDL_DestroyProperties(props);
    return dev;
}

SDL_GPUDevice* CreateVulkanGpuDevice(bool debug_mode)
{
    for (const VulkanDeviceProfile& profile : kVulkanFallbackProfiles)
    {
        if (SDL_GPUDevice* dev = TryCreateVulkanProfile(profile, debug_mode); dev != nullptr)
        {
            return dev;
        }
    }
    return TryCreateGenericSpirvDevice(debug_mode);
}

bool CreateDeviceAndSwapchain(SDL_Window* window, bool headless)
{
    const char* debug_env = core::GetEnv("BOF3_GPU_DEBUG");
    const bool debug_mode = debug_env != nullptr && debug_env[0] == '1';
    ActiveGpu().device.reset(CreateVulkanGpuDevice(debug_mode));
    if (!ActiveGpu().device)
    {
        SetHostInitError(std::format(
            "Vulkan graphics driver is unavailable ({}). Install or update Vulkan drivers.",
            SDL_GetError()));
        return false;
    }
    core::Log::Info("psyz", "SDL_GPU with driver {}",
                    SDL_GetGPUDeviceDriver(ActiveGpu().device.get()));

    ActiveGpu().headless_mode = headless;
    ActiveGpu().window = headless ? nullptr : window;
    ActiveGpu().window_claim.Reset();
    if (ActiveGpu().window == nullptr)
    {
        return true;
    }
    if (SDL_ClaimWindowForGPUDevice(ActiveGpu().device.get(), ActiveGpu().window))
    {
        ActiveGpu().window_claim.Reset(ActiveGpu().device.get(), ActiveGpu().window);
        return true;
    }
    SetHostInitError(std::format("Vulkan presentation failed ({}).", SDL_GetError()));
    return false;
}

void ResetSubmittedCmd()
{
    ActiveGpu().cmd = nullptr;
    ActiveGpu().upload_used = 0;
    ActiveGpu().upload_needs_cycle = true;
    ActiveGpu().vtx_transfer_used = 0;
    ActiveGpu().vtx_transfer_cycle = true;
    ActiveGpu().vbuf_used = 0;
    ActiveGpu().vbuf_cycle = true;
    ActiveGpu().ibuf_used = 0;
    ActiveGpu().ibuf_cycle = true;
}

void WaitFence(SDL_GPUDevice* dev, const GpuFenceHandle& fence)
{
    if (fence)
    {
        SDL_GPUFence* raw = fence.Get();
        SDL_WaitForGPUFences(dev, true, &raw, 1);
    }
}

}

GpuContext& ActiveGpu()
{
    return s_active_gpu;
}

SDL_GPUCommandBuffer* AcquireCmd()
{
    if (ActiveGpu().cmd == nullptr && ActiveGpu().device)
    {
        ActiveGpu().cmd = SDL_AcquireGPUCommandBuffer(ActiveGpu().device.get());
        if (ActiveGpu().cmd == nullptr)
        {
            core::Log::Error("psyz", "SDL_AcquireGPUCommandBuffer: {}", SDL_GetError());
        }
    }
    return ActiveGpu().cmd;
}

void SubmitCmd()
{
    if (ActiveGpu().cmd != nullptr)
    {
        SDL_SubmitGPUCommandBuffer(ActiveGpu().cmd);
        ResetSubmittedCmd();
    }
}

void SubmitCmdAndWait()
{
    if (ActiveGpu().cmd == nullptr)
    {
        return;
    }
    SDL_GPUDevice* dev = ActiveGpu().device.get();
    const GpuFenceHandle fence(dev, SDL_SubmitGPUCommandBufferAndAcquireFence(ActiveGpu().cmd));
    ResetSubmittedCmd();
    WaitFence(dev, fence);
}

void SubmitFrame()
{
    if (ActiveGpu().cmd == nullptr)
    {
        return;
    }
    if (ActiveGpu().window_claim)
    {
        SubmitCmd();
        return;
    }
    SDL_GPUDevice* dev = ActiveGpu().device.get();
    GpuFenceHandle& fence = ActiveGpu().frame_fences[ActiveGpu().frame_fence_idx];
    WaitFence(dev, fence);
    fence.Reset(dev, SDL_SubmitGPUCommandBufferAndAcquireFence(ActiveGpu().cmd));
    ResetSubmittedCmd();
    ActiveGpu().frame_fence_idx = (ActiveGpu().frame_fence_idx + 1) % kMaxFramesInFlight;
}

SDL_GPUGraphicsPipeline* EnsurePresentPipeline(SDL_GPUTextureFormat format)
{
    if (!ActiveGpu().device || format == SDL_GPU_TEXTUREFORMAT_INVALID)
    {
        return nullptr;
    }
    if (ActiveGpu().present_pipe && ActiveGpu().present_pipe_format == format)
    {
        return ActiveGpu().present_pipe.Get();
    }
    const GpuShaderHandle vs = CreateSpvShader(
        {host::kPresentVertSpv, host::kPresentVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0, 0});
    const GpuShaderHandle fs = CreateSpvShader(
        {host::kPresentFragSpv, host::kPresentFragSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1});
    ActiveGpu().present_pipe =
        (vs && fs) ? CreateGraphicsPipeline(vs.Get(), fs.Get(), format,
                                            SDL_GPU_PRIMITIVETYPE_TRIANGLELIST, 0U, {})
                   : GpuPipelineHandle{};
    ActiveGpu().present_pipe_format =
        ActiveGpu().present_pipe ? format : SDL_GPU_TEXTUREFORMAT_INVALID;
    return ActiveGpu().present_pipe.Get();
}

SDL_GPUTexture* CreateTexture2D(SDL_GPUDevice* dev, unsigned w, unsigned h,
                                SDL_GPUTextureFormat format, SDL_GPUTextureUsageFlags usage)
{
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = format;
    info.usage = usage;
    info.width = w;
    info.height = h;
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    info.sample_count = SDL_GPU_SAMPLECOUNT_1;
    return SDL_CreateGPUTexture(dev, &info);
}

void ConfigureVSync()
{
    SDL_GPUDevice* dev = ActiveGpu().device.get();
    if (dev == nullptr || !ActiveGpu().window_claim || ActiveGpu().window == nullptr)
    {
        return;
    }
    SDL_GPUPresentMode mode = SDL_GPU_PRESENTMODE_VSYNC;
#ifndef __ANDROID__
    if (SDL_WindowSupportsGPUPresentMode(dev, ActiveGpu().window, SDL_GPU_PRESENTMODE_MAILBOX))
    {
        mode = SDL_GPU_PRESENTMODE_MAILBOX;
    }
    else if (SDL_WindowSupportsGPUPresentMode(dev, ActiveGpu().window,
                                              SDL_GPU_PRESENTMODE_IMMEDIATE))
    {
        mode = SDL_GPU_PRESENTMODE_IMMEDIATE;
    }
#endif
    if (static_cast<int>(mode) == ActiveGpu().applied_present_mode)
    {
        return;
    }
    if (SDL_SetGPUSwapchainParameters(dev, ActiveGpu().window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR,
                                      mode))
    {
        ActiveGpu().applied_present_mode = static_cast<int>(mode);
    }
}

bool InitGpuDevice(SDL_Window* window, bool headless)
{
    if (ActiveGpu().initialized)
    {
        return ActiveGpu().init_ok;
    }
    ActiveGpu().initialized = true;
    if (!CreateDeviceAndSwapchain(window, headless) || !CreateBuffersAndTextures() ||
        !CreatePipelines())
    {
        return false;
    }
    ConfigureVSync();
    ActiveGpu().init_ok = true;
    return true;
}

void ShutdownGpuDevice()
{
    if (ActiveGpu().device)
    {
        ReleaseGpuResources();
        ActiveGpu().window_claim.Reset();
        ActiveGpu().device.reset();
    }
    ActiveGpu().window = nullptr;
    ActiveGpu().initialized = false;
    ActiveGpu().init_ok = false;
    ActiveGpu().swapchain_acquire_warned = false;
    ActiveGpu().applied_present_mode = -1;
    ClearUploadCache();
}

void ResetGpuState()
{
    GpuContext& gpu = ActiveGpu();
    gpu.cur_tpage = 0;
    gpu.vram_dirty = {0, 0, 0, 0};
    gpu.vram_dirty_tiles.fill(0ULL);
    gpu.batch_sample_tiles.fill(0ULL);
    ClearUploadCache();
}

void GpuNotifyWindowResized(int width, int height)
{
    ActiveGpu().win_w = width;
    ActiveGpu().win_h = height;
}

void GpuNotifyDisplayChanged()
{
    if (ActiveGpu().init_ok)
    {
        ActiveGpu().applied_present_mode = -1;
        ConfigureVSync();
    }
}

void GpuPrepareForSurfaceChange()
{
    if (!ActiveGpu().device || !ActiveGpu().init_ok)
    {
        return;
    }
    Draw_FlushBuffer();
    SubmitCmd();
    SDL_WaitForGPUIdle(ActiveGpu().device.get());
}

void GpuNotifyLifecycleEvent(bool entering_background) noexcept
{
    const auto next = entering_background ? SurfaceLifecycleState::Backgrounded
                                          : SurfaceLifecycleState::ResumePending;
    ActiveGpu().surface_lifecycle.store(next, std::memory_order_release);
}

void InvalidateStaleSwapchainPipelines()
{
    ActiveGpu().present_pipe.Reset();
    ActiveGpu().present_pipe_format = SDL_GPU_TEXTUREFORMAT_INVALID;
}

void ConsumePendingSurfaceResume()
{
    GpuContext& gpu = ActiveGpu();
    if (gpu.surface_lifecycle.load(std::memory_order_acquire) !=
        SurfaceLifecycleState::ResumePending)
    {
        return;
    }
    const SurfaceLifecycleState prev =
        gpu.surface_lifecycle.exchange(SurfaceLifecycleState::Active, std::memory_order_acq_rel);
    if (prev != SurfaceLifecycleState::ResumePending)
    {
        return;
    }
    GpuPrepareForSurfaceChange();
    if (gpu.window != nullptr)
    {
        SDL_GetWindowSizeInPixels(gpu.window, &gpu.win_w, &gpu.win_h);
    }
    gpu.swapchain_acquire_warned = false;
    gpu.applied_present_mode = -1;
    InvalidateStaleSwapchainPipelines();
    ConfigureVSync();
}

}

using namespace gpu_detail;

psx::FrameInfo GetFrameInfo()
{
    const GpuContext& gpu = ActiveGpu();
    return psx::FrameInfo{
        .display_x = gpu.disp_x,
        .display_y = gpu.disp_y,
        .display_w = gpu.disp_w,
        .display_h = gpu.disp_h,
        .color_24bit = gpu.display_rgb24,
        .display_on = gpu.disp_on,
        .vsync = 0,
    };
}

bool IsDriverVsyncActive() noexcept
{
    return false;
}

void ResetGpuForSoftReset()
{
    Draw_Reset();
    ClearUploadCache();
    ActiveGpu().disp_on = false;
    ActiveGpu().display_rgb24 = false;
    ActiveGpu().rgb24_dirty = true;
    ReleaseRgb24Shadow();
    ActiveGpu().draw_offset_x = 0;
    ActiveGpu().draw_offset_y = 0;
    ActiveGpu().area_start_x = 0;
    ActiveGpu().area_start_y = 0;
    ActiveGpu().area_end_x = kVramWidth - 1;
    ActiveGpu().area_end_y = kVramHeight - 1;
    ActiveGpu().scissor = {0, 0, kVramWidth, kVramHeight};
    if (ActiveGpu().init_ok && ActiveGpu().vram_1x)
    {
        const SDL_Rect full{0, 0, kVramWidth, kVramHeight};
        FillTargetRect(ActiveGpu().vram_1x.Get(), kVramWidth, kVramHeight, full, 0, 0, 0);
        MarkVramDirty(full);
    }
}

void CSDL3Video::Present(bool flush_pending)
{
    ++m_presents;
    PresentDisplay(flush_pending);
}

void CSDL3Video::Reset()
{
    Draw_Reset();
}

void CSDL3Video::HardReset()
{
    ResetGpuForSoftReset();
}

void CSDL3Video::DisplayEnable(bool on)
{
    Draw_DisplayEnable(on ? 1U : 0U);
}

void CSDL3Video::DisplayArea(unsigned int x, unsigned int y)
{
    Draw_DisplayArea(x, y);
}

void CSDL3Video::DisplayHorizontalRange(unsigned int start, unsigned int end)
{
    Draw_DisplayHorizontalRange(start, end);
}

void CSDL3Video::DisplayVerticalRange(unsigned int start, unsigned int end)
{
    Draw_DisplayVerticalRange(start, end);
}

void CSDL3Video::SetDisplayMode(const psx::VideoDisplayMode& mode)
{
    Draw_SetDisplayMode(&mode);
}

void CSDL3Video::SetTexpageMode(const psx::VideoTexpageMode& mode)
{
    Draw_SetTexpageMode(&mode);
}

void CSDL3Video::SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                                  unsigned int off_y)
{
    Draw_SetTextureWindow(mask_x, mask_y, off_x, off_y);
}

void CSDL3Video::SetAreaStart(int x, int y)
{
    Draw_SetAreaStart(x, y);
}

void CSDL3Video::SetAreaEnd(int x, int y)
{
    Draw_SetAreaEnd(x, y);
}

void CSDL3Video::SetOffset(int x, int y)
{
    Draw_SetOffset(x, y);
}

void CSDL3Video::SetMask(int set_mask, int check_mask)
{
    Draw_SetMask(set_mask, check_mask);
}

void CSDL3Video::ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                            std::uint8_t b)
{
    RECT raw{rect.x, rect.y, rect.w, rect.h};
    Draw_ClearImage(&raw, r, g, b);
}

void CSDL3Video::LoadImage(const psx::VideoRect& rect, const std::uint32_t* pixels)
{
    RECT raw{rect.x, rect.y, rect.w, rect.h};
    Draw_LoadImage(&raw, pixels);
}

void CSDL3Video::StoreImage(const psx::VideoRect& rect, std::uint32_t* pixels)
{
    RECT raw{rect.x, rect.y, rect.w, rect.h};
    Draw_StoreImage(&raw, pixels);
}

void CSDL3Video::MoveImage(const psx::VideoRect& rect, unsigned int dst_x, unsigned int dst_y)
{
    RECT raw{rect.x, rect.y, rect.w, rect.h};
    Draw_MoveImage(&raw, dst_x, dst_y);
}

int CSDL3Video::PushPrim(const std::uint32_t* packets, int max_len)
{
    return Draw_PushPrim(packets, max_len);
}

void CSDL3Video::FlushBuffer()
{
    Draw_FlushBuffer();
}

int CSDL3Video::ExequeSync()
{
    return Draw_ExequeSync();
}

psx::FrameInfo CSDL3Video::GetFrameInfo() const
{
    return host::GetFrameInfo();
}

CSDL3Video& DefaultVideo() noexcept
{
    static CSDL3Video s_video;
    return s_video;
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    int PsxBackend_VideoVSync(int mode)
    {
        (void)mode;
        return 0;
    }
}
// NOLINTEND(readability-identifier-naming)
