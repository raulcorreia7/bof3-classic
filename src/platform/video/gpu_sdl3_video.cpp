#include "base/endian.h"
#include "base/log.h"
#include "base/math.h"
#include "console/bus/address_space.h"
#include "console/gpu/video.h"

#include "gpu_sdl3_internal.h"
#include "platform/video/psx_spv.h"
#include "platform/video/video.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <limits>
#include <memory>
#include <string>
#include <utility>

namespace host
{
namespace gpu_video_detail
{
namespace
{

using namespace gpu_detail;
using GpuShaderHandle = core::BoundHandle<SDL_GPUDevice, SDL_GPUShader, SDL_ReleaseGPUShader>;

struct PresentUbo
{
    float src_x = 0.0F;
    float src_y = 0.0F;
    float src_w = 0.0F;
    float src_h = 0.0F;
    float tex_w = 0.0F;
    float tex_h = 0.0F;
    float rgb24_mode = 0.0F;
    float pad1 = 0.0F;
};

SDL_GPUDevice* CreateVulkanGpuDevice(bool debug_mode)
{
    const auto try_create = [debug_mode](const char* driver, std::uint32_t api_ver)
    {
        const SDL_PropertiesID props = SDL_CreateProperties();
        if (props == 0U)
        {
            return static_cast<SDL_GPUDevice*>(nullptr);
        }
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true);
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, debug_mode);
        for (const char* feat :
             {SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN,
              SDL_PROP_GPU_DEVICE_CREATE_FEATURE_DEPTH_CLAMPING_BOOLEAN,
              SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN,
              SDL_PROP_GPU_DEVICE_CREATE_FEATURE_ANISOTROPY_BOOLEAN})
        {
            SDL_SetBooleanProperty(props, feat, false);
        }
        if (driver != nullptr)
        {
            SDL_SetStringProperty(props, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, driver);
        }
        SDL_GPUVulkanOptions vk_opts{};
        if (api_ver != 0U)
        {
            vk_opts.vulkan_api_version = api_ver;
            SDL_SetPointerProperty(props, SDL_PROP_GPU_DEVICE_CREATE_VULKAN_OPTIONS_POINTER,
                                   &vk_opts);
        }
        SDL_GPUDevice* dev = SDL_CreateGPUDeviceWithProperties(props);
        SDL_DestroyProperties(props);
        return dev;
    };
    for (const std::uint32_t ver : {(1U << 22U) | (1U << 12U), 1U << 22U, 0U})
    {
        if (SDL_GPUDevice* dev = try_create("vulkan", ver); dev != nullptr)
        {
            return dev;
        }
    }
    return try_create(nullptr, 0U);
}

GpuShaderHandle CreateSpvShader(SDL_GPUDevice* dev, const std::uint8_t* spv, std::size_t len,
                                SDL_GPUShaderStage stage, std::uint32_t samplers,
                                std::uint32_t ubos)
{
    if ((SDL_GetGPUShaderFormats(dev) & SDL_GPU_SHADERFORMAT_SPIRV) == 0U)
    {
        core::Log::Error("psyz", "SDL_GPU device does not support Vulkan SPIR-V shaders");
        return {};
    }
    SDL_GPUShaderCreateInfo info{};
    info.stage = stage;
    info.format = SDL_GPU_SHADERFORMAT_SPIRV;
    info.code = spv;
    info.code_size = len;
    info.entrypoint = "main";
    info.num_samplers = samplers;
    info.num_uniform_buffers = ubos;
    SDL_GPUShader* shader = SDL_CreateGPUShader(dev, &info);
    if (shader == nullptr)
    {
        core::Log::Error("psyz", "SDL_CreateGPUShader: {}", SDL_GetError());
    }
    return {dev, shader};
}

GpuPipelineHandle CreateGraphicsPipeline(SDL_GPUDevice* dev, SDL_GPUShader* vs, SDL_GPUShader* fs,
                                         SDL_GPUTextureFormat format, Uint32 pitch = 0U,
                                         const SDL_GPUVertexAttribute* attribs = nullptr,
                                         Uint32 num_attribs = 0U)
{
    const SDL_GPUVertexBufferDescription vb_desc{0U, pitch, SDL_GPU_VERTEXINPUTRATE_VERTEX, 0U};
    SDL_GPUColorTargetDescription target{};
    target.format = format;
    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.rasterizer_state.enable_depth_clip = true;
    info.vertex_shader = vs;
    info.fragment_shader = fs;
    if (attribs != nullptr && num_attribs > 0U)
    {
        info.vertex_input_state = {&vb_desc, 1U, attribs, num_attribs};
    }
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    info.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
    info.target_info.color_target_descriptions = &target;
    info.target_info.num_color_targets = 1U;
    info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUGraphicsPipeline* pipe = SDL_CreateGPUGraphicsPipeline(dev, &info);
    if (pipe == nullptr)
    {
        core::Log::Error("psyz", "SDL_CreateGPUGraphicsPipeline: {}", SDL_GetError());
    }
    return {dev, pipe};
}

void ResetSubmittedCmd(GpuContext& gpu) noexcept
{
    gpu.cmd = nullptr;
    gpu.upload_used = gpu.vtx_transfer_used = gpu.vbuf_used = gpu.ibuf_used = 0U;
    gpu.upload_needs_cycle = gpu.vtx_transfer_cycle = gpu.vbuf_cycle = gpu.ibuf_cycle = true;
}

void ClearColorTarget(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* tex, SDL_FColor color)
{
    SDL_GPUColorTargetInfo target{};
    target.texture = tex;
    target.clear_color = color;
    target.load_op = SDL_GPU_LOADOP_CLEAR;
    target.store_op = SDL_GPU_STOREOP_STORE;
    if (SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &target, 1U, nullptr);
        pass != nullptr)
    {
        SDL_EndGPURenderPass(pass);
    }
}

