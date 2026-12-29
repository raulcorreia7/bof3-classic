#include "base/log.h"
#include "console/gpu/video.h"

#include "gpu_sdl3_internal.h"
#include "platform/video/psx_spv.h"
#include "platform/video/video.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <string>

namespace host
{
namespace gpu_detail
{
namespace
{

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
    if (props == 0U)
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
    if (props == 0U)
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

void WaitFence(SDL_GPUDevice* dev, const GpuFenceHandle& fence)
{
    if (fence)
    {
        SDL_GPUFence* raw = fence.Get();
        SDL_WaitForGPUFences(dev, true, &raw, 1U);
    }
}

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
    info.layer_count_or_depth = 1U;
    info.num_levels = 1U;
    info.sample_count = SDL_GPU_SAMPLECOUNT_1;
    return SDL_CreateGPUTexture(dev, &info);
}

}

using namespace gpu_detail;

VulkanVideo::~VulkanVideo()
{
    ShutdownDevice();
}

GpuShaderHandle VulkanVideo::CreateSpvShader(const SpvShaderDesc& desc) const
{
    SDL_GPUDevice* dev = m_gpu.device.get();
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

GpuPipelineHandle VulkanVideo::CreateGraphicsPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs,
                                                      SDL_GPUTextureFormat format,
                                                      SDL_GPUPrimitiveType prim, Uint32 pitch,
                                                      const SDL_GPUVertexAttribute* attribs,
                                                      Uint32 num_attribs) const
{
    SDL_GPUDevice* dev = m_gpu.device.get();
    const SDL_GPUVertexBufferDescription vb_desc{
        .slot = 0U,
        .pitch = pitch,
        .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
        .instance_step_rate = 0U,
    };
    SDL_GPUColorTargetDescription target{};
    target.format = format;
    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.rasterizer_state.enable_depth_clip = true;
    info.vertex_shader = vs;
    info.fragment_shader = fs;
    if (attribs != nullptr && num_attribs > 0U)
    {
        info.vertex_input_state.vertex_buffer_descriptions = &vb_desc;
        info.vertex_input_state.num_vertex_buffers = 1U;
        info.vertex_input_state.vertex_attributes = attribs;
        info.vertex_input_state.num_vertex_attributes = num_attribs;
    }
    info.primitive_type = prim;
    info.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
    info.target_info.color_target_descriptions = &target;
    info.target_info.num_color_targets = 1U;
    info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUGraphicsPipeline* pipe = SDL_CreateGPUGraphicsPipeline(dev, &info);
    if (pipe == nullptr)
    {
        core::Log::Error("psyz", "SDL_CreateGPUGraphicsPipeline: {}", SDL_GetError());
        return {};
    }
    return {dev, pipe};
}

bool VulkanVideo::CreatePipelines()
{
    static constexpr std::array<SDL_GPUVertexAttribute, 6> kPsxAttribs = {{
        {0U, 0U, SDL_GPU_VERTEXELEMENTFORMAT_SHORT2, static_cast<Uint32>(offsetof(GpuVertex, x))},
        {1U, 0U, SDL_GPU_VERTEXELEMENTFORMAT_SHORT2, static_cast<Uint32>(offsetof(GpuVertex, u))},
        {2U, 0U, SDL_GPU_VERTEXELEMENTFORMAT_USHORT2,
         static_cast<Uint32>(offsetof(GpuVertex, clut))},
        {3U, 0U, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM,
         static_cast<Uint32>(offsetof(GpuVertex, r))},
        {4U, 0U, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4,
         static_cast<Uint32>(offsetof(GpuVertex, twin))},
        {5U, 0U, SDL_GPU_VERTEXELEMENTFORMAT_SHORT4,
         static_cast<Uint32>(offsetof(GpuVertex, u_min))},
    }};
    static constexpr std::array<SDL_GPUVertexAttribute, 2> kClearAttribs = {{
        {0U, 0U, SDL_GPU_VERTEXELEMENTFORMAT_SHORT2, static_cast<Uint32>(offsetof(ClearVertex, x))},
        {1U, 0U, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM,
         static_cast<Uint32>(offsetof(ClearVertex, r))},
    }};

    const GpuShaderHandle psx_vs = CreateSpvShader(
        {host::kPsxVertSpv, host::kPsxVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0U, 1U});
    const GpuShaderHandle psx_fs = CreateSpvShader(
        {host::kPsxFragSpv, host::kPsxFragSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 1U, 1U});
    const GpuShaderHandle clr_vs = CreateSpvShader(
        {host::kClearVertSpv, host::kClearVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0U, 1U});
    const GpuShaderHandle clr_fs = CreateSpvShader(
        {host::kClearFragSpv, host::kClearFragSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 0U, 0U});
    if (psx_vs && psx_fs && clr_vs && clr_fs)
    {
        m_gpu.psx_pipe = CreateGraphicsPipeline(
            psx_vs.Get(), psx_fs.Get(), SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
            SDL_GPU_PRIMITIVETYPE_TRIANGLELIST, static_cast<Uint32>(sizeof(GpuVertex)),
            kPsxAttribs.data(), static_cast<Uint32>(kPsxAttribs.size()));
        m_gpu.clear_pipe = CreateGraphicsPipeline(
            clr_vs.Get(), clr_fs.Get(), SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
            SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP, static_cast<Uint32>(sizeof(ClearVertex)),
            kClearAttribs.data(), static_cast<Uint32>(kClearAttribs.size()));
    }
    return m_gpu.psx_pipe && m_gpu.clear_pipe;
}

void VulkanVideo::ResetStagingCursors() noexcept
{
    m_gpu.upload_used = 0U;
    m_gpu.upload_needs_cycle = true;
    m_gpu.vtx_transfer_used = 0U;
    m_gpu.vtx_transfer_cycle = true;
    m_gpu.vbuf_used = 0U;
    m_gpu.vbuf_cycle = true;
    m_gpu.ibuf_used = 0U;
    m_gpu.ibuf_cycle = true;
}

void VulkanVideo::ReleaseGpuResources()
{
    SubmitCmd();
    SDL_WaitForGPUIdle(m_gpu.device.get());
    for (GpuFenceHandle& fence : m_gpu.frame_fences)
    {
        fence.Reset();
    }
    m_gpu.readback_fence.Reset();
    m_gpu.readback_count = 0U;
    m_gpu.readback_used = 0U;
    m_gpu.psx_pipe.Reset();
    m_gpu.clear_pipe.Reset();
    m_gpu.present_pipe.Reset();
    m_gpu.present_pipe_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    m_gpu.vram_1x.Reset();
    m_gpu.vram_sample.Reset();
    m_gpu.sampler.Reset();
    m_gpu.vbuf.Reset();
    m_gpu.ibuf.Reset();
    m_gpu.clear_vbuf.Reset();
    m_gpu.vtx_transfer.Reset();
    m_gpu.upload_transfer.Reset();
    m_gpu.download_transfer.Reset();
    ResetStagingCursors();
}

bool VulkanVideo::CreateDeviceAndSwapchain(const VideoInitOptions& options, std::string& error_out)
{
    m_gpu.device.reset(CreateVulkanGpuDevice(options.gpu_debug));
    if (!m_gpu.device)
    {
        error_out = std::format(
            "Vulkan graphics driver is unavailable ({}). Install or update Vulkan drivers.",
            SDL_GetError());
        return false;
    }
    core::Log::Info("psyz", "SDL_GPU with driver {}", SDL_GetGPUDeviceDriver(m_gpu.device.get()));

    m_gpu.headless_mode = options.headless;
    m_gpu.window = options.headless ? nullptr : options.window;
    m_gpu.window_claim.Reset();
    if (m_gpu.window == nullptr)
    {
        return true;
    }
    if (SDL_ClaimWindowForGPUDevice(m_gpu.device.get(), m_gpu.window))
    {
        m_gpu.window_claim.Reset(m_gpu.device.get(), m_gpu.window);
        return true;
    }
    error_out = std::format("Vulkan presentation failed ({}).", SDL_GetError());
    return false;
}

void VulkanVideo::ResetSubmittedCmd() noexcept
{
    m_gpu.cmd = nullptr;
    ResetStagingCursors();
}

SDL_GPUCommandBuffer* VulkanVideo::AcquireCmd()
{
    if (m_gpu.cmd == nullptr && m_gpu.device)
    {
        m_gpu.cmd = SDL_AcquireGPUCommandBuffer(m_gpu.device.get());
        if (m_gpu.cmd == nullptr)
        {
            core::Log::Error("psyz", "SDL_AcquireGPUCommandBuffer: {}", SDL_GetError());
        }
    }
    return m_gpu.cmd;
}

void VulkanVideo::SubmitCmd()
{
    if (m_gpu.cmd != nullptr)
    {
        SDL_SubmitGPUCommandBuffer(m_gpu.cmd);
        ResetSubmittedCmd();
    }
}

void VulkanVideo::SubmitFrame()
{
    if (m_gpu.cmd == nullptr)
    {
        return;
    }
    if (m_gpu.window_claim)
    {
        SubmitCmd();
        return;
    }
    SDL_GPUDevice* dev = m_gpu.device.get();
    GpuFenceHandle& fence = m_gpu.frame_fences[m_gpu.frame_fence_idx];
    WaitFence(dev, fence);
    fence.Reset(dev, SDL_SubmitGPUCommandBufferAndAcquireFence(m_gpu.cmd));
    ResetSubmittedCmd();
    m_gpu.frame_fence_idx = (m_gpu.frame_fence_idx + 1U) % kMaxFramesInFlight;
}

SDL_GPUGraphicsPipeline* VulkanVideo::EnsurePresentPipeline(SDL_GPUTextureFormat format)
{
    if (!m_gpu.device || format == SDL_GPU_TEXTUREFORMAT_INVALID)
    {
        return nullptr;
    }
    if (m_gpu.present_pipe && m_gpu.present_pipe_format == format)
    {
        return m_gpu.present_pipe.Get();
    }
    const GpuShaderHandle vs = CreateSpvShader(
        {host::kPresentVertSpv, host::kPresentVertSpvLen, SDL_GPU_SHADERSTAGE_VERTEX, 0U, 0U});
    const GpuShaderHandle fs = CreateSpvShader(
        {host::kPresentFragSpv, host::kPresentFragSpvLen, SDL_GPU_SHADERSTAGE_FRAGMENT, 1U, 1U});
    m_gpu.present_pipe =
        (vs && fs) ? CreateGraphicsPipeline(vs.Get(), fs.Get(), format,
                                            SDL_GPU_PRIMITIVETYPE_TRIANGLELIST, 0U, nullptr, 0U)
                   : GpuPipelineHandle{};
    m_gpu.present_pipe_format = m_gpu.present_pipe ? format : SDL_GPU_TEXTUREFORMAT_INVALID;
    return m_gpu.present_pipe.Get();
}

void VulkanVideo::ConfigureVSync()
{
    SDL_GPUDevice* dev = m_gpu.device.get();
    if (dev == nullptr || !m_gpu.window_claim || m_gpu.window == nullptr)
    {
        return;
    }
    SDL_GPUPresentMode mode = SDL_GPU_PRESENTMODE_VSYNC;
#ifndef __ANDROID__
    if (SDL_WindowSupportsGPUPresentMode(dev, m_gpu.window, SDL_GPU_PRESENTMODE_MAILBOX))
    {
        mode = SDL_GPU_PRESENTMODE_MAILBOX;
    }
    else if (SDL_WindowSupportsGPUPresentMode(dev, m_gpu.window, SDL_GPU_PRESENTMODE_IMMEDIATE))
    {
        mode = SDL_GPU_PRESENTMODE_IMMEDIATE;
    }
#endif
    if (static_cast<int>(mode) == m_gpu.applied_present_mode)
    {
        return;
    }
    if (SDL_SetGPUSwapchainParameters(dev, m_gpu.window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, mode))
    {
        m_gpu.applied_present_mode = static_cast<int>(mode);
    }
}

bool VulkanVideo::Init(const VideoInitOptions& options, std::string& error_out)
{
    if (!CreateDeviceAndSwapchain(options, error_out))
    {
        return false;
    }
    if (!CreateBuffersAndTextures())
    {
        error_out = std::format("Vulkan buffer/texture creation failed ({}).", SDL_GetError());
        return false;
    }
    if (!CreatePipelines())
    {
        error_out = std::format("Vulkan pipeline creation failed ({}).", SDL_GetError());
        return false;
    }
    ConfigureVSync();
    m_gpu.init_ok = true;
    return true;
}

void VulkanVideo::ShutdownDevice()
{
    if (m_gpu.device)
    {
        ReleaseGpuResources();
        m_gpu.window_claim.Reset();
        m_gpu.device.reset();
    }
    m_gpu.window = nullptr;
    m_gpu.init_ok = false;
    m_gpu.swapchain_acquire_warned = false;
    m_gpu.applied_present_mode = -1;
}

void VulkanVideo::OnDisplayChanged()
{
    if (m_gpu.init_ok)
    {
        m_gpu.applied_present_mode = -1;
        ConfigureVSync();
    }
}

void VulkanVideo::OnBeforeSurfaceChange()
{
    if (!m_gpu.device || !m_gpu.init_ok)
    {
        return;
    }
    FlushBuffer();
    SubmitCmd();
    SDL_WaitForGPUIdle(m_gpu.device.get());
}

void VulkanVideo::OnLifecycle(bool in_background) noexcept
{
    const auto next =
        in_background ? SurfaceLifecycleState::Backgrounded : SurfaceLifecycleState::ResumePending;
    m_gpu.surface_lifecycle.store(next, std::memory_order_release);
}

void VulkanVideo::InvalidateStaleSwapchainPipelines()
{
    m_gpu.present_pipe.Reset();
    m_gpu.present_pipe_format = SDL_GPU_TEXTUREFORMAT_INVALID;
}

void VulkanVideo::ConsumePendingSurfaceResume()
{
    if (m_gpu.surface_lifecycle.load(std::memory_order_acquire) !=
        SurfaceLifecycleState::ResumePending)
    {
        return;
    }
    const SurfaceLifecycleState prev =
        m_gpu.surface_lifecycle.exchange(SurfaceLifecycleState::Active, std::memory_order_acq_rel);
    if (prev != SurfaceLifecycleState::ResumePending)
    {
        return;
    }
    OnBeforeSurfaceChange();
    m_gpu.swapchain_acquire_warned = false;
    m_gpu.applied_present_mode = -1;
    InvalidateStaleSwapchainPipelines();
    ConfigureVSync();
}

void VulkanVideo::HardReset()
{
    Reset();
    m_gpu.disp_on = false;
    m_gpu.display_rgb24 = false;
    m_gpu.display_pal = false;
    m_gpu.disp_x = 0;
    m_gpu.disp_y = 0;
    m_gpu.disp_w = static_cast<int>(kDefaultDisplayWidth);
    m_gpu.disp_h = static_cast<int>(kDefaultDisplayHeight);
    m_gpu.disp_horiz = static_cast<int>(kDefaultDisplayWidth);
    m_gpu.disp_v_lines = static_cast<int>(kDefaultDisplayHeight);
    m_gpu.draw_offset_x = 0;
    m_gpu.draw_offset_y = 0;
    m_gpu.area_start_x = 0;
    m_gpu.area_start_y = 0;
    m_gpu.area_end_x = kVramWidth - 1;
    m_gpu.area_end_y = kVramHeight - 1;
    m_gpu.scissor = {0, 0, kVramWidth, kVramHeight};
    if (m_gpu.init_ok && m_gpu.vram_1x)
    {
        const SDL_Rect full{0, 0, kVramWidth, kVramHeight};
        FillTargetRect(m_gpu.vram_1x.Get(), kVramWidth, kVramHeight, full, 0U, 0U, 0U);
        MarkVramDirty(full);
    }
}

psx::FrameInfo VulkanVideo::GetFrameInfo() const
{
    return psx::FrameInfo{
        .display_x = m_gpu.disp_x,
        .display_y = m_gpu.disp_y,
        .display_w = m_gpu.disp_w,
        .display_h = m_gpu.disp_h,
        .color_24bit = m_gpu.display_rgb24,
        .display_on = m_gpu.disp_on,
        .vsync = 0U,
    };
}

std::unique_ptr<IHostVideo> CreateVulkanVideo(const VideoInitOptions& options,
                                              std::string& error_out)
{
    error_out.clear();
    auto video = std::make_unique<VulkanVideo>();
    if (!video->Init(options, error_out))
    {
        return nullptr;
    }
    return video;
}

}
