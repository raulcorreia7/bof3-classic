#pragma once

#include "base/math.h"
#include "base/raii.h"
#include "console/gpu/video.h"

#include "platform/video/video.h"
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_rect.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>

namespace host
{
namespace gpu_detail
{

struct GpuDeviceDeleter
{
    void operator()(SDL_GPUDevice* dev) const noexcept
    {
        if (dev != nullptr)
        {
            SDL_DestroyGPUDevice(dev);
        }
    }
};

using GpuDeviceHandle = core::UniqueHandle<SDL_GPUDevice, GpuDeviceDeleter>;
using GpuTextureHandle = core::BoundHandle<SDL_GPUDevice, SDL_GPUTexture, SDL_ReleaseGPUTexture>;
using GpuBufferHandle = core::BoundHandle<SDL_GPUDevice, SDL_GPUBuffer, SDL_ReleaseGPUBuffer>;
using GpuTransferBufferHandle =
    core::BoundHandle<SDL_GPUDevice, SDL_GPUTransferBuffer, SDL_ReleaseGPUTransferBuffer>;
using GpuPipelineHandle =
    core::BoundHandle<SDL_GPUDevice, SDL_GPUGraphicsPipeline, SDL_ReleaseGPUGraphicsPipeline>;
using GpuSamplerHandle = core::BoundHandle<SDL_GPUDevice, SDL_GPUSampler, SDL_ReleaseGPUSampler>;
using GpuFenceHandle = core::BoundHandle<SDL_GPUDevice, SDL_GPUFence, SDL_ReleaseGPUFence>;
using GpuWindowClaimHandle =
    core::BoundHandle<SDL_GPUDevice, SDL_Window, SDL_ReleaseWindowFromGPUDevice>;

inline constexpr int kVramWidth = 1024;
inline constexpr int kVramHeight = 512;
inline constexpr std::uint32_t kVramBytes =
    static_cast<std::uint32_t>(kVramWidth) * static_cast<std::uint32_t>(kVramHeight) * 4U;
inline constexpr std::size_t kMaxVertices = 4096U;
inline constexpr std::size_t kMaxIndices = (kMaxVertices / 4U) * 6U;
inline constexpr std::uint32_t kGpuRingAlign = 16U;
inline constexpr std::uint32_t kGpuRingSlots = 4U;

inline constexpr std::uint16_t kTpageMask = 0x01FFU;
inline constexpr std::uint16_t kTpagePolygonBit = 0x2000U;
inline constexpr std::uint16_t kTpageDitherBit = 0x4000U;
inline constexpr std::uint16_t kTpageNoTextureBit = 0x8000U;
inline constexpr std::uint8_t kSemiAlpha = 0x80U;
inline constexpr std::uint8_t kOpaqueAlpha = 0xFFU;
inline constexpr std::uint32_t kDefaultTwin = 0x0000FFFFU;

inline constexpr std::size_t kVramTileRows = 32U;
inline constexpr int kVramTileShift = 4;
inline constexpr int kVramTileCols = kVramWidth >> kVramTileShift;

using VramTileMask = std::array<std::uint64_t, kVramTileRows>;

struct GpuVertex
{
    std::int16_t x = 0;
    std::int16_t y = 0;
    std::int16_t u = 0;
    std::int16_t v = 0;
    std::uint16_t clut = 0;
    std::uint16_t tpage = 0;
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    std::uint8_t a = 0;
    std::uint32_t twin = kDefaultTwin;
    std::int16_t u_min = 0;
    std::int16_t v_min = 0;
    std::int16_t u_max = 0;
    std::int16_t v_max = 0;
};

static_assert(std::is_trivially_copyable_v<GpuVertex>);

struct QuadDesc
{
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
    int u0 = 0;
    int v0 = 0;
    int u1 = 0;
    int v1 = 0;
    GpuVertex tmpl{};
    bool textured = false;
    bool semi = false;
    bool check_hazard = false;
    bool raw_vram = false;
};

enum class SurfaceLifecycleState : std::uint8_t
{
    Active = 0,
    Backgrounded = 1,
    ResumePending = 2,
};

// Destruction order matters: device and window_claim must outlive all GPU resources below them.
struct GpuContext
{
    SDL_Window* window = nullptr;
    GpuDeviceHandle device;
    GpuWindowClaimHandle window_claim;
    bool swapchain_acquire_warned = false;
    std::atomic<SurfaceLifecycleState> surface_lifecycle{SurfaceLifecycleState::Active};

    GpuTextureHandle vram_1x;
    GpuTextureHandle vram_sample;
    GpuSamplerHandle sampler;
    GpuBufferHandle vbuf;
    GpuBufferHandle ibuf;
    GpuTransferBufferHandle vtx_transfer;
    GpuTransferBufferHandle upload_transfer;
    GpuTransferBufferHandle download_transfer;
    std::uint32_t upload_used = 0U;
    bool upload_needs_cycle = true;
    std::uint32_t vtx_transfer_used = 0U;
    bool vtx_transfer_cycle = true;
    std::uint32_t vbuf_used = 0U;
    bool vbuf_cycle = true;
    std::uint32_t ibuf_used = 0U;
    bool ibuf_cycle = true;
    std::uint32_t batch_vbuf_offset = 0U;
    std::uint32_t batch_ibuf_offset = 0U;
    GpuPipelineHandle psx_pipe;
    GpuPipelineHandle present_pipe;
    SDL_GPUTextureFormat present_pipe_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUCommandBuffer* cmd = nullptr;
    GpuFenceHandle headless_fence;