void ConvertRgb5551ToRgba(const std::uint16_t* src, std::uint8_t* dst, std::size_t pixels) noexcept
{
    for (std::size_t i = 0U; i < pixels; ++i, dst += 4)
    {
        const std::uint16_t v = src[i];
        const unsigned r5 = v & 31U;
        const unsigned g5 = (v >> 5U) & 31U;
        const unsigned b5 = (v >> 10U) & 31U;
        dst[0] = static_cast<std::uint8_t>((r5 << 3U) | (r5 >> 2U));
        dst[1] = static_cast<std::uint8_t>((g5 << 3U) | (g5 >> 2U));
        dst[2] = static_cast<std::uint8_t>((b5 << 3U) | (b5 >> 2U));
        dst[3] = (v & 0x8000U) != 0U ? kOpaqueAlpha : 0U;
    }
}

void ConvertRgbaToRgb5551Words(const std::uint8_t* src, std::uint32_t* dst,
                               std::size_t pixels) noexcept
{
    const auto pack = [](const std::uint8_t* p) noexcept
    {
        const auto c5 = [](std::uint8_t c) noexcept
        { return core::DivRoundNearest(static_cast<unsigned>(c) * 31U, 255U); };
        return static_cast<std::uint16_t>(c5(p[0]) | (c5(p[1]) << 5U) | (c5(p[2]) << 10U) |
                                          (p[3] >= 0x80U ? 0x8000U : 0U));
    };
    const std::size_t pairs = pixels / 2U;
    for (std::size_t i = 0U; i < pairs; ++i, src += 8)
    {
        dst[i] = static_cast<std::uint32_t>(pack(src)) |
                 (static_cast<std::uint32_t>(pack(src + 4)) << 16U);
    }
    if ((pixels & 1U) != 0U)
    {
        std::array<std::uint8_t, 2> tail{};
        core::WriteLe16(tail.data(), pack(src));
        std::memcpy(&dst[pairs], tail.data(), tail.size());
    }
}

void CopyTextureBounced(SDL_GPUCopyPass* copy, SDL_GPUTexture* target, SDL_GPUTexture* staging,
                        const SDL_Rect& r, int dst_x, int dst_y)
{
    const SDL_GPUTextureLocation src{
        target, 0U, 0U, static_cast<Uint32>(r.x), static_cast<Uint32>(r.y), 0U};
    const SDL_GPUTextureLocation mid{
        staging, 0U, 0U, static_cast<Uint32>(r.x), static_cast<Uint32>(r.y), 0U};
    const SDL_GPUTextureLocation dst{
        target, 0U, 0U, static_cast<Uint32>(dst_x), static_cast<Uint32>(dst_y), 0U};
    SDL_CopyGPUTextureToTexture(copy, &src, &mid, static_cast<Uint32>(r.w),
                                static_cast<Uint32>(r.h), 1U, false);
    SDL_CopyGPUTextureToTexture(copy, &mid, &dst, static_cast<Uint32>(r.w),
                                static_cast<Uint32>(r.h), 1U, false);
}

