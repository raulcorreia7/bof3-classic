#include "base/endian.h"
#include "base/math.h"
#include "console/bus/address_space.h"

#include "gpu_sdl3_internal.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <utility>

namespace host
{
namespace gpu_detail
{
namespace
{

void ConvertRgb5551ToRgba(const std::uint16_t* src, std::uint8_t* dst, std::size_t pixels) noexcept
{
    constexpr unsigned kShiftG = 5U;
    constexpr unsigned kShiftB = 10U;
    constexpr unsigned kExpandHi = 3U;
    constexpr unsigned kExpandLo = 2U;
    for (std::size_t i = 0U; i < pixels; ++i)
    {
        const std::uint16_t v = src[i];
        const unsigned r5 = v & static_cast<unsigned>(kChannel5Max);
        const unsigned g5 = (v >> kShiftG) & static_cast<unsigned>(kChannel5Max);
        const unsigned b5 = (v >> kShiftB) & static_cast<unsigned>(kChannel5Max);
        dst[0] = static_cast<std::uint8_t>((r5 << kExpandHi) | (r5 >> kExpandLo));
        dst[1] = static_cast<std::uint8_t>((g5 << kExpandHi) | (g5 >> kExpandLo));
        dst[2] = static_cast<std::uint8_t>((b5 << kExpandHi) | (b5 >> kExpandLo));
        dst[kAlphaChannel] = (v & kStpMask) != 0U ? kOpaqueAlpha : 0U;
        dst += kRgbaBytesPerPixel;
    }
}

std::uint16_t PackRgbaPixelToRgb5551(const std::uint8_t* src) noexcept
{
    constexpr unsigned kShiftG = 5U;
    constexpr unsigned kShiftB = 10U;
    auto v = static_cast<std::uint16_t>(Color8To5(src[0]));
    v = static_cast<std::uint16_t>(v | (Color8To5(src[1]) << kShiftG));
    v = static_cast<std::uint16_t>(v | (Color8To5(src[2]) << kShiftB));
    if (src[kAlphaChannel] >= kAlphaThreshold)
    {
        v = static_cast<std::uint16_t>(v | kStpMask);
    }
    return v;
}

void ConvertRgbaToRgb5551Words(const std::uint8_t* src, std::uint32_t* dst,
                               std::size_t pixels) noexcept
{
    const std::size_t pairs = pixels / 2U;
    for (std::size_t i = 0U; i < pairs; ++i)
    {
        const std::uint16_t lo = PackRgbaPixelToRgb5551(src);
        const std::uint16_t hi = PackRgbaPixelToRgb5551(src + kRgbaBytesPerPixel);
        dst[i] =
            static_cast<std::uint32_t>(lo) | (static_cast<std::uint32_t>(hi) << kHalfWordShift);
        src += static_cast<std::size_t>(kRgbaBytesPerPixel) * 2U;
    }
    if ((pixels & 1U) != 0U)
    {
        std::array<std::uint8_t, sizeof(std::uint16_t)> tail{};
        core::WriteLe16(tail.data(), PackRgbaPixelToRgb5551(src));
        std::memcpy(&dst[pairs], tail.data(), tail.size());
    }
}

void CopyTextureBounced(SDL_GPUCopyPass* copy, SDL_GPUTexture* target, SDL_GPUTexture* staging,
                        const SDL_Rect& src_r, int dst_x, int dst_y)
{
    const SDL_GPUTextureLocation src{
        target, 0U, 0U, static_cast<Uint32>(src_r.x), static_cast<Uint32>(src_r.y), 0U};
    const SDL_GPUTextureLocation bounce{
        staging, 0U, 0U, static_cast<Uint32>(src_r.x), static_cast<Uint32>(src_r.y), 0U};
    const SDL_GPUTextureLocation dst{
        target, 0U, 0U, static_cast<Uint32>(dst_x), static_cast<Uint32>(dst_y), 0U};
    SDL_CopyGPUTextureToTexture(copy, &src, &bounce, static_cast<Uint32>(src_r.w),
                                static_cast<Uint32>(src_r.h), 1U, false);
    SDL_CopyGPUTextureToTexture(copy, &bounce, &dst, static_cast<Uint32>(src_r.w),
                                static_cast<Uint32>(src_r.h), 1U, false);
}

void CopyMoveImageTarget(SDL_GPUCopyPass* copy, SDL_GPUTexture* target, SDL_GPUTexture* staging,
                         const SDL_Rect& src_r, int dst_x, int dst_y, bool overlaps)
{
    if (!overlaps)
    {
        CopyTextureBounced(copy, target, staging, src_r, dst_x, dst_y);
        return;
    }
    for (int row = 0; row < src_r.h; ++row)
    {
        CopyTextureBounced(copy, target, staging, {src_r.x, src_r.y + row, src_r.w, 1}, dst_x,
                           dst_y + row);
    }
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

void CopyTextureRegion(SDL_GPUCopyPass* copy, SDL_GPUTexture* src_tex, SDL_GPUTexture* dst_tex,
                       const SDL_Rect& area)
{
    if (area.w <= 0 || area.h <= 0)
    {
        return;
    }
    const SDL_GPUTextureLocation src{
        src_tex, 0U, 0U, static_cast<Uint32>(area.x), static_cast<Uint32>(area.y), 0U};
    const SDL_GPUTextureLocation dst{
        dst_tex, 0U, 0U, static_cast<Uint32>(area.x), static_cast<Uint32>(area.y), 0U};
    SDL_CopyGPUTextureToTexture(copy, &src, &dst, static_cast<Uint32>(area.w),
                                static_cast<Uint32>(area.h), 1U, false);
}

}

using namespace gpu_detail;

bool VulkanVideo::CreateVramAndSampler()
{
    SDL_GPUDevice* dev = m_gpu.device.get();
    const SDL_GPUTextureUsageFlags rw_usage =
        SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    m_gpu.vram_1x.Reset(dev, CreateTexture2D(dev, kVramWidth, kVramHeight,
                                             SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, rw_usage));
    m_gpu.vram_sample.Reset(dev, CreateTexture2D(dev, kVramWidth, kVramHeight,
                                                 SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                                 SDL_GPU_TEXTUREUSAGE_SAMPLER));

    SDL_GPUSamplerCreateInfo info{};
    info.min_filter = SDL_GPU_FILTER_NEAREST;
    info.mag_filter = SDL_GPU_FILTER_NEAREST;
    info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.max_anisotropy = 1.0F;
    m_gpu.sampler.Reset(dev, SDL_CreateGPUSampler(dev, &info));
    return m_gpu.vram_1x && m_gpu.vram_sample && m_gpu.sampler;
}

bool VulkanVideo::CreateBuffersAndTextures()
{
    if (!CreateVramAndSampler())
    {
        return false;
    }
    SDL_GPUDevice* dev = m_gpu.device.get();
    const auto make_buf = [dev](SDL_GPUBufferUsageFlags usage, std::size_t bytes) -> GpuBufferHandle
    {
        const SDL_GPUBufferCreateInfo info{usage, static_cast<Uint32>(bytes), 0U};
        return {dev, SDL_CreateGPUBuffer(dev, &info)};
    };
    const auto make_xfer = [dev](SDL_GPUTransferBufferUsage usage,
                                 std::size_t bytes) -> GpuTransferBufferHandle
    {
        const SDL_GPUTransferBufferCreateInfo info{usage, static_cast<Uint32>(bytes), 0U};
        return {dev, SDL_CreateGPUTransferBuffer(dev, &info)};
    };
    m_gpu.vbuf = make_buf(SDL_GPU_BUFFERUSAGE_VERTEX, kVbufRingBytes);
    m_gpu.ibuf = make_buf(SDL_GPU_BUFFERUSAGE_INDEX, kIbufRingBytes);
    m_gpu.clear_vbuf = make_buf(SDL_GPU_BUFFERUSAGE_VERTEX, kQuadVertices * sizeof(ClearVertex));
    m_gpu.vtx_transfer = make_xfer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, kVtxTransferRingBytes);
    m_gpu.upload_transfer = make_xfer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, kVramBytes);
    m_gpu.download_transfer = make_xfer(SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, kVramBytes);
    return m_gpu.vbuf && m_gpu.ibuf && m_gpu.clear_vbuf && m_gpu.vtx_transfer &&
           m_gpu.upload_transfer && m_gpu.download_transfer;
}

void VulkanVideo::MarkVramDirty(const SDL_Rect& rect) noexcept
{
    const SDL_Rect clamped = ClampToVram(rect);
    if (clamped.w <= 0 || clamped.h <= 0)
    {
        return;
    }
    m_gpu.vram_dirty = UnionRect(m_gpu.vram_dirty, clamped);
    MarkTileBits(m_gpu.vram_dirty_tiles, clamped);
}

void VulkanVideo::FillTargetRect(SDL_GPUTexture* target, unsigned target_w, unsigned target_h,
                                 const SDL_Rect& area, std::uint8_t r, std::uint8_t g,
                                 std::uint8_t b)
{
    SDL_GPUCommandBuffer* cmd = AcquireCmd();
    if (cmd == nullptr || area.w <= 0 || area.h <= 0)
    {
        return;
    }
    const std::array<ClearVertex, 4> quad = {{
        {static_cast<std::int16_t>(area.x), static_cast<std::int16_t>(area.y), r, g, b, 0U},
        {static_cast<std::int16_t>(area.x + area.w), static_cast<std::int16_t>(area.y), r, g, b,
         0U},
        {static_cast<std::int16_t>(area.x), static_cast<std::int16_t>(area.y + area.h), r, g, b,
         0U},
        {static_cast<std::int16_t>(area.x + area.w), static_cast<std::int16_t>(area.y + area.h), r,
         g, b, 0U},
    }};
    SDL_GPUDevice* dev = m_gpu.device.get();
    Uint32 xfer_off = 0U;
    bool xfer_cycle = true;
    AllocGpuRingSlot(static_cast<Uint32>(sizeof(quad)), kVtxTransferRingBytes,
                     m_gpu.vtx_transfer_used, m_gpu.vtx_transfer_cycle, xfer_off, xfer_cycle);
    auto* mapped = static_cast<std::uint8_t*>(
        SDL_MapGPUTransferBuffer(dev, m_gpu.vtx_transfer.Get(), xfer_cycle));
    if (mapped == nullptr)
    {
        return;
    }
    std::memcpy(mapped + xfer_off, quad.data(), sizeof(quad));
    SDL_UnmapGPUTransferBuffer(dev, m_gpu.vtx_transfer.Get());

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTransferBufferLocation src{m_gpu.vtx_transfer.Get(), xfer_off};
    const SDL_GPUBufferRegion dst{m_gpu.clear_vbuf.Get(), 0U, static_cast<Uint32>(sizeof(quad))};
    SDL_UploadToGPUBuffer(copy, &src, &dst, true);
    SDL_EndGPUCopyPass(copy);

    SDL_GPUColorTargetInfo color_target{};
    color_target.texture = target;
    color_target.load_op = SDL_GPU_LOADOP_LOAD;
    color_target.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color_target, 1U, nullptr);
    SDL_BindGPUGraphicsPipeline(pass, m_gpu.clear_pipe.Get());
    const ClearUbo ubo{static_cast<float>(target_w), static_cast<float>(target_h), 0.0F, 0.0F};
    SDL_PushGPUVertexUniformData(cmd, 0U, &ubo, sizeof(ubo));
    const SDL_GPUBufferBinding vb{m_gpu.clear_vbuf.Get(), 0U};
    SDL_BindGPUVertexBuffers(pass, 0U, &vb, 1U);
    SDL_DrawGPUPrimitives(pass, kClearQuadVertices, 1U, 0U, 0U);
    SDL_EndGPURenderPass(pass);
}

