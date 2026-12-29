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
using GpuShaderHandle = core::BoundHandle<SDL_GPUDevice, SDL_GPUShader, SDL_ReleaseGPUShader>;
using GpuSamplerHandle = core::BoundHandle<SDL_GPUDevice, SDL_GPUSampler, SDL_ReleaseGPUSampler>;
using GpuFenceHandle = core::BoundHandle<SDL_GPUDevice, SDL_GPUFence, SDL_ReleaseGPUFence>;
using GpuWindowClaimHandle =
    core::BoundHandle<SDL_GPUDevice, SDL_Window, SDL_ReleaseWindowFromGPUDevice>;

inline constexpr int kVramWidth = 1024;
inline constexpr int kVramHeight = 512;
inline constexpr std::uint32_t kVramBytes =
    static_cast<std::uint32_t>(kVramWidth) * static_cast<std::uint32_t>(kVramHeight) * 4U;
inline constexpr std::uint32_t kUploadAlign = 16U;
inline constexpr std::size_t kMaxVertices = 4096U;
inline constexpr std::size_t kMaxIndices = (kMaxVertices / 4U) * 6U;
inline constexpr std::uint32_t kGpuRingAlign = 16U;
inline constexpr std::uint32_t kGpuRingSlots = 4U;
inline constexpr std::size_t kMaxPendingStores = 16U;
inline constexpr std::uint32_t kReadbackAlign = 512U;
inline constexpr std::size_t kMaxFramesInFlight = 2U;
inline constexpr int kHorizRangeDivisor = 10;

inline constexpr std::uint16_t kTpageMask = 0x01FFU;
inline constexpr std::uint16_t kTpageDitherFlag = 0x0200U;
inline constexpr std::uint16_t kTpagePolygonBit = 0x2000U;
inline constexpr std::uint16_t kTpageDitherBit = 0x4000U;
inline constexpr std::uint16_t kTpageNoTextureBit = 0x8000U;
inline constexpr std::uint8_t kPrimSemiTrans = 0x02U;
inline constexpr std::uint8_t kPrimTextured = 0x04U;
inline constexpr std::uint8_t kPrimExtraVertex = 0x08U;
inline constexpr std::uint8_t kPrimGouraud = 0x10U;
inline constexpr std::uint8_t kPrimTriangle = 0x20U;
inline constexpr std::uint8_t kPrimTypeMask = 0x60U;
inline constexpr std::uint8_t kPrimLineFlag = 0x40U;
inline constexpr std::uint8_t kPrimTileFlag = 0x60U;
inline constexpr std::uint8_t kNeutralTint = 0x80U;
inline constexpr std::uint8_t kSemiAlpha = 0x80U;
inline constexpr std::uint8_t kOpaqueAlpha = 0xFFU;
inline constexpr std::uint32_t kDefaultTwin = 0x0000FFFFU;
inline constexpr unsigned kCoordBits = 11U;
inline constexpr int kChannel5Max = 31;
inline constexpr int kChannel8Max = 255;
inline constexpr unsigned kColor8To5Shift = 3U;
inline constexpr std::size_t kAlphaChannel = 3U;
inline constexpr std::size_t kTriVertices = 3U;
inline constexpr std::size_t kQuadVertices = 4U;
inline constexpr std::size_t kQuadIndices = 6U;
inline constexpr Uint32 kClearQuadVertices = 4U;
inline constexpr Uint32 kPresentTriangleVertices = 3U;
inline constexpr unsigned kHalfWordShift = 16U;
inline constexpr std::uint32_t kByteMask = 0xFFU;
inline constexpr unsigned kByteShift = 8U;
inline constexpr unsigned kTopByteShift = 24U;
inline constexpr unsigned kTwoBitMask = 3U;
inline constexpr std::uint32_t kTileWidthMask = 0x3FFU;
inline constexpr std::uint32_t kTileHeightMask = 0x1FFU;
inline constexpr std::uint16_t kStpMask = 0x8000U;
inline constexpr std::uint8_t kAlphaThreshold = 0x80U;
inline constexpr int kRgbaBytesPerPixel = 4;
inline constexpr std::uint32_t kDefaultDisplayWidth = 256U;
inline constexpr std::uint32_t kDefaultDisplayHeight = 240U;
inline constexpr std::uint32_t kWidth320 = 320U;
inline constexpr std::uint32_t kWidth384 = 384U;
inline constexpr std::uint32_t kWidth512 = 512U;
inline constexpr std::uint32_t kWidth640 = 640U;
inline constexpr std::uint32_t kHeight480 = 480U;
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

