#pragma once

#include "console/gpu/video.h"

#include "platform/video/sdl_video_internal.h"
#include "platform/video/video.h"
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_rect.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace host
{
namespace gpu_detail
{

template <typename Owner, typename T, void (*ReleaseFn)(Owner*, T*)> class BoundHandle
{
public:
    constexpr BoundHandle() noexcept = default;

    constexpr BoundHandle(Owner* owner, T* handle) noexcept
        : m_owner(handle != nullptr ? owner : nullptr), m_handle(handle)
    {
    }

    BoundHandle(BoundHandle&& other) noexcept
        : m_owner(std::exchange(other.m_owner, nullptr)),
          m_handle(std::exchange(other.m_handle, nullptr))
    {
    }

    BoundHandle& operator=(BoundHandle&& other) noexcept
    {
        if (this != &other)
        {
            Reset();
            m_owner = std::exchange(other.m_owner, nullptr);
            m_handle = std::exchange(other.m_handle, nullptr);
        }
        return *this;
    }

    BoundHandle(const BoundHandle&) = delete;
    BoundHandle& operator=(const BoundHandle&) = delete;

    ~BoundHandle() noexcept { Reset(); }

    void Reset(Owner* owner = nullptr, T* handle = nullptr) noexcept
    {
        if (m_owner != nullptr && m_handle != nullptr)
        {
            ReleaseFn(m_owner, m_handle);
        }
        m_owner = handle != nullptr ? owner : nullptr;
        m_handle = handle;
    }

    [[nodiscard]] T* Get() const noexcept { return m_handle; }

    explicit operator bool() const noexcept { return m_handle != nullptr; }

private:
    Owner* m_owner = nullptr;
    T* m_handle = nullptr;
};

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

using GpuDeviceHandle = std::unique_ptr<SDL_GPUDevice, GpuDeviceDeleter>;
using GpuTextureHandle = BoundHandle<SDL_GPUDevice, SDL_GPUTexture, SDL_ReleaseGPUTexture>;
using GpuBufferHandle = BoundHandle<SDL_GPUDevice, SDL_GPUBuffer, SDL_ReleaseGPUBuffer>;
using GpuTransferBufferHandle =
    BoundHandle<SDL_GPUDevice, SDL_GPUTransferBuffer, SDL_ReleaseGPUTransferBuffer>;
using GpuPipelineHandle =
    BoundHandle<SDL_GPUDevice, SDL_GPUGraphicsPipeline, SDL_ReleaseGPUGraphicsPipeline>;
using GpuSamplerHandle = BoundHandle<SDL_GPUDevice, SDL_GPUSampler, SDL_ReleaseGPUSampler>;
using GpuFenceHandle = BoundHandle<SDL_GPUDevice, SDL_GPUFence, SDL_ReleaseGPUFence>;
using GpuWindowClaimHandle = BoundHandle<SDL_GPUDevice, SDL_Window, SDL_ReleaseWindowFromGPUDevice>;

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

enum class SurfaceState : std::uint8_t
{
    Active = 0,
    Lost = 1,
    RestorePending = 2,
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

struct RingAlloc
{
    Uint32 offset = 0U;
    bool cycle = true;
};

struct RingCursor
{
    Uint32 used = 0U;
    bool needs_cycle = true;

    void Reset() noexcept
    {
        used = 0U;
        needs_cycle = true;
    }

    [[nodiscard]] RingAlloc Alloc(Uint32 bytes, Uint32 capacity) noexcept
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
        return {offset, cycle};
    }
};

inline SDL_Rect ClampToVram(const SDL_Rect& r) noexcept
{
    const int x0 = std::clamp(r.x, 0, kVramWidth);
    const int y0 = std::clamp(r.y, 0, kVramHeight);
    return {x0, y0, std::clamp(r.x + r.w, x0, kVramWidth) - x0,
            std::clamp(r.y + r.h, y0, kVramHeight) - y0};
}

inline std::uint64_t VramTileRowMask(int x0, int x1) noexcept
{
    const int t0 = std::clamp(x0 >> kVramTileShift, 0, kVramTileCols - 1);
    const int t1 = std::clamp((x1 - 1) >> kVramTileShift, t0, kVramTileCols - 1);
    const int count = t1 - t0 + 1;
    return count >= kVramTileCols
               ? ~0ULL
               : (((1ULL << static_cast<unsigned>(count)) - 1ULL) << static_cast<unsigned>(t0));
}

inline bool ApplyTileMask(VramTileMask* write_tiles, const VramTileMask* read_tiles,
                          const SDL_Rect& area, bool wrap_x = false) noexcept
{
    const SDL_Rect c = ClampToVram(area);
    if (c.w <= 0 || c.h <= 0)
    {
        return false;
    }
    std::uint64_t mask = VramTileRowMask(c.x, c.x + c.w);
    if (wrap_x && area.x + area.w > kVramWidth)
    {
        mask |= VramTileRowMask(0, std::min(area.x + area.w - kVramWidth, kVramWidth));
    }
    for (int row = c.y >> kVramTileShift; row <= (c.y + c.h - 1) >> kVramTileShift; ++row)
    {
        const auto idx = static_cast<std::size_t>(row);
        if (write_tiles != nullptr)
        {
            (*write_tiles)[idx] |= mask;
        }
        if (read_tiles != nullptr && ((*read_tiles)[idx] & mask) != 0ULL)
        {
            return true;
        }
    }
    return false;
}

inline void MarkTileBits(VramTileMask& tiles, const SDL_Rect& area, bool wrap_x = false) noexcept
{
    (void)ApplyTileMask(&tiles, nullptr, area, wrap_x);
}

inline bool OverlapsTileBits(const VramTileMask& tiles, const SDL_Rect& area,
                             bool wrap_x = false) noexcept
{
    return ApplyTileMask(nullptr, &tiles, area, wrap_x);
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

    [[nodiscard]] bool Init(SDL_Window* window, bool gpu_debug, std::string& error_out);
    void Present(bool flush = true) override;

    [[nodiscard]] std::string_view RendererName() const noexcept override { return "vulkan"; }

    [[nodiscard]] bool IsDriverVsyncActive() const noexcept override
    {
        return m_applied_present_mode == SDL_GPU_PRESENTMODE_VSYNC;
    }

    void OnSurfaceLost() noexcept override
    {
        m_surface_state.store(gpu_detail::SurfaceState::Lost, std::memory_order_release);
    }

    void OnSurfaceRestored() noexcept override
    {
        m_surface_state.store(gpu_detail::SurfaceState::RestorePending, std::memory_order_release);
    }

    void Reset() override;
    void HardReset() override;

    void DisplayEnable(bool on) override { m_disp_on = on; }

    void DisplayArea(unsigned int x, unsigned int y) override
    {
        m_disp_x = static_cast<int>(x);
        m_disp_y = static_cast<int>(y);
    }

    void DisplayHorizontalRange(unsigned int start, unsigned int end) override
    {
        m_disp_horiz = static_cast<int>(end - start) / 10;
    }

    void DisplayVerticalRange(unsigned int start, unsigned int end) override
    {
        if (end > start)
        {
            m_disp_v_lines = static_cast<int>(end - start);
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
        return {m_disp_x, m_disp_y, m_disp_w, m_disp_h, m_display_rgb24, m_disp_on, 0U};
    }

private:
    [[nodiscard]] SDL_GPUCommandBuffer* AcquireCmd();
    void ResetSubmittedCmd() noexcept;
    void SubmitCmd();
    void ConfigureVSync();
    void EnsurePresentPipeline(SDL_GPUTextureFormat fmt);
    void ResetBatchBuffer() noexcept;
    void FlushBatch(bool is_clear);
    void EmitQuad(const gpu_detail::QuadDesc& q);
    void AppendVertices(const gpu_detail::GpuVertex* verts, std::size_t n_verts,
                        const std::uint16_t* idx, std::size_t n_idx, bool is_textured, bool is_semi,
                        const SDL_Rect& box, std::uint16_t tpage = 0U, std::uint16_t clut = 0U);
    void FlushForHazard(bool is_textured, bool is_semi, std::uint16_t tpage, std::uint16_t clut,
                        const SDL_Rect& box, std::size_t need_verts, std::size_t need_indices);
    [[nodiscard]] SDL_Rect ClipVertexBounds(const gpu_detail::GpuVertex* verts,
                                            std::size_t count) const noexcept;
    void UpdateScissor();

    // Destruction order matters: m_device and m_window_claim must outlive all GPU resources below.
    SDL_Window* m_window = nullptr;
    gpu_detail::GpuDeviceHandle m_device;
    gpu_detail::GpuWindowClaimHandle m_window_claim;
    gpu_detail::GpuTextureHandle m_vram_1x;
    gpu_detail::GpuTextureHandle m_vram_sample;
    gpu_detail::GpuSamplerHandle m_sampler;
    gpu_detail::GpuBufferHandle m_vbuf;
    gpu_detail::GpuBufferHandle m_ibuf;
    gpu_detail::GpuTransferBufferHandle m_vtx_transfer;
    gpu_detail::GpuTransferBufferHandle m_upload_transfer;
    gpu_detail::GpuTransferBufferHandle m_download_transfer;
    gpu_detail::GpuPipelineHandle m_psx_pipe;
    gpu_detail::GpuPipelineHandle m_present_pipe;
    SDL_GPUTextureFormat m_present_pipe_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUCommandBuffer* m_cmd = nullptr;
    gpu_detail::RingCursor m_upload_ring{};
    gpu_detail::RingCursor m_vtx_transfer_ring{};
    gpu_detail::RingCursor m_vbuf_ring{};
    gpu_detail::RingCursor m_ibuf_ring{};
    std::atomic<gpu_detail::SurfaceState> m_surface_state{gpu_detail::SurfaceState::Active};
    std::optional<SDL_GPUPresentMode> m_applied_present_mode;
    bool m_swapchain_acquire_warned = false;

    std::array<gpu_detail::GpuVertex, gpu_detail::kMaxVertices> m_vertices{};
    std::array<std::uint16_t, gpu_detail::kMaxIndices> m_indices{};
    std::size_t m_vertex_count = 0U;
    std::size_t m_index_count = 0U;
    bool m_batch_has_texture = false;
    bool m_batch_has_semitrans = false;
    gpu_detail::VramTileMask m_pending_tiles{};
    gpu_detail::VramTileMask m_batch_sample_tiles{};
    gpu_detail::VramTileMask m_vram_dirty_tiles{};

    std::uint16_t m_cur_tpage = 0U;
    std::uint32_t m_cur_twin = gpu_detail::kDefaultTwin;
    bool m_tex_flip_x = false;
    bool m_tex_flip_y = false;
    bool m_dither_flag = false;
    bool m_set_mask = false;
    bool m_check_mask = false;

    bool m_disp_on = false;
    bool m_display_rgb24 = false;
    bool m_display_pal = false;
    int m_disp_x = 0;
    int m_disp_y = 0;
    int m_disp_w = 256;
    int m_disp_h = 240;
    int m_disp_horiz = 256;
    int m_disp_v_lines = 240;
    int m_draw_offset_x = 0;
    int m_draw_offset_y = 0;
    int m_area_start_x = 0;
    int m_area_start_y = 0;
    int m_area_end_x = gpu_detail::kVramWidth - 1;
    int m_area_end_y = gpu_detail::kVramHeight - 1;
    SDL_Rect m_scissor{0, 0, gpu_detail::kVramWidth, gpu_detail::kVramHeight};
};

}
