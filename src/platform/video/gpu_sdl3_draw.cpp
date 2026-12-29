#include "base/bits.h"
#include "base/math.h"
#include "console/gpu/video.h"

#include "gpu_sdl3_internal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace host
{
namespace gpu_draw_detail
{
namespace
{

using namespace gpu_detail;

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

SDL_Rect UnionRect(const SDL_Rect& a, const SDL_Rect& b) noexcept
{
    if (a.w <= 0 || a.h <= 0)
    {
        return b;
    }
    if (b.w <= 0 || b.h <= 0)
    {
        return a;
    }
    const int x0 = std::min(a.x, b.x);
    const int y0 = std::min(a.y, b.y);
    return {x0, y0, std::max(a.x + a.w, b.x + b.w) - x0, std::max(a.y + a.h, b.y + b.h) - y0};
}

bool TilesOverlap(const VramTileMask& a, const VramTileMask& b) noexcept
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

bool OverlapsWrappedX(const VramTileMask& tiles, const SDL_Rect& r) noexcept
{
    return OverlapsTileBits(tiles, r) ||
           (r.x + r.w > kVramWidth &&
            OverlapsTileBits(tiles, {0, r.y, r.x + r.w - kVramWidth, r.h}));
}

void MarkWrappedX(VramTileMask& tiles, const SDL_Rect& r) noexcept
{
    MarkTileBits(tiles, r);
    if (r.x + r.w > kVramWidth)
    {
        MarkTileBits(tiles, {0, r.y, r.x + r.w - kVramWidth, r.h});
    }
}

void ComputeSampleRects(std::uint16_t tpage, std::uint16_t clut, SDL_Rect& page, SDL_Rect& pal,
                        bool& has_pal) noexcept
{
    const int bpp = std::min(static_cast<int>((tpage >> 7U) & 3U), 2);
    page = {static_cast<int>(tpage & 0xFU) * 64, static_cast<int>((tpage >> 4U) & 1U) * 256,
            64 << static_cast<unsigned>(bpp), 256};
    has_pal = bpp < 2;
    if (has_pal)
    {
        pal = {static_cast<int>(clut & 63U) * 16, static_cast<int>((clut >> 6U) & 511U),
               bpp != 0 ? 256 : 16, 1};
    }
}

void SetVertexColor(GpuVertex& v, std::uint32_t word, bool shade_tex, bool is_semi) noexcept
{
    v.r = shade_tex ? static_cast<std::uint8_t>(word) : std::uint8_t{0x80U};
    v.g = shade_tex ? static_cast<std::uint8_t>(word >> 8U) : std::uint8_t{0x80U};
    v.b = shade_tex ? static_cast<std::uint8_t>(word >> 16U) : std::uint8_t{0x80U};
    v.a = is_semi ? kSemiAlpha : kOpaqueAlpha;
}

void UnwrapAxisUv(std::array<GpuVertex, 4>& verts, std::size_t n_verts,
                  std::int16_t GpuVertex::* uv_member, std::int16_t GpuVertex::* pos_member,
                  std::int16_t& uv_min, std::int16_t& uv_max) noexcept
{
    if (uv_max - uv_min <= 128)
    {
        return;
    }
    std::int16_t pos_min = verts[0].*pos_member;
    std::int16_t pos_max = pos_min;
    std::int16_t wrap_min = 512;
    std::int16_t wrap_max = 0;
    for (std::size_t i = 0U; i < n_verts; ++i)
    {
        pos_min = std::min(pos_min, verts[i].*pos_member);
        pos_max = std::max(pos_max, verts[i].*pos_member);
        const std::int16_t raw = verts[i].*uv_member;
        const auto u = static_cast<std::int16_t>(raw < 128 ? raw + 256 : raw);
        wrap_min = std::min(wrap_min, u);
        wrap_max = std::max(wrap_max, u);
    }
    const int raw_span = uv_max - uv_min;
    const int wrap_span = wrap_max - wrap_min;
    const int pos_span = pos_max - pos_min;
    if ((wrap_span == 1 && pos_span > 2) || wrap_span >= raw_span ||
        (wrap_span > 128 && std::abs(wrap_span - pos_span) >= std::abs(raw_span - pos_span)))
    {
        return;
    }
    for (std::size_t i = 0U; i < n_verts; ++i)
    {
        if (verts[i].*uv_member < 128)
        {
            verts[i].*uv_member = static_cast<std::int16_t>(verts[i].*uv_member + 256);
        }
    }
    uv_min = wrap_min;
    uv_max = wrap_max;
}

bool ValidTriangleSpan(const GpuVertex& a, const GpuVertex& b, const GpuVertex& c) noexcept
{
    return (std::max({a.x, b.x, c.x}) - std::min({a.x, b.x, c.x})) < kVramWidth &&
           (std::max({a.y, b.y, c.y}) - std::min({a.y, b.y, c.y})) < kVramHeight;
}

SDL_Rect ClipVertexBounds(const GpuContext& gpu, const GpuVertex* verts, std::size_t count) noexcept
{
    int min_x = verts[0].x + gpu.draw_offset_x;
    int max_x = min_x;
    int min_y = verts[0].y + gpu.draw_offset_y;
    int max_y = min_y;
    for (std::size_t i = 1U; i < count; ++i)
    {
        const int vx = verts[i].x + gpu.draw_offset_x;
        const int vy = verts[i].y + gpu.draw_offset_y;
        min_x = std::min(min_x, vx);
        max_x = std::max(max_x, vx);
        min_y = std::min(min_y, vy);
        max_y = std::max(max_y, vy);
    }
    const SDL_Rect raw{min_x, min_y, max_x - min_x + 1, max_y - min_y + 1};
    SDL_Rect clipped{};
    return SDL_GetRectIntersection(&raw, &gpu.scissor, &clipped) ? clipped : SDL_Rect{0, 0, 0, 0};
}

void ResetBatchBuffer(GpuContext& gpu) noexcept
{
    gpu.vertex_count = gpu.index_count = 0U;
    gpu.batch_has_texture = gpu.batch_has_semitrans = false;
    gpu.pending_tiles.fill(0ULL);
    gpu.batch_sample_tiles.fill(0ULL);
}

struct LineDda
{
    static constexpr std::int64_t kOne = std::int64_t{1} << 32U;
    static constexpr std::int64_t kHalf = kOne / 2;

    std::int64_t step_x = 0;
    std::int64_t step_y = 0;
    std::int64_t cx = 0;
    std::int64_t cy = 0;

    static LineDda Create(int x0, int y0, int dx, int dy, int steps) noexcept
    {
        return {(static_cast<std::int64_t>(dx) * kOne) / steps,
                (static_cast<std::int64_t>(dy) * kOne) / steps,
                (static_cast<std::int64_t>(x0) * kOne) + kHalf - (dx < 0 ? 1 : 0),
                (static_cast<std::int64_t>(y0) * kOne) + kHalf - (dy < 0 ? 1 : 0)};
    }

    [[nodiscard]] int X() const noexcept { return static_cast<int>(cx >> 32U); }

    [[nodiscard]] int Y() const noexcept { return static_cast<int>(cy >> 32U); }

    void Advance() noexcept
    {
        cx += step_x;
        cy += step_y;
    }
};

std::uint32_t LerpLineColor(std::uint32_t c0, std::uint32_t c1, int step, int steps) noexcept
{
    const auto ch = [&](unsigned shift) noexcept -> std::uint32_t
    {
        const auto a = static_cast<std::int64_t>((c0 >> shift) & 0xFFU);
        const auto b = static_cast<std::int64_t>((c1 >> shift) & 0xFFU);
        const std::int64_t val =
            (a * LineDda::kOne) + LineDda::kHalf + ((((b - a) * LineDda::kOne) / steps) * step);
        return static_cast<std::uint32_t>(core::Clamp<std::int64_t>(val >> 32U, 0, 255)) << shift;
    };
    return ch(0U) | ch(8U) | ch(16U);
}

}
}

void VulkanVideo::FlushForHazard(bool is_textured, bool is_semi, std::uint16_t tpage,
                                 std::uint16_t clut, const SDL_Rect& box, std::size_t need_verts,
                                 std::size_t need_indices)
{
    using namespace gpu_detail;
    using namespace gpu_draw_detail;
    bool tex_hazard = false;
    if (is_textured && m_gpu.vertex_count != 0U)
    {
        SDL_Rect page{};
        SDL_Rect pal{};
        bool has_pal = false;
        ComputeSampleRects(tpage, clut, page, pal, has_pal);
        tex_hazard = OverlapsWrappedX(m_gpu.pending_tiles, page) ||
                     (has_pal && OverlapsWrappedX(m_gpu.pending_tiles, pal));
    }
    if (m_gpu.vertex_count + need_verts > kMaxVertices ||
        m_gpu.index_count + need_indices > kMaxIndices || tex_hazard ||
        ((is_semi || m_gpu.check_mask) && OverlapsTileBits(m_gpu.pending_tiles, box)))
    {
        FlushBuffer();
    }
}

void VulkanVideo::AppendVertices(const gpu_detail::GpuVertex* verts, std::size_t n_verts,
                                 const std::uint16_t* idx, std::size_t n_idx, bool is_textured,
                                 bool is_semi, const SDL_Rect& box, std::uint16_t tpage,
                                 std::uint16_t clut)
{
    using namespace gpu_detail;
    using namespace gpu_draw_detail;
    const auto base = static_cast<std::uint16_t>(m_gpu.vertex_count);
    std::memcpy(&m_gpu.vertices[m_gpu.vertex_count], verts, n_verts * sizeof(GpuVertex));
    for (std::size_t i = 0U; i < n_idx; ++i)
    {
        m_gpu.indices[m_gpu.index_count + i] = static_cast<std::uint16_t>(base + idx[i]);
    }
    m_gpu.vertex_count += n_verts;
    m_gpu.index_count += n_idx;
    m_gpu.batch_has_texture = m_gpu.batch_has_texture || is_textured;
    m_gpu.batch_has_semitrans = m_gpu.batch_has_semitrans || is_semi;
    MarkTileBits(m_gpu.pending_tiles, box);
    if (is_textured)
    {
        SDL_Rect page{};
        SDL_Rect pal{};
        bool has_pal = false;
        ComputeSampleRects(tpage, clut, page, pal, has_pal);
        MarkWrappedX(m_gpu.batch_sample_tiles, page);
        if (has_pal)
        {
            MarkWrappedX(m_gpu.batch_sample_tiles, pal);
        }
    }
}

void VulkanVideo::EmitQuad(const gpu_detail::QuadDesc& q)
{
    using namespace gpu_detail;
    using namespace gpu_draw_detail;
    std::array<GpuVertex, 4> verts = {q.tmpl, q.tmpl, q.tmpl, q.tmpl};
    verts[0].x = verts[2].x = static_cast<std::int16_t>(q.x0);
    verts[1].x = verts[3].x = static_cast<std::int16_t>(q.x1);
    verts[0].y = verts[1].y = static_cast<std::int16_t>(q.y0);
    verts[2].y = verts[3].y = static_cast<std::int16_t>(q.y1);
    verts[0].u = verts[2].u = static_cast<std::int16_t>(q.u0);
    verts[1].u = verts[3].u = static_cast<std::int16_t>(q.u1);
    verts[0].v = verts[1].v = static_cast<std::int16_t>(q.v0);
    verts[2].v = verts[3].v = static_cast<std::int16_t>(q.v1);
    constexpr std::array<std::uint16_t, 6> kIdx = {0U, 1U, 2U, 2U, 1U, 3U};
    if (q.raw_vram)
    {
        AppendVertices(verts.data(), 4U, kIdx.data(), 6U, false, false,
                       {q.x0, q.y0, q.x1 - q.x0, q.y1 - q.y0});
        return;
    }
    const SDL_Rect box = ClipVertexBounds(m_gpu, verts.data(), 4U);
    if (box.w <= 0 || box.h <= 0)
    {
        return;
    }
    if (q.check_hazard)
    {
        FlushForHazard(q.textured, q.semi, m_gpu.cur_tpage, q.tmpl.clut, box, 4U, 6U);
    }
    else if (m_gpu.vertex_count + 4U > kMaxVertices || m_gpu.index_count + 6U > kMaxIndices)
    {
        FlushBuffer();
    }
    AppendVertices(verts.data(), 4U, kIdx.data(), 6U, q.textured, q.semi, box, m_gpu.cur_tpage,
                   q.tmpl.clut);
}

void VulkanVideo::UpdateScissor()
{
    using namespace gpu_detail;
    const int width = m_gpu.area_end_x - m_gpu.area_start_x + 1;
    const int height = m_gpu.area_end_y - m_gpu.area_start_y + 1;
    const SDL_Rect next =
        (width <= 0 || height <= 0)
            ? SDL_Rect{0, 0, 0, 0}
            : ClampToVram({m_gpu.area_start_x, m_gpu.area_start_y, width, height});
    if (next.x != m_gpu.scissor.x || next.y != m_gpu.scissor.y || next.w != m_gpu.scissor.w ||
        next.h != m_gpu.scissor.h)
    {
        FlushBuffer();
        m_gpu.scissor = next;
    }
}

void VulkanVideo::FlushBatch(bool is_clear)
{
    using namespace gpu_detail;
    using namespace gpu_draw_detail;
    if (m_gpu.vertex_count == 0U || m_gpu.index_count == 0U)
    {
        return;
    }
    if ((!is_clear && (m_gpu.scissor.w <= 0 || m_gpu.scissor.h <= 0)) || !m_gpu.device)
    {
        ResetBatchBuffer(m_gpu);
        return;
    }
    SDL_GPUCommandBuffer* cmd = AcquireCmd();
    if (cmd == nullptr)
    {
        if (is_clear)
        {
            ResetBatchBuffer(m_gpu);
        }
        return;
    }

    SDL_GPUDevice* dev = m_gpu.device.get();
    const auto vtx_bytes = static_cast<Uint32>(m_gpu.vertex_count * sizeof(GpuVertex));
    const auto idx_bytes = static_cast<Uint32>(m_gpu.index_count * sizeof(std::uint16_t));
    const Uint32 vtx_aligned = AlignRingBytes(vtx_bytes);
    Uint32 xfer_off = 0U;
    bool xfer_cycle = true;
    AllocGpuRingSlot(vtx_aligned + idx_bytes, kVtxTransferRingBytes, m_gpu.vtx_transfer_used,
                     m_gpu.vtx_transfer_cycle, xfer_off, xfer_cycle);
    auto* mapped = static_cast<std::uint8_t*>(
        SDL_MapGPUTransferBuffer(dev, m_gpu.vtx_transfer.Get(), xfer_cycle));
    if (mapped == nullptr)
    {
        if (is_clear)
        {
            ResetBatchBuffer(m_gpu);
        }
        return;
    }
    std::memcpy(mapped + xfer_off, m_gpu.vertices.data(), vtx_bytes);
    std::memcpy(mapped + xfer_off + vtx_aligned, m_gpu.indices.data(), idx_bytes);
    SDL_UnmapGPUTransferBuffer(dev, m_gpu.vtx_transfer.Get());

    bool vbuf_cycle = true;
    bool ibuf_cycle = true;
    AllocGpuRingSlot(vtx_bytes, kVbufRingBytes, m_gpu.vbuf_used, m_gpu.vbuf_cycle,
                     m_gpu.batch_vbuf_offset, vbuf_cycle);
    AllocGpuRingSlot(idx_bytes, kIbufRingBytes, m_gpu.ibuf_used, m_gpu.ibuf_cycle,
                     m_gpu.batch_ibuf_offset, ibuf_cycle);

    const bool sync_tex =
        m_gpu.batch_has_texture && TilesOverlap(m_gpu.vram_dirty_tiles, m_gpu.batch_sample_tiles);
    SDL_Rect copy_1x = sync_tex ? TileMaskBounds(m_gpu.vram_dirty_tiles) : SDL_Rect{0, 0, 0, 0};
    if (!is_clear && (m_gpu.batch_has_semitrans || m_gpu.check_mask))
    {
        copy_1x = UnionRect(copy_1x, TileMaskBounds(m_gpu.pending_tiles));
    }

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTransferBufferLocation vsrc{m_gpu.vtx_transfer.Get(), xfer_off};
    const SDL_GPUBufferRegion vdst{m_gpu.vbuf.Get(), m_gpu.batch_vbuf_offset, vtx_bytes};
    const SDL_GPUTransferBufferLocation isrc{m_gpu.vtx_transfer.Get(), xfer_off + vtx_aligned};
    const SDL_GPUBufferRegion idst{m_gpu.ibuf.Get(), m_gpu.batch_ibuf_offset, idx_bytes};
    SDL_UploadToGPUBuffer(copy, &vsrc, &vdst, vbuf_cycle);
    SDL_UploadToGPUBuffer(copy, &isrc, &idst, ibuf_cycle);
    if (copy_1x.w > 0 && copy_1x.h > 0)
    {
        const SDL_GPUTextureLocation csrc{m_gpu.vram_1x.Get(),
                                          0U,
                                          0U,
                                          static_cast<Uint32>(copy_1x.x),
                                          static_cast<Uint32>(copy_1x.y),
                                          0U};
        const SDL_GPUTextureLocation cdst{
            m_gpu.vram_sample.Get(),        0U, 0U, static_cast<Uint32>(copy_1x.x),
            static_cast<Uint32>(copy_1x.y), 0U};
        SDL_CopyGPUTextureToTexture(copy, &csrc, &cdst, static_cast<Uint32>(copy_1x.w),
                                    static_cast<Uint32>(copy_1x.h), 1U, false);
    }
    if (sync_tex)
    {
        m_gpu.vram_dirty_tiles.fill(0ULL);
    }
    SDL_EndGPUCopyPass(copy);

    SDL_GPUColorTargetInfo color_target{};
    color_target.texture = m_gpu.vram_1x.Get();
    color_target.load_op = SDL_GPU_LOADOP_LOAD;
    color_target.store_op = SDL_GPU_STOREOP_STORE;
    if (SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color_target, 1U, nullptr);
        pass != nullptr)
    {
        const SDL_GPUViewport viewport{
            0.0F, 0.0F, static_cast<float>(kVramWidth), static_cast<float>(kVramHeight),
            0.0F, 1.0F};
        const SDL_Rect scissor = is_clear ? SDL_Rect{0, 0, kVramWidth, kVramHeight} : m_gpu.scissor;
        const SDL_GPUBufferBinding vb{m_gpu.vbuf.Get(), m_gpu.batch_vbuf_offset};
        const SDL_GPUBufferBinding ib{m_gpu.ibuf.Get(), m_gpu.batch_ibuf_offset};
        const SDL_GPUTextureSamplerBinding sampler{m_gpu.vram_sample.Get(), m_gpu.sampler.Get()};
        const VertexUbo vubo = is_clear ? VertexUbo{0.0F,
                                                    0.0F,
                                                    0.0F,
                                                    0.0F,
                                                    static_cast<float>(kVramWidth),
                                                    static_cast<float>(kVramHeight),
                                                    0.0F,
                                                    0.0F}
                                        : VertexUbo{static_cast<float>(m_gpu.draw_offset_x),
                                                    static_cast<float>(m_gpu.draw_offset_y),
                                                    0.5F,
                                                    0.5F,
                                                    static_cast<float>(kVramWidth),
                                                    static_cast<float>(kVramHeight),
                                                    0.5F,
                                                    0.5F};
        const FragUbo fubo =
            is_clear ? FragUbo{}
                     : FragUbo{m_gpu.set_mask ? 1U : 0U, m_gpu.check_mask ? 1U : 0U, 0U, 0U};
        SDL_BindGPUGraphicsPipeline(pass, m_gpu.psx_pipe.Get());
        SDL_SetGPUViewport(pass, &viewport);
        SDL_SetGPUScissor(pass, &scissor);
        SDL_BindGPUVertexBuffers(pass, 0U, &vb, 1U);
        SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_16BIT);
        SDL_PushGPUVertexUniformData(cmd, 0U, &vubo, sizeof(vubo));
        SDL_BindGPUFragmentSamplers(pass, 0U, &sampler, 1U);
        SDL_PushGPUFragmentUniformData(cmd, 0U, &fubo, sizeof(fubo));
        SDL_DrawGPUIndexedPrimitives(pass, static_cast<Uint32>(m_gpu.index_count), 1U, 0U, 0, 0U);
        SDL_EndGPURenderPass(pass);
    }
    for (std::size_t row = 0U; row < kVramTileRows; ++row)
    {
        m_gpu.vram_dirty_tiles[row] |= m_gpu.pending_tiles[row];
    }
    ResetBatchBuffer(m_gpu);
}