struct ClearVertex
{
    std::int16_t x = 0;
    std::int16_t y = 0;
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    std::uint8_t a = 0;
};

struct VertexUbo
{
    float draw_offset_x = 0.0F;
    float draw_offset_y = 0.0F;
    float half_pixel_x = 0.0F;
    float half_pixel_y = 0.0F;
    float target_width = 0.0F;
    float target_height = 0.0F;
    float poly_shift_x = 0.0F;
    float poly_shift_y = 0.0F;
};

struct FragUbo
{
    std::uint32_t set_mask = 0U;
    std::uint32_t check_mask = 0U;
    std::uint32_t pad0 = 0U;
    std::uint32_t pad1 = 0U;
};

struct ClearUbo
{
    float target_width = 0.0F;
    float target_height = 0.0F;
    float pad0 = 0.0F;
    float pad1 = 0.0F;
};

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

struct ReadbackEntry
{
    std::uint32_t offset = 0U;
    int w = 0;
    int h = 0;
    std::uint32_t* dst = nullptr;
};

enum class SurfaceLifecycleState : std::uint8_t
{
    Active = 0,
    Backgrounded = 1,
    ResumePending = 2,
};

struct ScopedRenderPass
{
    SDL_GPURenderPass* pass = nullptr;

    ScopedRenderPass() noexcept = default;

    explicit ScopedRenderPass(SDL_GPURenderPass* p) noexcept : pass(p) {}

    ~ScopedRenderPass()
    {
        if (pass != nullptr)
        {
            SDL_EndGPURenderPass(pass);
        }
    }

    ScopedRenderPass(const ScopedRenderPass&) = delete;
    ScopedRenderPass& operator=(const ScopedRenderPass&) = delete;

    ScopedRenderPass(ScopedRenderPass&& other) noexcept : pass(other.pass) { other.pass = nullptr; }

    ScopedRenderPass& operator=(ScopedRenderPass&& other) noexcept
    {
        if (this != &other)
        {
            if (pass != nullptr)
            {
                SDL_EndGPURenderPass(pass);
            }
            pass = other.pass;
            other.pass = nullptr;
        }
        return *this;
    }

    [[nodiscard]] explicit operator bool() const noexcept { return pass != nullptr; }

    [[nodiscard]] SDL_GPURenderPass* Get() const noexcept { return pass; }
};

struct GpuContext
{
    SDL_Window* window = nullptr;
    GpuDeviceHandle device;
    GpuWindowClaimHandle window_claim;
    bool swapchain_acquire_warned = false;
    bool headless_mode = false;
    bool init_ok = false;
    std::atomic<SurfaceLifecycleState> surface_lifecycle{SurfaceLifecycleState::Active};

    GpuTextureHandle vram_1x;
    GpuTextureHandle vram_sample;
    GpuSamplerHandle sampler;
    GpuBufferHandle vbuf;
    GpuBufferHandle ibuf;
    GpuBufferHandle clear_vbuf;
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
    GpuPipelineHandle clear_pipe;
    GpuPipelineHandle present_pipe;
    SDL_GPUTextureFormat present_pipe_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUCommandBuffer* cmd = nullptr;
    std::array<GpuFenceHandle, kMaxFramesInFlight> frame_fences{};
    std::size_t frame_fence_idx = 0U;

    std::array<ReadbackEntry, kMaxPendingStores> readbacks{};
    std::size_t readback_count = 0U;
    std::uint32_t readback_used = 0U;
    GpuFenceHandle readback_fence;