    std::array<GpuVertex, kMaxVertices> vertices{};
    std::array<std::uint16_t, kMaxIndices> indices{};
    std::size_t vertex_count = 0U;
    std::size_t index_count = 0U;
    bool batch_has_texture = false;
    bool batch_has_semitrans = false;
    VramTileMask pending_tiles{};
    VramTileMask batch_sample_tiles{};
    VramTileMask vram_dirty_tiles{};

    std::uint16_t cur_tpage = 0U;
    std::uint32_t cur_twin = kDefaultTwin;
    bool tex_flip_x = false;
    bool tex_flip_y = false;
    bool dither_flag = false;
    bool set_mask = false;
    bool check_mask = false;

    bool disp_on = false;
    bool display_rgb24 = false;
    bool display_pal = false;
    int disp_x = 0;
    int disp_y = 0;
    int disp_w = 256;
    int disp_h = 240;
    int disp_horiz = 256;
    int disp_v_lines = 240;
    int draw_offset_x = 0;
    int draw_offset_y = 0;
    int area_start_x = 0;
    int area_start_y = 0;
    int area_end_x = kVramWidth - 1;
    int area_end_y = kVramHeight - 1;
    SDL_Rect scissor{0, 0, kVramWidth, kVramHeight};

    std::optional<SDL_GPUPresentMode> applied_present_mode;
};

inline constexpr std::uint32_t kVbufBatchBytes =
    static_cast<std::uint32_t>(kMaxVertices * sizeof(GpuVertex));
inline constexpr std::uint32_t kIbufBatchBytes =
    static_cast<std::uint32_t>(kMaxIndices * sizeof(std::uint16_t));
inline constexpr std::uint32_t kVbufRingBytes = kVbufBatchBytes * kGpuRingSlots;
inline constexpr std::uint32_t kIbufRingBytes = kIbufBatchBytes * kGpuRingSlots;
inline constexpr std::uint32_t kVtxTransferRingBytes =
    (((kVbufBatchBytes + kGpuRingAlign - 1U) & ~(kGpuRingAlign - 1U)) +
     ((kIbufBatchBytes + kGpuRingAlign - 1U) & ~(kGpuRingAlign - 1U))) *
    kGpuRingSlots;

inline Uint32 AlignRingBytes(Uint32 bytes) noexcept
{
    return (bytes + kGpuRingAlign - 1U) & ~(kGpuRingAlign - 1U);
}

inline void AllocGpuRingSlot(Uint32 bytes, Uint32 capacity, Uint32& used, bool& needs_cycle,
                             Uint32& out_offset, bool& out_cycle) noexcept
{
    Uint32 offset = AlignRingBytes(used);
    bool cycle = needs_cycle;
    if (cycle || offset + bytes > capacity)
    {
        offset = 0U;
        cycle = true;
    }
    used = offset + bytes;
    needs_cycle = false;
    out_offset = offset;
    out_cycle = cycle;
}

inline SDL_Rect ClampToVram(const SDL_Rect& r) noexcept
{
    const int x0 = core::Clamp(r.x, 0, kVramWidth);
    const int y0 = core::Clamp(r.y, 0, kVramHeight);
    return {x0, y0, core::Clamp(r.x + r.w, x0, kVramWidth) - x0,
            core::Clamp(r.y + r.h, y0, kVramHeight) - y0};
}

inline std::uint64_t VramTileRowMask(int x0, int x1) noexcept
{
    const int t0 = core::Clamp(x0 >> kVramTileShift, 0, kVramTileCols - 1);
    const int t1 = core::Clamp((x1 - 1) >> kVramTileShift, t0, kVramTileCols - 1);
    const int count = t1 - t0 + 1;
    return count >= kVramTileCols
               ? ~0ULL
               : (((1ULL << static_cast<unsigned>(count)) - 1ULL) << static_cast<unsigned>(t0));
}

inline void MarkTileBits(VramTileMask& tiles, const SDL_Rect& area) noexcept
{
    const SDL_Rect c = ClampToVram(area);
    if (c.w <= 0 || c.h <= 0)
    {
        return;
    }
    const std::uint64_t mask = VramTileRowMask(c.x, c.x + c.w);
    for (int row = c.y >> kVramTileShift; row <= (c.y + c.h - 1) >> kVramTileShift; ++row)
    {
        tiles[static_cast<std::size_t>(row)] |= mask;
    }
}

inline bool OverlapsTileBits(const VramTileMask& tiles, const SDL_Rect& area) noexcept
{
    const SDL_Rect c = ClampToVram(area);
    if (c.w <= 0 || c.h <= 0)
    {
        return false;
    }
    const std::uint64_t mask = VramTileRowMask(c.x, c.x + c.w);
    for (int row = c.y >> kVramTileShift; row <= (c.y + c.h - 1) >> kVramTileShift; ++row)
    {
        if ((tiles[static_cast<std::size_t>(row)] & mask) != 0ULL)
        {
            return true;
        }
    }
    return false;
}

inline SDL_Rect TileMaskBounds(const VramTileMask& tiles) noexcept
{
    std::uint64_t cols = 0ULL;
    int r0 = static_cast<int>(kVramTileRows);
    int r1 = -1;
    for (int row = 0; row < static_cast<int>(kVramTileRows); ++row)
    {
        if (const std::uint64_t bits = tiles[static_cast<std::size_t>(row)]; bits != 0ULL)
        {
            cols |= bits;
            r0 = std::min(r0, row);
            r1 = row;
        }
    }
    if (cols == 0ULL)
    {
        return {0, 0, 0, 0};
    }
    const int c0 = std::countr_zero(cols);
    const int c1 = (kVramTileCols - 1) - std::countl_zero(cols);
    return {c0 << kVramTileShift, r0 << kVramTileShift, (c1 - c0 + 1) << kVramTileShift,
            (r1 - r0 + 1) << kVramTileShift};
}

}

class VulkanVideo final : public IHostVideo
{
public:
    VulkanVideo() = default;
    ~VulkanVideo() override;