const std::uint16_t* ResolveLoadImageSource(const std::uint32_t* p)
{
    const auto raw_addr = reinterpret_cast<std::uintptr_t>(p);
    if (raw_addr <= std::numeric_limits<std::uint32_t>::max())
    {
        const auto guest = static_cast<std::uint32_t>(raw_addr);
        if (psx::InRam(guest) || psx::InScratchpad(guest))
        {
            return reinterpret_cast<const std::uint16_t*>(psx::HostPointer(guest));
        }
    }
    return reinterpret_cast<const std::uint16_t*>(p);
}

}
}

VulkanVideo::~VulkanVideo()
{
    if (m_gpu.device)
    {
        SubmitCmd();
        SDL_WaitForGPUIdle(m_gpu.device.get());
    }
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
        gpu_video_detail::ResetSubmittedCmd(m_gpu);
    }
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
    if (m_gpu.applied_present_mode != mode &&
        SDL_SetGPUSwapchainParameters(dev, m_gpu.window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, mode))
    {
        m_gpu.applied_present_mode = mode;
    }
}

bool VulkanVideo::Init(const VideoInitOptions& options, std::string& error_out)
{
    using namespace gpu_detail;
    using namespace gpu_video_detail;
    m_gpu.device.reset(CreateVulkanGpuDevice(options.gpu_debug));
    if (!m_gpu.device)
    {
        error_out = std::format(
            "Vulkan graphics driver is unavailable ({}). Install or update Vulkan drivers.",
            SDL_GetError());
        return false;
    }
    SDL_GPUDevice* dev = m_gpu.device.get();
    core::Log::Info("psyz", "SDL_GPU with driver {}", SDL_GetGPUDeviceDriver(dev));
    m_gpu.window = options.headless ? nullptr : options.window;
    if (m_gpu.window != nullptr)
    {
        if (!SDL_ClaimWindowForGPUDevice(dev, m_gpu.window))
        {
            error_out = std::format("Vulkan presentation failed ({}).", SDL_GetError());
            return false;
        }
        m_gpu.window_claim.Reset(dev, m_gpu.window);
    }

    const auto make_tex = [dev](SDL_GPUTextureUsageFlags usage)
    {
        const SDL_GPUTextureCreateInfo info{SDL_GPU_TEXTURETYPE_2D,
                                            SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                            usage,
                                            static_cast<Uint32>(kVramWidth),
                                            static_cast<Uint32>(kVramHeight),
                                            1U,
                                            1U,
                                            SDL_GPU_SAMPLECOUNT_1,
                                            0U};
        return GpuTextureHandle{dev, SDL_CreateGPUTexture(dev, &info)};
    };
    const auto make_buf = [dev](SDL_GPUBufferUsageFlags usage, Uint32 bytes)
    {
        const SDL_GPUBufferCreateInfo info{usage, bytes, 0U};
        return GpuBufferHandle{dev, SDL_CreateGPUBuffer(dev, &info)};
    };
    const auto make_xfer = [dev](SDL_GPUTransferBufferUsage usage, Uint32 bytes)
    {
        const SDL_GPUTransferBufferCreateInfo info{usage, bytes, 0U};
        return GpuTransferBufferHandle{dev, SDL_CreateGPUTransferBuffer(dev, &info)};
    };

    m_gpu.vram_1x = make_tex(SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
    m_gpu.vram_sample = make_tex(SDL_GPU_TEXTUREUSAGE_SAMPLER);
    SDL_GPUSamplerCreateInfo sinfo{};
    sinfo.min_filter = sinfo.mag_filter = SDL_GPU_FILTER_NEAREST;
    sinfo.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    sinfo.address_mode_u = sinfo.address_mode_v = sinfo.address_mode_w =
        SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sinfo.max_anisotropy = 1.0F;
    m_gpu.sampler.Reset(dev, SDL_CreateGPUSampler(dev, &sinfo));
    m_gpu.vbuf = make_buf(SDL_GPU_BUFFERUSAGE_VERTEX, kVbufRingBytes);
    m_gpu.ibuf = make_buf(SDL_GPU_BUFFERUSAGE_INDEX, kIbufRingBytes);
    m_gpu.vtx_transfer = make_xfer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, kVtxTransferRingBytes);
    m_gpu.upload_transfer = make_xfer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, kVramBytes);
    m_gpu.download_transfer = make_xfer(SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, kVramBytes);
    if (!m_gpu.vram_1x || !m_gpu.vram_sample || !m_gpu.sampler || !m_gpu.vbuf || !m_gpu.ibuf ||
        !m_gpu.vtx_transfer || !m_gpu.upload_transfer || !m_gpu.download_transfer)
    {
        error_out = std::format("Vulkan buffer/texture creation failed ({}).", SDL_GetError());
        return false;
    }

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
    const GpuShaderHandle vs = CreateSpvShader(dev, host::kPsxVertSpv, host::kPsxVertSpvLen,
                                               SDL_GPU_SHADERSTAGE_VERTEX, 0U, 1U);
    const GpuShaderHandle fs = CreateSpvShader(dev, host::kPsxFragSpv, host::kPsxFragSpvLen,
                                               SDL_GPU_SHADERSTAGE_FRAGMENT, 1U, 1U);
    if (vs && fs)
    {
        m_gpu.psx_pipe =
            CreateGraphicsPipeline(dev, vs.Get(), fs.Get(), SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                   static_cast<Uint32>(sizeof(GpuVertex)), kPsxAttribs.data(),
                                   static_cast<Uint32>(kPsxAttribs.size()));
    }
    if (!m_gpu.psx_pipe)
    {
        error_out = std::format("Vulkan pipeline creation failed ({}).", SDL_GetError());
        return false;
    }
    ConfigureVSync();
    return true;
}