    std::array<GpuVertex, kMaxVertices> vertices{};
    std::array<std::uint16_t, kMaxIndices> indices{};
    std::size_t vertex_count = 0U;
    std::size_t index_count = 0U;
    bool batch_has_texture = false;
    bool batch_has_semitrans = false;
    VramTileMask pending_tiles{};
    VramTileMask batch_sample_tiles{};
    SDL_Rect vram_dirty{0, 0, 0, 0};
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
    int disp_w = static_cast<int>(kDefaultDisplayWidth);
    int disp_h = static_cast<int>(kDefaultDisplayHeight);
    int disp_horiz = static_cast<int>(kDefaultDisplayWidth);
    int disp_v_lines = static_cast<int>(kDefaultDisplayHeight);
    int draw_offset_x = 0;
    int draw_offset_y = 0;
    int area_start_x = 0;
    int area_start_y = 0;
    int area_end_x = kVramWidth - 1;
    int area_end_y = kVramHeight - 1;
    SDL_Rect scissor{0, 0, kVramWidth, kVramHeight};

    int applied_present_mode = -1;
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
    const Uint32 aligned_off = AlignRingBytes(used);
    bool cycle = needs_cycle;
    Uint32 offset = aligned_off;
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

inline std::uint8_t Color5To8(unsigned c5) noexcept
{
    return static_cast<std::uint8_t>(core::DivRoundNearest(c5 * kChannel8Max, kChannel5Max));
}

inline unsigned Color8To5(unsigned c8) noexcept
{
    return core::DivRoundNearest(c8 * kChannel5Max, kChannel8Max);
}

inline std::uint8_t To15BitChannel(std::uint8_t c) noexcept
{
    return Color5To8(static_cast<unsigned>(c) >> kColor8To5Shift);
}

inline bool RectsIntersect(const SDL_Rect& a, const SDL_Rect& b) noexcept
{
    return a.w > 0 && a.h > 0 && b.w > 0 && b.h > 0 && a.x < b.x + b.w && b.x < a.x + a.w &&
           a.y < b.y + b.h && b.y < a.y + a.h;
}

inline SDL_Rect UnionRect(const SDL_Rect& a, const SDL_Rect& b) noexcept
{
    if (a.w <= 0 || a.h <= 0)
    {
        return b;
    }
    if (b.w <= 0 || b.h <= 0)
    {
        return a;
    }
    const int x0 = a.x < b.x ? a.x : b.x;
    const int y0 = a.y < b.y ? a.y : b.y;
    const int x1 = (a.x + a.w) > (b.x + b.w) ? (a.x + a.w) : (b.x + b.w);
    const int y1 = (a.y + a.h) > (b.y + b.h) ? (a.y + a.h) : (b.y + b.h);
    return {x0, y0, x1 - x0, y1 - y0};
}

inline SDL_Rect ClampToVram(const SDL_Rect& r) noexcept
{
    const int x0 = core::Clamp(r.x, 0, kVramWidth);
    const int y0 = core::Clamp(r.y, 0, kVramHeight);
    const int x1 = core::Clamp(r.x + r.w, x0, kVramWidth);
    const int y1 = core::Clamp(r.y + r.h, y0, kVramHeight);
    return {x0, y0, x1 - x0, y1 - y0};
}

inline std::uint64_t VramTileRowMask(int x0, int x1) noexcept
{
    const int t0 = core::Clamp(x0 >> kVramTileShift, 0, kVramTileCols - 1);
    const int t1 = core::Clamp((x1 - 1) >> kVramTileShift, t0, kVramTileCols - 1);
    const int count = t1 - t0 + 1;
    if (count >= kVramTileCols)
    {
        return ~0ULL;
    }
    return ((1ULL << static_cast<unsigned>(count)) - 1ULL) << static_cast<unsigned>(t0);
}

inline void MarkTileBits(VramTileMask& tiles, const SDL_Rect& area) noexcept
{
    const SDL_Rect c = ClampToVram(area);
    if (c.w <= 0 || c.h <= 0)
    {
        return;
    }
    const std::uint64_t mask = VramTileRowMask(c.x, c.x + c.w);
    const int r0 = c.y >> kVramTileShift;
    const int r1 = (c.y + c.h - 1) >> kVramTileShift;
    for (int row = r0; row <= r1; ++row)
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
    const int r0 = c.y >> kVramTileShift;
    const int r1 = (c.y + c.h - 1) >> kVramTileShift;
    for (int row = r0; row <= r1; ++row)
    {
        if ((tiles[static_cast<std::size_t>(row)] & mask) != 0ULL)
        {
            return true;
        }
    }
    return false;
}

inline bool TilesOverlap(const VramTileMask& a, const VramTileMask& b) noexcept
{
    for (std::size_t row = 0U; row < kVramTileRows; ++row)
    {
        if ((a[row] & b[row]) != 0ULL)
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
        const std::uint64_t bits = tiles[static_cast<std::size_t>(row)];
        if (bits != 0ULL)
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

SDL_GPUTexture* CreateTexture2D(SDL_GPUDevice* dev, unsigned w, unsigned h,
                                SDL_GPUTextureFormat format, SDL_GPUTextureUsageFlags usage);
void CopyTextureRegion(SDL_GPUCopyPass* copy, SDL_GPUTexture* src_tex, SDL_GPUTexture* dst_tex,
                       const SDL_Rect& area);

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
    void OnLifecycle(bool in_background) noexcept override;

    void Reset() override;
    void HardReset() override;
    void DisplayEnable(bool on) override;
    void DisplayArea(unsigned int x, unsigned int y) override;
    void DisplayHorizontalRange(unsigned int start, unsigned int end) override;
    void DisplayVerticalRange(unsigned int start, unsigned int end) override;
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
    void FlushBuffer() override;
    int ExequeSync() override;

    [[nodiscard]] psx::FrameInfo GetFrameInfo() const override;

private:
    struct SpvShaderDesc
    {
        const std::uint8_t* spv = nullptr;
        std::size_t spv_len = 0U;
        SDL_GPUShaderStage stage = SDL_GPU_SHADERSTAGE_VERTEX;
        std::uint32_t samplers = 0U;
        std::uint32_t uniform_buffers = 0U;
    };

    struct PolygonFlags
    {
        bool textured = false;
        bool gouraud = false;
        bool semi = false;
        bool quad = false;
        bool shade = false;
    };

    struct TileSpec
    {
        int x = 0;
        int y = 0;
        int w = 0;
        int h = 0;
        int tu = 0;
        int tv = 0;
        std::uint16_t clut = 0U;
        std::uint32_t color_word = 0U;
        bool textured = false;
        bool semi = false;
        bool shade = false;
    };

    // Device & command buffer management (gpu_sdl3_device.cpp)
    [[nodiscard]] gpu_detail::GpuShaderHandle CreateSpvShader(const SpvShaderDesc& desc) const;
    [[nodiscard]] gpu_detail::GpuPipelineHandle
    CreateGraphicsPipeline(SDL_GPUShader* vs, SDL_GPUShader* fs, SDL_GPUTextureFormat format,
                           SDL_GPUPrimitiveType prim, Uint32 pitch,
                           const SDL_GPUVertexAttribute* attribs, Uint32 num_attribs) const;
    [[nodiscard]] bool CreatePipelines();
    void ResetStagingCursors() noexcept;
    void ReleaseGpuResources();
    [[nodiscard]] bool CreateDeviceAndSwapchain(const VideoInitOptions& options,
                                                std::string& error_out);
    void ResetSubmittedCmd() noexcept;
    [[nodiscard]] SDL_GPUCommandBuffer* AcquireCmd();
    void SubmitCmd();
    void SubmitFrame();
    [[nodiscard]] SDL_GPUGraphicsPipeline* EnsurePresentPipeline(SDL_GPUTextureFormat format);
    void ConfigureVSync();
    void ShutdownDevice();
    void InvalidateStaleSwapchainPipelines();
    void ConsumePendingSurfaceResume();

    // Draw batching & primitives (gpu_sdl3_draw.cpp)
    void ResetBatchBuffer() noexcept;
    void DrawBatchToVram(SDL_GPUCommandBuffer* cmd);
    [[nodiscard]] bool PrimSamplesPendingTiles(std::uint16_t tpage,
                                               std::uint16_t clut) const noexcept;
    void RecordSampledRegion(std::uint16_t tpage, std::uint16_t clut) noexcept;
    [[nodiscard]] SDL_Rect ClipVertexBounds(const gpu_detail::GpuVertex* verts,
                                            std::size_t count) const noexcept;
    void FlushForHazard(bool is_textured, bool is_semi, std::uint16_t tpage, std::uint16_t clut,
                        const SDL_Rect& box, std::size_t need_verts, std::size_t need_indices);
    void AppendVertices(const gpu_detail::GpuVertex* verts, std::size_t n_verts,
                        const std::uint16_t* idx, std::size_t n_idx, bool is_textured, bool is_semi,
                        const SDL_Rect& box, std::uint16_t tpage = 0U, std::uint16_t clut = 0U);
    [[nodiscard]] std::uint16_t PackPolygonTpage(const PolygonFlags& flags,
                                                 std::uint16_t tpage) const noexcept;
    void
    FinalizePolygonAttributes(std::array<gpu_detail::GpuVertex, gpu_detail::kQuadVertices>& verts,
                              std::size_t n_verts, const PolygonFlags& flags, std::uint16_t clut,
                              std::uint16_t tpage) const;
    int PushPolygon(const std::uint32_t* packets, int max_len, std::uint8_t code);
    void EmitLineQuad(int x0, int y0, int x1, int y1, std::uint32_t color, std::uint16_t lt,
                      bool is_semi);
    void EmitLineSegment(std::int16_t x0, std::int16_t y0, std::int16_t x1, std::int16_t y1,
                         std::uint32_t c0, std::uint32_t c1, bool is_semi);
    int PushLine(const std::uint32_t* packets, int max_len, std::uint8_t code);
    void EmitTileQuad(const TileSpec& tile);
    int PushTile(const std::uint32_t* packets, int max_len, std::uint8_t code);
    void UpdateScissor();
    [[nodiscard]] bool UploadBatchGeometry(SDL_GPUCommandBuffer* cmd, bool needs_dst);

    // VRAM transfers & clears (gpu_sdl3_vram.cpp)
    [[nodiscard]] bool CreateVramAndSampler();
    [[nodiscard]] bool CreateBuffersAndTextures();
    void MarkVramDirty(const SDL_Rect& rect) noexcept;
    void FillTargetRect(SDL_GPUTexture* target, unsigned target_w, unsigned target_h,
                        const SDL_Rect& area, std::uint8_t r, std::uint8_t g, std::uint8_t b);
    [[nodiscard]] std::uint8_t* MapUploadTransfer(Uint32 bytes, Uint32& out_offset);
    [[nodiscard]] bool UploadTransferToTexture(SDL_GPUTexture* dst_tex, Uint32 offset,
                                               Uint32 pixels_per_row, const SDL_Rect& dst_rect);
    [[nodiscard]] bool UploadLoadImageRegion(const psx::VideoRect& rect, const SDL_Rect& area,
                                             const std::uint16_t* src_words, std::size_t pixels);

    // Presentation (gpu_sdl3_present.cpp)
    void DrawPresentPass(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target_tex,
                         SDL_GPUTextureFormat target_fmt, SDL_GPUTexture* src_tex,
                         const SDL_Rect& src_rect, const SDL_Rect& dst_rect);
    void BlitDisplayToSwapchain(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* swapchain,
                                SDL_GPUTextureFormat target_fmt, Uint32 sc_w, Uint32 sc_h);
    void PresentToSwapchain(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* swapchain,
                            SDL_GPUTextureFormat target_fmt, Uint32 sc_w, Uint32 sc_h);
    [[nodiscard]] bool HasVisibleSwapchain() const noexcept;
    void PresentToVisibleSwapchain(SDL_GPUCommandBuffer* cmd);

    gpu_detail::GpuContext m_gpu;
};

}