std::uint8_t* VulkanVideo::MapUploadTransfer(Uint32 bytes, Uint32& out_offset)
{
    if (bytes > kVramBytes)
    {
        return nullptr;
    }
    Uint32 aligned = (m_gpu.upload_used + kUploadAlign - 1U) & ~(kUploadAlign - 1U);
    bool cycle = m_gpu.upload_needs_cycle;
    if (cycle || aligned + bytes > kVramBytes)
    {
        aligned = 0U;
        cycle = true;
    }
    auto* base = static_cast<std::uint8_t*>(
        SDL_MapGPUTransferBuffer(m_gpu.device.get(), m_gpu.upload_transfer.Get(), cycle));
    if (base == nullptr)
    {
        return nullptr;
    }
    m_gpu.upload_used = aligned + bytes;
    m_gpu.upload_needs_cycle = false;
    out_offset = aligned;
    return base + aligned;
}

bool VulkanVideo::UploadTransferToTexture(SDL_GPUTexture* dst_tex, Uint32 offset,
                                          Uint32 pixels_per_row, const SDL_Rect& dst_rect)
{
    SDL_GPUCommandBuffer* cmd = AcquireCmd();
    if (cmd == nullptr)
    {
        return false;
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTextureTransferInfo src{m_gpu.upload_transfer.Get(), offset, pixels_per_row,
                                         static_cast<Uint32>(dst_rect.h)};
    const SDL_GPUTextureRegion dst{dst_tex,
                                   0U,
                                   0U,
                                   static_cast<Uint32>(dst_rect.x),
                                   static_cast<Uint32>(dst_rect.y),
                                   0U,
                                   static_cast<Uint32>(dst_rect.w),
                                   static_cast<Uint32>(dst_rect.h),
                                   1U};
    SDL_UploadToGPUTexture(copy, &src, &dst, false);
    SDL_EndGPUCopyPass(copy);
    return true;
}

bool VulkanVideo::UploadLoadImageRegion(const psx::VideoRect& rect, const SDL_Rect& area,
                                        const std::uint16_t* src_words, std::size_t pixels)
{
    const auto bytes = static_cast<Uint32>(pixels * static_cast<std::size_t>(kRgbaBytesPerPixel));
    Uint32 base_offset = 0U;
    std::uint8_t* mapped = MapUploadTransfer(bytes, base_offset);
    if (mapped == nullptr)
    {
        return false;
    }
    ConvertRgb5551ToRgba(src_words, mapped, pixels);
    SDL_UnmapGPUTransferBuffer(m_gpu.device.get(), m_gpu.upload_transfer.Get());

    const auto offset =
        base_offset + static_cast<Uint32>((((area.y - rect.y) * rect.w) + (area.x - rect.x)) *
                                          kRgbaBytesPerPixel);
    if (!UploadTransferToTexture(m_gpu.vram_1x.Get(), offset, static_cast<Uint32>(rect.w), area))
    {
        return false;
    }
    MarkVramDirty(area);
    return true;
}

void VulkanVideo::ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                             std::uint8_t b)
{
    if (rect.w <= 0 || rect.h <= 0 || !m_gpu.device || !m_gpu.vram_1x)
    {
        return;
    }
    FlushBuffer();
    const SDL_Rect area = ClampToVram({rect.x, rect.y, rect.w, rect.h});
    if (area.w <= 0 || area.h <= 0)
    {
        return;
    }
    FillTargetRect(m_gpu.vram_1x.Get(), kVramWidth, kVramHeight, area, To15BitChannel(r),
                   To15BitChannel(g), To15BitChannel(b));
    MarkVramDirty(area);
}