void VulkanVideo::OnDisplayChanged()
{
    if (m_gpu.device)
    {
        m_gpu.applied_present_mode.reset();
        ConfigureVSync();
    }
}

void VulkanVideo::OnBeforeSurfaceChange()
{
    if (m_gpu.device)
    {
        FlushBuffer();
        SubmitCmd();
        SDL_WaitForGPUIdle(m_gpu.device.get());
    }
}

void VulkanVideo::HardReset()
{
    using namespace gpu_detail;
    Reset();
    m_gpu.disp_on = m_gpu.display_rgb24 = m_gpu.display_pal = false;
    m_gpu.disp_x = m_gpu.disp_y = m_gpu.draw_offset_x = m_gpu.draw_offset_y = 0;
    m_gpu.disp_w = m_gpu.disp_horiz = 256;
    m_gpu.disp_h = m_gpu.disp_v_lines = 240;
    m_gpu.area_start_x = m_gpu.area_start_y = 0;
    m_gpu.area_end_x = kVramWidth - 1;
    m_gpu.area_end_y = kVramHeight - 1;
    m_gpu.scissor = {0, 0, kVramWidth, kVramHeight};
    if (m_gpu.device && m_gpu.vram_1x)
    {
        if (SDL_GPUCommandBuffer* cmd = AcquireCmd(); cmd != nullptr)
        {
            gpu_video_detail::ClearColorTarget(cmd, m_gpu.vram_1x.Get(), {0.0F, 0.0F, 0.0F, 0.0F});
            MarkTileBits(m_gpu.vram_dirty_tiles, {0, 0, kVramWidth, kVramHeight});
        }
    }
}

void VulkanVideo::ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                             std::uint8_t b)
{
    using namespace gpu_detail;
    if (rect.w <= 0 || rect.h <= 0 || !m_gpu.device || !m_gpu.vram_1x)
    {
        return;
    }
    FlushBuffer();
    const int w = std::min(static_cast<int>(rect.w), kVramWidth);
    const int h = std::min(static_cast<int>(rect.h), kVramHeight);
    const int x0 =
        static_cast<int>(static_cast<unsigned>(rect.x) & static_cast<unsigned>(kVramWidth - 1));
    const int y0 =
        static_cast<int>(static_cast<unsigned>(rect.y) & static_cast<unsigned>(kVramHeight - 1));
    const std::array<std::pair<int, int>, 2> xs{
        {{x0, std::min(w, kVramWidth - x0)}, {0, std::max(0, x0 + w - kVramWidth)}}};
    const std::array<std::pair<int, int>, 2> ys{
        {{y0, std::min(h, kVramHeight - y0)}, {0, std::max(0, y0 + h - kVramHeight)}}};
    GpuVertex tmpl{};
    tmpl.tpage = kTpageNoTextureBit;
    tmpl.r = r;
    tmpl.g = g;
    tmpl.b = b;
    tmpl.a = kOpaqueAlpha;
    for (const auto& [sy, sh] : ys)
    {
        for (const auto& [sx, sw] : xs)
        {
            if (sh > 0 && sw > 0)
            {
                EmitQuad({.x0 = sx,
                          .y0 = sy,
                          .x1 = sx + sw,
                          .y1 = sy + sh,
                          .tmpl = tmpl,
                          .raw_vram = true});
            }
        }
    }
    FlushBatch(true);
}