void VulkanVideo::Reset()
{
    FlushBuffer();
    m_gpu.cur_tpage = 0U;
    m_gpu.cur_twin = gpu_detail::kDefaultTwin;
    m_gpu.tex_flip_x = m_gpu.tex_flip_y = m_gpu.dither_flag = m_gpu.set_mask = m_gpu.check_mask =
        false;
}

void VulkanVideo::SetDisplayMode(const psx::VideoDisplayMode& mode)
{
    constexpr std::array<int, 4> kWidths = {256, 320, 512, 640};
    m_gpu.display_rgb24 = mode.rgb24 != 0U;
    m_gpu.display_pal = mode.pal != 0U;
    m_gpu.disp_w =
        mode.horizontal_resolution_384 != 0U ? 384 : kWidths[mode.horizontal_resolution & 3U];
    m_gpu.disp_h = mode.vertical_resolution != 0U ? 480 : 240;
}

void VulkanVideo::SetTexpageMode(const psx::VideoTexpageMode& mode)
{
    m_gpu.cur_tpage =
        static_cast<std::uint16_t>((mode.tex_x & 0xFU) | ((mode.tex_y & 1U) << 4U) |
                                   ((mode.semi_transparency & 3U) << 5U) | ((mode.bpp & 3U) << 7U));
    m_gpu.dither_flag = mode.dither != 0U;
    m_gpu.tex_flip_x = mode.tex_flip_x != 0U;
    m_gpu.tex_flip_y = mode.tex_flip_y != 0U;
}