void VulkanVideo::LoadImage(const psx::VideoRect& rect, const std::uint32_t* pixels)
{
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
    const std::uint16_t* src_words = ResolveLoadImageSource(pixels);
    const std::size_t pixel_count =
        static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h);
    (void)UploadLoadImageRegion(rect, area, src_words, pixel_count);
}

void VulkanVideo::StoreImage(const psx::VideoRect& rect, std::uint32_t* pixels)
{
    if (pixels == nullptr || rect.w <= 0 || rect.h <= 0 || rect.x < 0 || rect.y < 0 ||
        rect.x + rect.w > kVramWidth || rect.y + rect.h > kVramHeight || !m_gpu.device ||
        !m_gpu.vram_1x)
    {
        return;
    }
    const Uint32 bytes = static_cast<Uint32>(rect.w) * static_cast<Uint32>(rect.h) *
                         static_cast<Uint32>(kRgbaBytesPerPixel);
    if (m_gpu.readback_count == kMaxPendingStores || m_gpu.readback_used + bytes > kVramBytes)
    {
        (void)ExequeSync();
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
    const SDL_GPUTextureTransferInfo transfer{m_gpu.download_transfer.Get(), m_gpu.readback_used,
                                              static_cast<Uint32>(rect.w),
                                              static_cast<Uint32>(rect.h)};
    SDL_DownloadFromGPUTexture(copy, &region, &transfer);
    SDL_EndGPUCopyPass(copy);
    SDL_GPUDevice* dev = m_gpu.device.get();
    m_gpu.readback_fence.Reset(dev, SDL_SubmitGPUCommandBufferAndAcquireFence(m_gpu.cmd));
    ResetSubmittedCmd();
    m_gpu.readbacks[m_gpu.readback_count++] = {m_gpu.readback_used, rect.w, rect.h, pixels};
    m_gpu.readback_used =
        (m_gpu.readback_used + bytes + kReadbackAlign - 1U) & ~(kReadbackAlign - 1U);
}

int VulkanVideo::ExequeSync()
{
    if (m_gpu.readback_count == 0U)
    {
        return 0;
    }
    SDL_GPUDevice* dev = m_gpu.device.get();
    if (m_gpu.readback_fence)
    {
        SDL_GPUFence* raw = m_gpu.readback_fence.Get();
        SDL_WaitForGPUFences(dev, true, &raw, 1U);
        m_gpu.readback_fence.Reset();
    }
    const auto* mapped = static_cast<const std::uint8_t*>(
        SDL_MapGPUTransferBuffer(dev, m_gpu.download_transfer.Get(), false));
    if (mapped != nullptr)
    {
        for (std::size_t i = 0U; i < m_gpu.readback_count; ++i)
        {
            const ReadbackEntry& entry = m_gpu.readbacks[i];
            ConvertRgbaToRgb5551Words(mapped + entry.offset, entry.dst,
                                      static_cast<std::size_t>(entry.w) *
                                          static_cast<std::size_t>(entry.h));
        }
        SDL_UnmapGPUTransferBuffer(dev, m_gpu.download_transfer.Get());
    }
    m_gpu.readback_count = 0U;
    m_gpu.readback_used = 0U;
    return 0;
}

void VulkanVideo::MoveImage(const psx::VideoRect& rect, unsigned int dst_x, unsigned int dst_y)
{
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
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_Rect src_r{sx, sy, cw, ch};
    const SDL_Rect dst_r{dx, dy, cw, ch};
    const bool overlaps = RectsIntersect(src_r, dst_r);
    CopyMoveImageTarget(copy, m_gpu.vram_1x.Get(), m_gpu.vram_sample.Get(), src_r, dx, dy,
                        overlaps);
    SDL_EndGPUCopyPass(copy);
    MarkVramDirty(dst_r);
}

}