void VulkanVideo::LoadImage(const psx::VideoRect& rect, const std::uint32_t* pixels)
{
    using namespace gpu_detail;
    using namespace gpu_video_detail;
    if (pixels == nullptr || rect.w <= 0 || rect.h <= 0 ||
        rect.w * rect.h > kVramWidth * kVramHeight || !m_gpu.device || !m_gpu.vram_1x)
    {
        return;
    }
    FlushBuffer();
    const SDL_Rect area = ClampToVram({rect.x, rect.y, rect.w, rect.h});
    if (area.w <= 0 || area.h <= 0)
    {
        return;
    }
    const std::size_t count = static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h);
    const auto bytes = static_cast<Uint32>(count * 4U);
    if (bytes > kVramBytes)
    {
        return;
    }
    Uint32 base_offset = 0U;
    bool cycle = true;
    AllocGpuRingSlot(bytes, kVramBytes, m_gpu.upload_used, m_gpu.upload_needs_cycle, base_offset,
                     cycle);
    auto* base = static_cast<std::uint8_t*>(
        SDL_MapGPUTransferBuffer(m_gpu.device.get(), m_gpu.upload_transfer.Get(), cycle));
    if (base == nullptr)
    {
        return;
    }
    ConvertRgb5551ToRgba(ResolveLoadImageSource(pixels), base + base_offset, count);
    SDL_UnmapGPUTransferBuffer(m_gpu.device.get(), m_gpu.upload_transfer.Get());

    SDL_GPUCommandBuffer* cmd = AcquireCmd();
    if (cmd == nullptr)
    {
        return;
    }
    const auto offset =
        base_offset + static_cast<Uint32>((((area.y - rect.y) * rect.w) + (area.x - rect.x)) * 4);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTextureTransferInfo src{m_gpu.upload_transfer.Get(), offset,
                                         static_cast<Uint32>(rect.w), static_cast<Uint32>(area.h)};
    const SDL_GPUTextureRegion dst{m_gpu.vram_1x.Get(),
                                   0U,
                                   0U,
                                   static_cast<Uint32>(area.x),
                                   static_cast<Uint32>(area.y),
                                   0U,
                                   static_cast<Uint32>(area.w),
                                   static_cast<Uint32>(area.h),
                                   1U};
    SDL_UploadToGPUTexture(copy, &src, &dst, false);
    SDL_EndGPUCopyPass(copy);
    MarkTileBits(m_gpu.vram_dirty_tiles, area);
}

void VulkanVideo::StoreImage(const psx::VideoRect& rect, std::uint32_t* pixels)
{
    using namespace gpu_detail;
    using namespace gpu_video_detail;
    if (pixels == nullptr || rect.w <= 0 || rect.h <= 0 || rect.x < 0 || rect.y < 0 ||
        rect.x + rect.w > kVramWidth || rect.y + rect.h > kVramHeight || !m_gpu.device ||
        !m_gpu.vram_1x)
    {
        return;
    }
    FlushBuffer();
    SDL_GPUCommandBuffer* cmd = AcquireCmd();
    if (cmd == nullptr)
    {
        return;
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTextureRegion region{m_gpu.vram_1x.Get(),
                                      0U,
                                      0U,
                                      static_cast<Uint32>(rect.x),
                                      static_cast<Uint32>(rect.y),
                                      0U,
                                      static_cast<Uint32>(rect.w),
                                      static_cast<Uint32>(rect.h),
                                      1U};
    const SDL_GPUTextureTransferInfo transfer{m_gpu.download_transfer.Get(), 0U,
                                              static_cast<Uint32>(rect.w),
                                              static_cast<Uint32>(rect.h)};
    SDL_DownloadFromGPUTexture(copy, &region, &transfer);
    SDL_EndGPUCopyPass(copy);
    SDL_GPUDevice* dev = m_gpu.device.get();
    const GpuFenceHandle fence(dev, SDL_SubmitGPUCommandBufferAndAcquireFence(m_gpu.cmd));
    ResetSubmittedCmd(m_gpu);
    if (fence)
    {
        SDL_GPUFence* raw = fence.Get();
        SDL_WaitForGPUFences(dev, true, &raw, 1U);
    }
    const auto* mapped = static_cast<const std::uint8_t*>(
        SDL_MapGPUTransferBuffer(dev, m_gpu.download_transfer.Get(), false));
    if (mapped != nullptr)
    {
        ConvertRgbaToRgb5551Words(
            mapped, pixels, static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h));
        SDL_UnmapGPUTransferBuffer(dev, m_gpu.download_transfer.Get());
    }
}