void VulkanVideo::SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                                   unsigned int off_y)
{
    const auto mx = static_cast<std::uint8_t>(~((mask_x & 0x1FU) * 8U));
    const auto my = static_cast<std::uint8_t>(~((mask_y & 0x1FU) * 8U));
    const auto ox = static_cast<std::uint8_t>(((off_x & mask_x) & 0x1FU) * 8U);
    const auto oy = static_cast<std::uint8_t>(((off_y & mask_y) & 0x1FU) * 8U);
    m_gpu.cur_twin = static_cast<std::uint32_t>(mx) | (static_cast<std::uint32_t>(my) << 8U) |
                     (static_cast<std::uint32_t>(ox) << 16U) |
                     (static_cast<std::uint32_t>(oy) << 24U);
}

void VulkanVideo::SetAreaStart(int x, int y)
{
    m_gpu.area_start_x = x;
    m_gpu.area_start_y = y;
    UpdateScissor();
}

void VulkanVideo::SetAreaEnd(int x, int y)
{
    m_gpu.area_end_x = x;
    m_gpu.area_end_y = y;
    UpdateScissor();
}

void VulkanVideo::SetOffset(int x, int y)
{
    const int next_x = core::SignExtend<11U>(static_cast<std::uint32_t>(x));
    const int next_y = core::SignExtend<11U>(static_cast<std::uint32_t>(y));
    if (next_x != m_gpu.draw_offset_x || next_y != m_gpu.draw_offset_y)
    {
        FlushBuffer();
        m_gpu.draw_offset_x = next_x;
        m_gpu.draw_offset_y = next_y;
    }
}