    VulkanVideo(const VulkanVideo&) = delete;
    VulkanVideo& operator=(const VulkanVideo&) = delete;
    VulkanVideo(VulkanVideo&&) = delete;
    VulkanVideo& operator=(VulkanVideo&&) = delete;

    [[nodiscard]] bool Init(const VideoInitOptions& options, std::string& error_out);
    void Present(bool flush_pending = true) override;

    [[nodiscard]] std::string_view RendererName() const noexcept override { return "vulkan"; }

    void OnDisplayChanged() override;
    void OnBeforeSurfaceChange() override;

    void OnLifecycle(bool in_background) noexcept override
    {
        m_gpu.surface_lifecycle.store(in_background
                                          ? gpu_detail::SurfaceLifecycleState::Backgrounded
                                          : gpu_detail::SurfaceLifecycleState::ResumePending,
                                      std::memory_order_release);
    }

    void Reset() override;
    void HardReset() override;

    void DisplayEnable(bool on) override { m_gpu.disp_on = on; }

    void DisplayArea(unsigned int x, unsigned int y) override
    {
        m_gpu.disp_x = static_cast<int>(x);
        m_gpu.disp_y = static_cast<int>(y);
    }

    void DisplayHorizontalRange(unsigned int start, unsigned int end) override
    {
        m_gpu.disp_horiz = static_cast<int>(end - start) / 10;
    }

    void DisplayVerticalRange(unsigned int start, unsigned int end) override
    {
        if (end > start)
        {
            m_gpu.disp_v_lines = static_cast<int>(end - start);
        }
    }

    void SetDisplayMode(const psx::VideoDisplayMode& mode) override;
    void SetTexpageMode(const psx::VideoTexpageMode& mode) override;
    void SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                          unsigned int off_y) override;
    void SetAreaStart(int x, int y) override;
    void SetAreaEnd(int x, int y) override;
    void SetOffset(int x, int y) override;
    void SetMask(int set_mask, int check_mask) override;
    void ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                    std::uint8_t b) override;
    void LoadImage(const psx::VideoRect& rect, const std::uint32_t* pixels) override;
    void StoreImage(const psx::VideoRect& rect, std::uint32_t* pixels) override;
    void MoveImage(const psx::VideoRect& rect, unsigned int dst_x, unsigned int dst_y) override;
    int PushPrim(const std::uint32_t* packets, int max_len) override;

    void FlushBuffer() override { FlushBatch(false); }

    int ExequeSync() override { return 0; }

    [[nodiscard]] psx::FrameInfo GetFrameInfo() const override
    {
        return {m_gpu.disp_x,
                m_gpu.disp_y,
                m_gpu.disp_w,
                m_gpu.disp_h,
                m_gpu.display_rgb24,
                m_gpu.disp_on,
                0U};
    }

private:
    [[nodiscard]] SDL_GPUCommandBuffer* AcquireCmd();
    void SubmitCmd();
    void ConfigureVSync();
    void FlushBatch(bool is_clear);
    void EmitQuad(const gpu_detail::QuadDesc& q);
    void AppendVertices(const gpu_detail::GpuVertex* verts, std::size_t n_verts,
                        const std::uint16_t* idx, std::size_t n_idx, bool is_textured, bool is_semi,
                        const SDL_Rect& box, std::uint16_t tpage = 0U, std::uint16_t clut = 0U);
    void FlushForHazard(bool is_textured, bool is_semi, std::uint16_t tpage, std::uint16_t clut,
                        const SDL_Rect& box, std::size_t need_verts, std::size_t need_indices);
    void UpdateScissor();

    gpu_detail::GpuContext m_gpu;
};

}