void VulkanVideo::MoveImage(const psx::VideoRect& rect, unsigned int dst_x, unsigned int dst_y)
{
    using namespace gpu_detail;
    using namespace gpu_video_detail;
    if ((std::cmp_equal(rect.x, dst_x) && std::cmp_equal(rect.y, dst_y)) || !m_gpu.device ||
        !m_gpu.vram_1x)
    {
        return;
    }
    FlushBuffer();
    const int sx = core::Clamp(static_cast<int>(rect.x), 0, kVramWidth - 1);
    const int sy = core::Clamp(static_cast<int>(rect.y), 0, kVramHeight - 1);
    const int dx = core::Clamp(static_cast<int>(dst_x), 0, kVramWidth - 1);
    const int dy = core::Clamp(static_cast<int>(dst_y), 0, kVramHeight - 1);
    const int cw =
        core::Clamp(static_cast<int>(rect.w), 0, std::min(kVramWidth - sx, kVramWidth - dx));
    const int ch =
        core::Clamp(static_cast<int>(rect.h), 0, std::min(kVramHeight - sy, kVramHeight - dy));
    if (cw <= 0 || ch <= 0)
    {
        return;
    }
    SDL_GPUCommandBuffer* cmd = AcquireCmd();
    if (cmd == nullptr)
    {
        return;
    }
    const bool overlaps = sx < dx + cw && dx < sx + cw && sy < dy + ch && dy < sy + ch;
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    if (!overlaps)
    {
        CopyTextureBounced(copy, m_gpu.vram_1x.Get(), m_gpu.vram_sample.Get(), {sx, sy, cw, ch}, dx,
                           dy);
    }
    else
    {
        for (int row = 0; row < ch; ++row)
        {
            CopyTextureBounced(copy, m_gpu.vram_1x.Get(), m_gpu.vram_sample.Get(),
                               {sx, sy + row, cw, 1}, dx, dy + row);
        }
    }
    SDL_EndGPUCopyPass(copy);
    MarkTileBits(m_gpu.vram_dirty_tiles, {dx, dy, cw, ch});
}