void VulkanVideo::SetMask(int set_mask, int check_mask)
{
    const bool next_set = set_mask != 0;
    const bool next_check = check_mask != 0;
    if (next_set != m_gpu.set_mask || next_check != m_gpu.check_mask)
    {
        FlushBuffer();
        m_gpu.set_mask = next_set;
        m_gpu.check_mask = next_check;
    }
}

int VulkanVideo::PushPrim(const std::uint32_t* packets, int max_len)
{
    using namespace gpu_detail;
    using namespace gpu_draw_detail;
    if (packets == nullptr || max_len <= 0)
    {
        return 0;
    }
    const auto code = static_cast<std::uint8_t>((packets[0] >> 24U) & 0xFFU);
    const bool textured = (code & 0x04U) != 0U;
    const bool gouraud = (code & 0x10U) != 0U;
    const bool semi = (code & 0x02U) != 0U;
    const bool shade = (code & 1U) == 0U || !textured;
    int at = 1;

    if ((code & 0x60U) == 0x20U)
    {
        const bool quad = (code & 0x08U) != 0U;
        const std::size_t n_verts = quad ? 4U : 3U;
        std::array<GpuVertex, 4> verts{};
        std::uint16_t clut = 0U;
        std::uint16_t tpage = m_gpu.cur_tpage;
        std::uint32_t color_word = packets[0];
        for (std::size_t i = 0U; i < n_verts && at < max_len; ++i)
        {
            SetVertexColor(verts[i], color_word, shade, semi);
            const std::uint32_t xy = packets[at++];
            verts[i].x = static_cast<std::int16_t>(core::SignExtend<11U>(xy));
            verts[i].y = static_cast<std::int16_t>(core::SignExtend<11U>(xy >> 16U));
            if (textured && at < max_len)
            {
                const std::uint32_t uv = packets[at++];
                verts[i].u = static_cast<std::int16_t>(uv & 0xFFU);
                verts[i].v = static_cast<std::int16_t>((uv >> 8U) & 0xFFU);
                clut = i == 0U ? static_cast<std::uint16_t>(uv >> 16U) : clut;
                tpage = i == 1U ? static_cast<std::uint16_t>(uv >> 16U) : tpage;
            }
            if (gouraud && i + 1U < n_verts && at < max_len)
            {
                color_word = packets[at++];
            }
        }
        std::int16_t u_min = verts[0].u;
        std::int16_t u_max = u_min;
        std::int16_t v_min = verts[0].v;
        std::int16_t v_max = v_min;
        for (std::size_t i = 1U; i < n_verts; ++i)
        {
            u_min = std::min(u_min, verts[i].u);
            u_max = std::max(u_max, verts[i].u);
            v_min = std::min(v_min, verts[i].v);
            v_max = std::max(v_max, verts[i].v);
        }
        if (textured && (m_gpu.cur_twin & 0xFFU) == 0xFFU)
        {
            UnwrapAxisUv(verts, n_verts, &GpuVertex::u, &GpuVertex::x, u_min, u_max);
        }
        if (textured && ((m_gpu.cur_twin >> 8U) & 0xFFU) == 0xFFU)
        {
            UnwrapAxisUv(verts, n_verts, &GpuVertex::v, &GpuVertex::y, v_min, v_max);
        }
        const auto packed_tpage = static_cast<std::uint16_t>(
            (textured ? (tpage & kTpageMask)
                      : ((m_gpu.cur_tpage & kTpageMask) | kTpageNoTextureBit)) |
            kTpagePolygonBit |
            ((shade && (gouraud || textured) && m_gpu.dither_flag) ? kTpageDitherBit : 0U));
        for (std::size_t i = 0U; i < n_verts; ++i)
        {
            verts[i].clut = clut;
            verts[i].tpage = packed_tpage;
            verts[i].twin = m_gpu.cur_twin;
            verts[i].u_min = u_min;
            verts[i].v_min = v_min;
            verts[i].u_max = u_max;
            verts[i].v_max = v_max;
        }
        std::array<std::uint16_t, 6> idx{};
        std::size_t n_idx = 0U;
        if (ValidTriangleSpan(verts[0], verts[1], verts[2]))
        {
            idx[n_idx++] = 0U;
            idx[n_idx++] = 1U;
            idx[n_idx++] = 2U;
        }
        if (quad && ValidTriangleSpan(verts[2], verts[1], verts[3]))
        {
            idx[n_idx++] = 2U;
            idx[n_idx++] = 1U;
            idx[n_idx++] = 3U;
        }
        const SDL_Rect box =
            n_idx != 0U ? ClipVertexBounds(m_gpu, verts.data(), n_verts) : SDL_Rect{0, 0, 0, 0};
        if (box.w > 0 && box.h > 0)
        {
            FlushForHazard(textured, semi, tpage, clut, box, n_verts, n_idx);
            AppendVertices(verts.data(), n_verts, idx.data(), n_idx, textured, semi, box, tpage,
                           clut);
        }
        return at;
    }

    if ((code & 0x60U) == 0x40U)
    {
        const int raw_pts = static_cast<int>((static_cast<unsigned>(code) >> 2U) & 3U) + 1;
        const int points = std::max(2, raw_pts);
        std::array<std::int16_t, 4> px{};
        std::array<std::int16_t, 4> py{};
        std::array<std::uint32_t, 4> colors{};
        colors.fill(packets[0]);
        int parsed = 0;
        for (int i = 0; i < points && at < max_len; ++i)
        {
            const auto idx = static_cast<std::size_t>(i);
            const std::uint32_t xy = packets[at++];
            px[idx] = static_cast<std::int16_t>(core::SignExtend<11U>(xy));
            py[idx] = static_cast<std::int16_t>(core::SignExtend<11U>(xy >> 16U));
            parsed = i + 1;
            if (gouraud && i + 1 < points && at < max_len)
            {
                colors[idx + 1U] = packets[at++];
            }
        }
        if (raw_pts != 1 && at < max_len)
        {
            ++at;
        }
        GpuVertex tmpl{};
        tmpl.tpage =
            static_cast<std::uint16_t>((m_gpu.cur_tpage & kTpageMask) | kTpageNoTextureBit |
                                       (m_gpu.dither_flag ? kTpageDitherBit : 0U));
        tmpl.twin = m_gpu.cur_twin;
        const auto emit = [&](int qx0, int qy0, int qx1, int qy1, std::uint32_t col)
        {
            SetVertexColor(tmpl, col, true, semi);
            EmitQuad({.x0 = qx0, .y0 = qy0, .x1 = qx1, .y1 = qy1, .tmpl = tmpl, .semi = semi});
        };
        for (int s = 0; s + 1 < parsed; ++s)
        {
            const auto si = static_cast<std::size_t>(s);
            const int x0 = px[si];
            const int y0 = py[si];
            const int dx = static_cast<int>(px[si + 1U]) - x0;
            const int dy = static_cast<int>(py[si + 1U]) - y0;
            if (std::abs(dx) >= kVramWidth || std::abs(dy) >= kVramHeight)
            {
                continue;
            }
            const SDL_Rect raw{std::min(x0, x0 + dx) + m_gpu.draw_offset_x,
                               std::min(y0, y0 + dy) + m_gpu.draw_offset_y, std::abs(dx) + 1,
                               std::abs(dy) + 1};
            SDL_Rect seg_box{};
            if (!SDL_GetRectIntersection(&raw, &m_gpu.scissor, &seg_box))
            {
                continue;
            }
            FlushForHazard(false, semi, m_gpu.cur_tpage, 0U, seg_box, 4U, 6U);
            const int steps = std::max(std::abs(dx), std::abs(dy));
            const std::uint32_t c0 = colors[si];
            const std::uint32_t c1 = colors[si + 1U];
            if (steps == 0)
            {
                emit(x0, y0, x0 + 1, y0 + 1, c0);
                continue;
            }
            LineDda dda = LineDda::Create(x0, y0, dx, dy, steps);
            if ((c0 & 0x00FFFFFFU) == (c1 & 0x00FFFFFFU))
            {
                const bool horiz = std::abs(dx) >= std::abs(dy);
                int rx0 = dda.X();
                int ry0 = dda.Y();
                int rx1 = rx0;
                int ry1 = ry0;
                for (int i = 1; i <= steps; ++i)
                {
                    dda.Advance();
                    const int cx = dda.X();
                    const int cy = dda.Y();
                    if (horiz ? (cy == ry0) : (cx == rx0))
                    {
                        rx1 = cx;
                        ry1 = cy;
                        continue;
                    }
                    emit(std::min(rx0, rx1), std::min(ry0, ry1), std::max(rx0, rx1) + 1,
                         std::max(ry0, ry1) + 1, c0);
                    rx0 = rx1 = cx;
                    ry0 = ry1 = cy;
                }
                emit(std::min(rx0, rx1), std::min(ry0, ry1), std::max(rx0, rx1) + 1,
                     std::max(ry0, ry1) + 1, c0);
            }
            else
            {
                for (int i = 0; i <= steps; ++i, dda.Advance())
                {
                    emit(dda.X(), dda.Y(), dda.X() + 1, dda.Y() + 1,
                         LerpLineColor(c0, c1, i, steps));
                }
            }
        }
        return at;
    }

    if ((code & 0x60U) == 0x60U && at < max_len)
    {
        const std::uint32_t xy = packets[at++];
        const int x = core::SignExtend<11U>(xy);
        const int y = core::SignExtend<11U>(xy >> 16U);
        int tu = 0;
        int tv = 0;
        std::uint16_t clut = 0U;
        if (textured && at < max_len)
        {
            const std::uint32_t uv = packets[at++];
            tu = static_cast<int>(uv & 0xFFU);
            tv = static_cast<int>((uv >> 8U) & 0xFFU);
            clut = static_cast<std::uint16_t>(uv >> 16U);
        }
        constexpr std::array<int, 4> kTileSizes = {0, 1, 8, 16};
        int w = kTileSizes[(static_cast<unsigned>(code) >> 3U) & 3U];
        int h = w;
        if (w == 0 && at < max_len)
        {
            const std::uint32_t wh = packets[at++];
            w = static_cast<int>(wh & 0x3FFU);
            h = static_cast<int>((wh >> 16U) & 0x1FFU);
        }
        if (w > 0 && h > 0)
        {
            GpuVertex tmpl{};
            tmpl.clut = clut;
            tmpl.tpage = static_cast<std::uint16_t>((m_gpu.cur_tpage & kTpageMask) |
                                                    (textured ? 0U : kTpageNoTextureBit));
            tmpl.twin = m_gpu.cur_twin;
            tmpl.u_min = static_cast<std::int16_t>(m_gpu.tex_flip_x ? (tu - w + 1) : tu);
            tmpl.u_max = static_cast<std::int16_t>(m_gpu.tex_flip_x ? tu : (tu + w - 1));
            tmpl.v_min = static_cast<std::int16_t>(m_gpu.tex_flip_y ? (tv - h + 1) : tv);
            tmpl.v_max = static_cast<std::int16_t>(m_gpu.tex_flip_y ? tv : (tv + h - 1));
            SetVertexColor(tmpl, packets[0], shade, semi);
            EmitQuad({.x0 = x,
                      .y0 = y,
                      .x1 = x + w,
                      .y1 = y + h,
                      .u0 = m_gpu.tex_flip_x ? (tu + 1) : tu,
                      .v0 = m_gpu.tex_flip_y ? (tv + 1) : tv,
                      .u1 = m_gpu.tex_flip_x ? (tu + 1 - w) : (tu + w),
                      .v1 = m_gpu.tex_flip_y ? (tv + 1 - h) : (tv + h),
                      .tmpl = tmpl,
                      .textured = textured,
                      .semi = semi,
                      .check_hazard = true});
        }
    }
    return at;
}

}