void VulkanVideo::Present(bool flush_pending)
{
    using namespace gpu_detail;
    using namespace gpu_video_detail;
    if (!m_gpu.device || m_gpu.surface_lifecycle.load(std::memory_order_acquire) ==
                             SurfaceLifecycleState::Backgrounded)
    {
        return;
    }
    if (m_gpu.surface_lifecycle.load(std::memory_order_acquire) ==
            SurfaceLifecycleState::ResumePending &&
        m_gpu.surface_lifecycle.exchange(SurfaceLifecycleState::Active,
                                         std::memory_order_acq_rel) ==
            SurfaceLifecycleState::ResumePending)
    {
        OnBeforeSurfaceChange();
        m_gpu.swapchain_acquire_warned = false;
        m_gpu.applied_present_mode.reset();
        m_gpu.present_pipe.Reset();
        m_gpu.present_pipe_format = SDL_GPU_TEXTUREFORMAT_INVALID;
        ConfigureVSync();
    }
    if (flush_pending)
    {
        FlushBuffer();
    }
    const bool visible =
        m_gpu.window_claim && m_gpu.window != nullptr &&
        (SDL_GetWindowFlags(m_gpu.window) & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)) == 0U;
    if (visible)
    {
        SDL_GPUCommandBuffer* cmd = AcquireCmd();
        if (cmd == nullptr)
        {
            return;
        }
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
        }
        else
        {
            m_gpu.swapchain_acquire_warned = false;
            SDL_GPUDevice* dev = m_gpu.device.get();
            const SDL_GPUTextureFormat fmt =
                (swapchain != nullptr && sc_w > 0U && sc_h > 0U)
                    ? SDL_GetGPUSwapchainTextureFormat(dev, m_gpu.window)
                    : SDL_GPU_TEXTUREFORMAT_INVALID;
            if (fmt != SDL_GPU_TEXTUREFORMAT_INVALID && !m_gpu.disp_on)
            {
                ClearColorTarget(cmd, swapchain, {0.0F, 0.0F, 0.0F, 1.0F});
            }
            else if (fmt != SDL_GPU_TEXTUREFORMAT_INVALID && m_gpu.sampler)
            {
                if (!m_gpu.present_pipe || m_gpu.present_pipe_format != fmt)
                {
                    const GpuShaderHandle vs =
                        CreateSpvShader(dev, host::kPresentVertSpv, host::kPresentVertSpvLen,
                                        SDL_GPU_SHADERSTAGE_VERTEX, 0U, 0U);
                    const GpuShaderHandle fs =
                        CreateSpvShader(dev, host::kPresentFragSpv, host::kPresentFragSpvLen,
                                        SDL_GPU_SHADERSTAGE_FRAGMENT, 1U, 1U);
                    m_gpu.present_pipe = (vs && fs)
                                             ? CreateGraphicsPipeline(dev, vs.Get(), fs.Get(), fmt)
                                             : GpuPipelineHandle{};
                    m_gpu.present_pipe_format =
                        m_gpu.present_pipe ? fmt : SDL_GPU_TEXTUREFORMAT_INVALID;
                }
                const float aspect =
                    ConsoleDisplayAspect(m_gpu.disp_horiz, m_gpu.disp_v_lines, m_gpu.display_pal);
                const PresentLayout layout = ComputePresentLayout(
                    static_cast<int>(sc_w), static_cast<int>(sc_h),
                    {m_gpu.disp_x, m_gpu.disp_y, m_gpu.disp_w, m_gpu.disp_h}, aspect);
                if (m_gpu.present_pipe && layout.src.w > 0 && layout.src.h > 0 &&
                    layout.dst.w > 0 && layout.dst.h > 0)
                {
                    SDL_GPUColorTargetInfo target{};
                    target.texture = swapchain;
                    target.clear_color = {0.0F, 0.0F, 0.0F, 1.0F};
                    target.load_op = SDL_GPU_LOADOP_CLEAR;
                    target.store_op = SDL_GPU_STOREOP_STORE;
                    if (SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &target, 1U, nullptr);
                        pass != nullptr)
                    {
                        const SDL_GPUViewport vp{static_cast<float>(layout.dst.x),
                                                 static_cast<float>(layout.dst.y),
                                                 static_cast<float>(layout.dst.w),
                                                 static_cast<float>(layout.dst.h),
                                                 0.0F,
                                                 1.0F};
                        const SDL_GPUTextureSamplerBinding bind{m_gpu.vram_1x.Get(),
                                                                m_gpu.sampler.Get()};
                        const PresentUbo ubo{
                            static_cast<float>(layout.src.x),  static_cast<float>(layout.src.y),
                            static_cast<float>(layout.src.w),  static_cast<float>(layout.src.h),
                            static_cast<float>(kVramWidth),    static_cast<float>(kVramHeight),
                            m_gpu.display_rgb24 ? 1.0F : 0.0F, 0.0F};
                        SDL_BindGPUGraphicsPipeline(pass, m_gpu.present_pipe.Get());
                        SDL_SetGPUViewport(pass, &vp);
                        SDL_BindGPUFragmentSamplers(pass, 0U, &bind, 1U);
                        SDL_PushGPUFragmentUniformData(cmd, 0U, &ubo, sizeof(ubo));
                        SDL_DrawGPUPrimitives(pass, 3U, 1U, 0U, 0U);
                        SDL_EndGPURenderPass(pass);
                    }
                }
            }
        }
    }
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
    if (m_gpu.headless_fence)
    {
        SDL_GPUFence* raw = m_gpu.headless_fence.Get();
        SDL_WaitForGPUFences(dev, true, &raw, 1U);
    }
    m_gpu.headless_fence.Reset(dev, SDL_SubmitGPUCommandBufferAndAcquireFence(m_gpu.cmd));
    ResetSubmittedCmd(m_gpu);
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
