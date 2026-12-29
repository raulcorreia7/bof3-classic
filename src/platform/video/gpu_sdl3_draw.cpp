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
#include <utility>

namespace host
{
namespace
{

using namespace gpu_detail;

bool OverlapsPendingTilesWrappedX(const VramTileMask& tiles, const SDL_Rect& rect) noexcept
{
    if (OverlapsTileBits(tiles, rect))
    {
        return true;
    }
    if (rect.x + rect.w > kVramWidth)
    {
        return OverlapsTileBits(tiles, {0, rect.y, rect.x + rect.w - kVramWidth, rect.h});
    }
    return false;
}

void MarkTileBitsWrappedX(VramTileMask& tiles, const SDL_Rect& rect) noexcept
{
    MarkTileBits(tiles, rect);
    if (rect.x + rect.w > kVramWidth)
    {
        MarkTileBits(tiles, {0, rect.y, rect.x + rect.w - kVramWidth, rect.h});
    }
}

void ComputeSampleRects(std::uint16_t tpage, std::uint16_t clut, SDL_Rect& page_out,
                        SDL_Rect& pal_out, bool& has_pal) noexcept
{
    constexpr int kPageUnitW = 64;
    constexpr int kPageH = 256;
    constexpr int kClutUnitX = 16;
    constexpr int kClutMaskX = 63;
    constexpr int kClutMaskY = 511;
    constexpr unsigned kBppShift = 7U;
    constexpr unsigned kPageYShift = 4U;
    constexpr unsigned kClutYShift = 6U;
    constexpr int kClut4Colors = 16;
    constexpr int kClut8Colors = 256;

    const int bpp = std::min(static_cast<int>((tpage >> kBppShift) & 3U), 2);
    page_out = {static_cast<int>(tpage & 0xFU) * kPageUnitW,
                static_cast<int>((tpage >> kPageYShift) & 1U) * kPageH,
                kPageUnitW << static_cast<unsigned>(bpp), kPageH};
    has_pal = bpp < 2;
    if (has_pal)
    {
        pal_out = {static_cast<int>(clut & kClutMaskX) * kClutUnitX,
                   static_cast<int>((clut >> kClutYShift) & kClutMaskY),
                   bpp != 0 ? kClut8Colors : kClut4Colors, 1};
    }
}

void SetVertexColor(GpuVertex& v, std::uint32_t word, bool shade_tex, bool is_semi) noexcept
{
    constexpr unsigned kShiftG = 8U;
    constexpr unsigned kShiftB = 16U;
    if (shade_tex)
    {
        v.r = static_cast<std::uint8_t>(word);
        v.g = static_cast<std::uint8_t>(word >> kShiftG);
        v.b = static_cast<std::uint8_t>(word >> kShiftB);
    }
    else
    {
        v.r = v.g = v.b = kNeutralTint;
    }
    v.a = is_semi ? kSemiAlpha : kOpaqueAlpha;
}

void DecodeVertexUv(GpuVertex& v, std::uint32_t uv, std::size_t index, std::uint16_t& clut,
                    std::uint16_t& tpage) noexcept
{
    v.u = static_cast<std::int16_t>(uv & kByteMask);
    v.v = static_cast<std::int16_t>((uv >> kByteShift) & kByteMask);
    if (index == 0U)
    {
        clut = static_cast<std::uint16_t>(uv >> kHalfWordShift);
    }
    else if (index == 1U)
    {
        tpage = static_cast<std::uint16_t>(uv >> kHalfWordShift);
    }
}

void UnwrapAxisUv(std::array<GpuVertex, kQuadVertices>& verts, std::size_t n_verts,
                  std::int16_t GpuVertex::* uv_member, std::int16_t GpuVertex::* pos_member,
                  std::int16_t& uv_min, std::int16_t& uv_max) noexcept
{
    constexpr std::int16_t kUvWrapPeriod = 256;
    constexpr std::int16_t kUvWrapHalf = 128;
    if (uv_max - uv_min <= kUvWrapHalf)
    {
        return;
    }
    std::int16_t pos_min = verts[0].*pos_member;
    std::int16_t pos_max = verts[0].*pos_member;
    std::int16_t wrap_min = kUvWrapPeriod * 2;
    std::int16_t wrap_max = 0;
    for (std::size_t i = 0U; i < n_verts; ++i)
    {
        pos_min = std::min(pos_min, verts[i].*pos_member);
        pos_max = std::max(pos_max, verts[i].*pos_member);
        const std::int16_t raw = verts[i].*uv_member;
        const auto unwrapped =
            static_cast<std::int16_t>(raw < kUvWrapHalf ? raw + kUvWrapPeriod : raw);
        wrap_min = std::min(wrap_min, unwrapped);
        wrap_max = std::max(wrap_max, unwrapped);
    }
    const int raw_span = uv_max - uv_min;
    const int wrap_span = wrap_max - wrap_min;
    const int pos_span = pos_max - pos_min;
    if (wrap_span == 1 && pos_span > 2)
    {
        return;
    }
    const bool accept_wrap =
        wrap_span < raw_span && (wrap_span <= kUvWrapHalf ||
                                 std::abs(wrap_span - pos_span) < std::abs(raw_span - pos_span));
    if (!accept_wrap)
    {
        return;
    }
    for (std::size_t i = 0U; i < n_verts; ++i)
    {
        if (verts[i].*uv_member < kUvWrapHalf)
        {
            verts[i].*uv_member = static_cast<std::int16_t>(verts[i].*uv_member + kUvWrapPeriod);
        }
    }
    uv_min = wrap_min;
    uv_max = wrap_max;
}

bool ValidTriangleSpan(const GpuVertex& a, const GpuVertex& b, const GpuVertex& c) noexcept
{
    const int dx = std::max({a.x, b.x, c.x}) - std::min({a.x, b.x, c.x});
    const int dy = std::max({a.y, b.y, c.y}) - std::min({a.y, b.y, c.y});
    return dx < kVramWidth && dy < kVramHeight;
}

struct LineDda
{
    static constexpr unsigned kShift = 32U;
    static constexpr std::int64_t kOne = std::int64_t{1} << kShift;
    static constexpr std::int64_t kHalf = kOne / 2;

    std::int64_t step_x = 0;
    std::int64_t step_y = 0;
    std::int64_t cx = 0;
    std::int64_t cy = 0;

    static LineDda Create(int x0, int y0, int dx, int dy, int steps) noexcept
    {
        return {
            .step_x = (static_cast<std::int64_t>(dx) * kOne) / steps,
            .step_y = (static_cast<std::int64_t>(dy) * kOne) / steps,
            .cx = (static_cast<std::int64_t>(x0) * kOne) + kHalf - (dx < 0 ? 1 : 0),
            .cy = (static_cast<std::int64_t>(y0) * kOne) + kHalf - (dy < 0 ? 1 : 0),
        };
    }

    [[nodiscard]] int X() const noexcept { return static_cast<int>(cx >> kShift); }

    [[nodiscard]] int Y() const noexcept { return static_cast<int>(cy >> kShift); }

    void Advance() noexcept
    {
        cx += step_x;
        cy += step_y;
    }
};

std::uint32_t LerpLineColor(std::uint32_t c0, std::uint32_t c1, int step, int steps) noexcept
{
    constexpr unsigned kShiftG = 8U;
    constexpr unsigned kShiftB = 16U;
    const auto interp = [step, steps](std::uint32_t a, std::uint32_t b) noexcept -> std::uint32_t
    {
        const auto da = static_cast<std::int64_t>(b) - static_cast<std::int64_t>(a);
        const std::int64_t inc = (da * LineDda::kOne) / steps;
        const std::int64_t val =
            (static_cast<std::int64_t>(a) * LineDda::kOne) + LineDda::kHalf + (inc * step);
        return static_cast<std::uint32_t>(
            core::Clamp<std::int64_t>(val >> LineDda::kShift, 0, kChannel8Max));
    };
    const std::uint32_t r = interp(c0 & kByteMask, c1 & kByteMask);
    const std::uint32_t g = interp((c0 >> kShiftG) & kByteMask, (c1 >> kShiftG) & kByteMask);
    const std::uint32_t b = interp((c0 >> kShiftB) & kByteMask, (c1 >> kShiftB) & kByteMask);
    return r | (g << kShiftG) | (b << kShiftB);
}

void DecodeTileSize(std::uint8_t code, const std::uint32_t* packets, int& at, int max_len, int& w,
                    int& h) noexcept
{
    constexpr std::uint8_t kTileVar = 0x60U;
    constexpr std::uint8_t kSprtVar = 0x64U;
    constexpr std::uint8_t kTile1 = 0x68U;
    constexpr std::uint8_t kSprt1 = 0x6CU;
    constexpr std::uint8_t kTile8 = 0x70U;
    constexpr std::uint8_t kSprt8 = 0x74U;
    constexpr int kSize8 = 8;
    constexpr int kSize16 = 16;

    switch (static_cast<unsigned>(code) & ~kTwoBitMask)
    {
    case kTileVar:
    case kSprtVar:
    {
        if (at >= max_len)
        {
            w = 0;
            h = 0;
            return;
        }
        const std::uint32_t wh = packets[at++];
        w = static_cast<int>(wh & kTileWidthMask);
        h = static_cast<int>((wh >> kHalfWordShift) & kTileHeightMask);
        return;
    }
    case kTile1:
    case kSprt1:
        w = h = 1;
        return;
    case kTile8:
    case kSprt8:
        w = h = kSize8;
        return;
    default:
        w = h = kSize16;
        return;
    }
}

}

using namespace gpu_detail;

void VulkanVideo::DrawBatchToVram(SDL_GPUCommandBuffer* cmd)
{
    constexpr float kHalfPixel = 0.5F;
    const SDL_GPUViewport viewport{
        .x = 0.0F,
        .y = 0.0F,
        .w = static_cast<float>(kVramWidth),
        .h = static_cast<float>(kVramHeight),
        .min_depth = 0.0F,
        .max_depth = 1.0F,
    };
    SDL_GPUColorTargetInfo color_target{};
    color_target.texture = m_gpu.vram_1x.Get();
    color_target.load_op = SDL_GPU_LOADOP_LOAD;
    color_target.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color_target, 1U, nullptr);
    SDL_BindGPUGraphicsPipeline(pass, m_gpu.psx_pipe.Get());
    SDL_SetGPUViewport(pass, &viewport);
    SDL_SetGPUScissor(pass, &m_gpu.scissor);

    const SDL_GPUBufferBinding vb{m_gpu.vbuf.Get(), m_gpu.batch_vbuf_offset};
    const SDL_GPUBufferBinding ib{m_gpu.ibuf.Get(), m_gpu.batch_ibuf_offset};
    SDL_BindGPUVertexBuffers(pass, 0U, &vb, 1U);
    SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_16BIT);

    const VertexUbo vubo{
        .draw_offset_x = static_cast<float>(m_gpu.draw_offset_x),
        .draw_offset_y = static_cast<float>(m_gpu.draw_offset_y),
        .half_pixel_x = kHalfPixel,
        .half_pixel_y = kHalfPixel,
        .target_width = static_cast<float>(kVramWidth),
        .target_height = static_cast<float>(kVramHeight),
        .poly_shift_x = kHalfPixel,
        .poly_shift_y = kHalfPixel,
    };
    SDL_PushGPUVertexUniformData(cmd, 0U, &vubo, sizeof(vubo));

    const SDL_GPUTextureSamplerBinding sampler{m_gpu.vram_sample.Get(), m_gpu.sampler.Get()};
    SDL_BindGPUFragmentSamplers(pass, 0U, &sampler, 1U);

    const FragUbo fubo{
        .set_mask = m_gpu.set_mask ? 1U : 0U,
        .check_mask = m_gpu.check_mask ? 1U : 0U,
    };
    SDL_PushGPUFragmentUniformData(cmd, 0U, &fubo, sizeof(fubo));
    SDL_DrawGPUIndexedPrimitives(pass, static_cast<Uint32>(m_gpu.index_count), 1U, 0U, 0, 0U);
    SDL_EndGPURenderPass(pass);
}

bool VulkanVideo::PrimSamplesPendingTiles(std::uint16_t tpage, std::uint16_t clut) const noexcept
{
    if (m_gpu.vertex_count == 0U)
    {
        return false;
    }
    SDL_Rect page{};
    SDL_Rect pal{};
    bool has_pal = false;
    ComputeSampleRects(tpage, clut, page, pal, has_pal);
    if (OverlapsPendingTilesWrappedX(m_gpu.pending_tiles, page))
    {
        return true;
    }
    return has_pal && OverlapsPendingTilesWrappedX(m_gpu.pending_tiles, pal);
}

void VulkanVideo::RecordSampledRegion(std::uint16_t tpage, std::uint16_t clut) noexcept
{
    SDL_Rect page{};
    SDL_Rect pal{};
    bool has_pal = false;
    ComputeSampleRects(tpage, clut, page, pal, has_pal);
    MarkTileBitsWrappedX(m_gpu.batch_sample_tiles, page);
    if (has_pal)
    {
        MarkTileBitsWrappedX(m_gpu.batch_sample_tiles, pal);
    }
}

SDL_Rect VulkanVideo::ClipVertexBounds(const GpuVertex* verts, std::size_t count) const noexcept
{
    int min_x = verts[0].x + m_gpu.draw_offset_x;
    int max_x = min_x;
    int min_y = verts[0].y + m_gpu.draw_offset_y;
    int max_y = min_y;
    for (std::size_t i = 1U; i < count; ++i)
    {
        const int vx = verts[i].x + m_gpu.draw_offset_x;
        const int vy = verts[i].y + m_gpu.draw_offset_y;
        min_x = std::min(min_x, vx);
        max_x = std::max(max_x, vx);
        min_y = std::min(min_y, vy);
        max_y = std::max(max_y, vy);
    }
    const SDL_Rect raw{min_x, min_y, max_x - min_x + 1, max_y - min_y + 1};
    SDL_Rect clipped{};
    if (!SDL_GetRectIntersection(&raw, &m_gpu.scissor, &clipped))
    {
        return {0, 0, 0, 0};
    }
    return clipped;
}

void VulkanVideo::FlushForHazard(bool is_textured, bool is_semi, std::uint16_t tpage,
                                 std::uint16_t clut, const SDL_Rect& box, std::size_t need_verts,
                                 std::size_t need_indices)
{
    const bool overflow = m_gpu.vertex_count + need_verts > kMaxVertices ||
                          m_gpu.index_count + need_indices > kMaxIndices;
    const bool tex_hazard = is_textured && PrimSamplesPendingTiles(tpage, clut);
    const bool blend_hazard =
        (is_semi || m_gpu.check_mask) && OverlapsTileBits(m_gpu.pending_tiles, box);
    if (overflow || tex_hazard || blend_hazard)
    {
        FlushBuffer();
    }
}

void VulkanVideo::AppendVertices(const GpuVertex* verts, std::size_t n_verts,
                                 const std::uint16_t* idx, std::size_t n_idx, bool is_textured,
                                 bool is_semi, const SDL_Rect& box, std::uint16_t tpage,
                                 std::uint16_t clut)
{
    const auto base = static_cast<std::uint16_t>(m_gpu.vertex_count);
    std::memcpy(&m_gpu.vertices[m_gpu.vertex_count], verts, n_verts * sizeof(GpuVertex));
    std::uint16_t* dst_idx = &m_gpu.indices[m_gpu.index_count];
    for (std::size_t i = 0U; i < n_idx; ++i)
    {
        dst_idx[i] = static_cast<std::uint16_t>(base + idx[i]);
    }
    m_gpu.vertex_count += n_verts;
    m_gpu.index_count += n_idx;
    m_gpu.batch_has_texture = m_gpu.batch_has_texture || is_textured;
    m_gpu.batch_has_semitrans = m_gpu.batch_has_semitrans || is_semi;
    MarkTileBits(m_gpu.pending_tiles, box);
    if (is_textured)
    {
        RecordSampledRegion(tpage, clut);
    }
}

std::uint16_t VulkanVideo::PackPolygonTpage(const PolygonFlags& flags,
                                            std::uint16_t tpage) const noexcept
{
    auto packed = static_cast<std::uint16_t>(
        flags.textured ? ((tpage & kTpageMask) | kTpagePolygonBit)
                       : ((m_gpu.cur_tpage & kTpageMask) | kTpageNoTextureBit | kTpagePolygonBit));
    if (flags.shade && (flags.gouraud || flags.textured) && m_gpu.dither_flag)
    {
        packed = static_cast<std::uint16_t>(packed | kTpageDitherBit);
    }
    return packed;
}

void VulkanVideo::FinalizePolygonAttributes(std::array<GpuVertex, kQuadVertices>& verts,
                                            std::size_t n_verts, const PolygonFlags& flags,
                                            std::uint16_t clut, std::uint16_t tpage) const
{
    std::int16_t u_min = verts[0].u;
    std::int16_t u_max = verts[0].u;
    std::int16_t v_min = verts[0].v;
    std::int16_t v_max = verts[0].v;
    for (std::size_t i = 1U; i < n_verts; ++i)
    {
        u_min = std::min(u_min, verts[i].u);
        u_max = std::max(u_max, verts[i].u);
        v_min = std::min(v_min, verts[i].v);
        v_max = std::max(v_max, verts[i].v);
    }
    if (flags.textured)
    {
        if ((m_gpu.cur_twin & kByteMask) == kByteMask)
        {
            UnwrapAxisUv(verts, n_verts, &GpuVertex::u, &GpuVertex::x, u_min, u_max);
        }
        if (((m_gpu.cur_twin >> kByteShift) & kByteMask) == kByteMask)
        {
            UnwrapAxisUv(verts, n_verts, &GpuVertex::v, &GpuVertex::y, v_min, v_max);
        }
    }
    const std::uint16_t packed_tpage = PackPolygonTpage(flags, tpage);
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
}

int VulkanVideo::PushPolygon(const std::uint32_t* packets, int max_len, std::uint8_t code)
{
    const PolygonFlags flags{
        .textured = (code & kPrimTextured) != 0U,
        .gouraud = (code & kPrimGouraud) != 0U,
        .semi = (code & kPrimSemiTrans) != 0U,
        .quad = (code & kPrimExtraVertex) != 0U,
        .shade = (code & 1U) == 0U || (code & kPrimTextured) == 0U,
    };
    const std::size_t n_verts = flags.quad ? kQuadVertices : kTriVertices;
    std::array<GpuVertex, kQuadVertices> verts{};
    std::uint16_t clut = 0U;
    std::uint16_t tpage = m_gpu.cur_tpage;

    std::uint32_t color_word = packets[0];
    int at = 1;
    for (std::size_t i = 0U; i < n_verts && at < max_len; ++i)
    {
        SetVertexColor(verts[i], color_word, flags.shade, flags.semi);
        const std::uint32_t xy = packets[at++];
        verts[i].x = static_cast<std::int16_t>(core::SignExtend<kCoordBits>(xy));
        verts[i].y = static_cast<std::int16_t>(core::SignExtend<kCoordBits>(xy >> kHalfWordShift));
        if (flags.textured && at < max_len)
        {
            DecodeVertexUv(verts[i], packets[at++], i, clut, tpage);
        }
        if (flags.gouraud && i + 1U < n_verts && at < max_len)
        {
            color_word = packets[at++];
        }
    }

    FinalizePolygonAttributes(verts, n_verts, flags, clut, tpage);

    std::array<std::uint16_t, kQuadIndices> indices{};
    std::size_t n_idx = 0U;
    if (ValidTriangleSpan(verts[0], verts[1], verts[2]))
    {
        indices[n_idx++] = 0U;
        indices[n_idx++] = 1U;
        indices[n_idx++] = 2U;
    }
    constexpr std::size_t kQuadV3 = 3U;
    constexpr std::uint16_t kQuadI3 = 3U;
    if (flags.quad && ValidTriangleSpan(verts[2], verts[1], verts[kQuadV3]))
    {
        indices[n_idx++] = 2U;
        indices[n_idx++] = 1U;
        indices[n_idx++] = kQuadI3;
    }
    if (n_idx == 0U)
    {
        return at;
    }
    const SDL_Rect box = ClipVertexBounds(verts.data(), n_verts);
    if (box.w <= 0 || box.h <= 0)
    {
        return at;
    }
    FlushForHazard(flags.textured, flags.semi, tpage, clut, box, n_verts, n_idx);
    AppendVertices(verts.data(), n_verts, indices.data(), n_idx, flags.textured, flags.semi, box,
                   tpage, clut);
    return at;
}

void VulkanVideo::EmitLineQuad(int x0, int y0, int x1, int y1, std::uint32_t color,
                               std::uint16_t lt, bool is_semi)
{
    std::array<GpuVertex, kQuadVertices> q{};
    constexpr std::size_t kV3 = 3U;
    q[0].x = static_cast<std::int16_t>(x0);
    q[0].y = static_cast<std::int16_t>(y0);
    q[1].x = static_cast<std::int16_t>(x1);
    q[1].y = static_cast<std::int16_t>(y0);
    q[2].x = static_cast<std::int16_t>(x1);
    q[2].y = static_cast<std::int16_t>(y1);
    q[kV3].x = static_cast<std::int16_t>(x0);
    q[kV3].y = static_cast<std::int16_t>(y1);
    for (GpuVertex& v : q)
    {
        SetVertexColor(v, color, true, is_semi);
        v.tpage = lt;
        v.twin = m_gpu.cur_twin;
    }
    const SDL_Rect box = ClipVertexBounds(q.data(), q.size());
    if (box.w <= 0 || box.h <= 0)
    {
        return;
    }
    if (m_gpu.vertex_count + kQuadVertices > kMaxVertices ||
        m_gpu.index_count + kQuadIndices > kMaxIndices)
    {
        FlushBuffer();
    }
    constexpr std::array<std::uint16_t, kQuadIndices> kIdx = {0U, 1U, 2U, 0U, 2U, 3U};
    AppendVertices(q.data(), q.size(), kIdx.data(), kIdx.size(), false, is_semi, box);
}

void VulkanVideo::EmitLineSegment(std::int16_t x0, std::int16_t y0, std::int16_t x1,
                                  std::int16_t y1, std::uint32_t c0, std::uint32_t c1, bool is_semi)
{
    const int dx = static_cast<int>(x1) - static_cast<int>(x0);
    const int dy = static_cast<int>(y1) - static_cast<int>(y0);
    if (std::abs(dx) >= kVramWidth || std::abs(dy) >= kVramHeight)
    {
        return;
    }
    const int min_x = std::min(static_cast<int>(x0), static_cast<int>(x1));
    const int min_y = std::min(static_cast<int>(y0), static_cast<int>(y1));
    const int max_x = std::max(static_cast<int>(x0), static_cast<int>(x1));
    const int max_y = std::max(static_cast<int>(y0), static_cast<int>(y1));
    const SDL_Rect raw{min_x + m_gpu.draw_offset_x, min_y + m_gpu.draw_offset_y, max_x - min_x + 1,
                       max_y - min_y + 1};
    SDL_Rect seg_box{0, 0, 0, 0};
    if (!SDL_GetRectIntersection(&raw, &m_gpu.scissor, &seg_box))
    {
        return;
    }
    FlushForHazard(false, is_semi, m_gpu.cur_tpage, 0U, seg_box, kQuadVertices, kQuadIndices);

    auto lt = static_cast<std::uint16_t>((m_gpu.cur_tpage & kTpageMask) | kTpageNoTextureBit);
    if (m_gpu.dither_flag)
    {
        lt = static_cast<std::uint16_t>(lt | kTpageDitherBit);
    }
    const int steps = std::max(std::abs(dx), std::abs(dy));
    if (steps == 0)
    {
        EmitLineQuad(x0, y0, x0 + 1, y0 + 1, c0, lt, is_semi);
        return;
    }

    LineDda dda = LineDda::Create(x0, y0, dx, dy, steps);
    constexpr std::uint32_t kRgbMask = 0x00FFFFFFU;
    if ((c0 & kRgbMask) == (c1 & kRgbMask))
    {
        const bool horiz = std::abs(dx) >= std::abs(dy);
        int run_x0 = dda.X();
        int run_y0 = dda.Y();
        int run_x1 = run_x0;
        int run_y1 = run_y0;
        for (int i = 1; i <= steps; ++i)
        {
            dda.Advance();
            const int px = dda.X();
            const int py = dda.Y();
            if (horiz ? (py == run_y0) : (px == run_x0))
            {
                run_x1 = px;
                run_y1 = py;
                continue;
            }
            EmitLineQuad(std::min(run_x0, run_x1), std::min(run_y0, run_y1),
                         std::max(run_x0, run_x1) + 1, std::max(run_y0, run_y1) + 1, c0, lt,
                         is_semi);
            run_x0 = run_x1 = px;
            run_y0 = run_y1 = py;
        }
        EmitLineQuad(std::min(run_x0, run_x1), std::min(run_y0, run_y1),
                     std::max(run_x0, run_x1) + 1, std::max(run_y0, run_y1) + 1, c0, lt, is_semi);
        return;
    }

    for (int i = 0; i <= steps; ++i)
    {
        const int px = dda.X();
        const int py = dda.Y();
        EmitLineQuad(px, py, px + 1, py + 1, LerpLineColor(c0, c1, i, steps), lt, is_semi);
        dda.Advance();
    }
}

int VulkanVideo::PushLine(const std::uint32_t* packets, int max_len, std::uint8_t code)
{
    const bool is_gouraud = (code & kPrimGouraud) != 0U;
    const bool is_semi = (code & kPrimSemiTrans) != 0U;
    int points = static_cast<int>((static_cast<unsigned>(code) >> 2U) & kTwoBitMask) + 1;
    const bool has_pad = points != 1;
    if (points == 1)
    {
        points = 2;
    }
    std::array<std::int16_t, kQuadVertices> px{};
    std::array<std::int16_t, kQuadVertices> py{};
    std::array<std::uint32_t, kQuadVertices> colors{};
    colors.fill(packets[0]);
    int at = 1;
    int parsed = 0;
    for (int i = 0; i < points && at < max_len; ++i)
    {
        const auto idx = static_cast<std::size_t>(i);
        const std::uint32_t xy = packets[at++];
        px[idx] = static_cast<std::int16_t>(core::SignExtend<kCoordBits>(xy));
        py[idx] = static_cast<std::int16_t>(core::SignExtend<kCoordBits>(xy >> kHalfWordShift));
        parsed = i + 1;
        if (is_gouraud && i + 1 < points && at < max_len)
        {
            colors[idx + 1U] = packets[at++];
        }
    }
    if (has_pad && at < max_len)
    {
        ++at;
    }
    for (int s = 0; s + 1 < parsed; ++s)
    {
        const auto idx = static_cast<std::size_t>(s);
        EmitLineSegment(px[idx], py[idx], px[idx + 1U], py[idx + 1U], colors[idx], colors[idx + 1U],
                        is_semi);
    }
    return at;
}

void VulkanVideo::EmitTileQuad(const TileSpec& tile)
{
    const int u0 = m_gpu.tex_flip_x ? (tile.tu + 1) : tile.tu;
    const int u1 = m_gpu.tex_flip_x ? (tile.tu + 1 - tile.w) : (tile.tu + tile.w);
    const int v0 = m_gpu.tex_flip_y ? (tile.tv + 1) : tile.tv;
    const int v1 = m_gpu.tex_flip_y ? (tile.tv + 1 - tile.h) : (tile.tv + tile.h);
    const auto u_min =
        static_cast<std::int16_t>(m_gpu.tex_flip_x ? (tile.tu - tile.w + 1) : tile.tu);
    const auto u_max =
        static_cast<std::int16_t>(m_gpu.tex_flip_x ? tile.tu : (tile.tu + tile.w - 1));
    const auto v_min =
        static_cast<std::int16_t>(m_gpu.tex_flip_y ? (tile.tv - tile.h + 1) : tile.tv);
    const auto v_max =
        static_cast<std::int16_t>(m_gpu.tex_flip_y ? tile.tv : (tile.tv + tile.h - 1));

    const std::uint16_t tpage =
        tile.textured
            ? static_cast<std::uint16_t>(m_gpu.cur_tpage & kTpageMask)
            : static_cast<std::uint16_t>((m_gpu.cur_tpage & kTpageMask) | kTpageNoTextureBit);

    GpuVertex tmpl{};
    tmpl.clut = tile.clut;
    tmpl.tpage = tpage;
    tmpl.twin = m_gpu.cur_twin;
    tmpl.u_min = u_min;
    tmpl.v_min = v_min;
    tmpl.u_max = u_max;
    tmpl.v_max = v_max;
    SetVertexColor(tmpl, tile.color_word, tile.shade, tile.semi);

    std::array<GpuVertex, kQuadVertices> q = {tmpl, tmpl, tmpl, tmpl};
    const auto x0 = static_cast<std::int16_t>(tile.x);
    const auto x1 = static_cast<std::int16_t>(tile.x + tile.w);
    const auto y0 = static_cast<std::int16_t>(tile.y);
    const auto y1 = static_cast<std::int16_t>(tile.y + tile.h);
    const auto su0 = static_cast<std::int16_t>(u0);
    const auto su1 = static_cast<std::int16_t>(u1);
    const auto sv0 = static_cast<std::int16_t>(v0);
    const auto sv1 = static_cast<std::int16_t>(v1);
    constexpr std::size_t kV3 = 3U;
    q[0].x = x0;
    q[0].y = y0;
    q[0].u = su0;
    q[0].v = sv0;
    q[1].x = x1;
    q[1].y = y0;
    q[1].u = su1;
    q[1].v = sv0;
    q[2].x = x0;
    q[2].y = y1;
    q[2].u = su0;
    q[2].v = sv1;
    q[kV3].x = x1;
    q[kV3].y = y1;
    q[kV3].u = su1;
    q[kV3].v = sv1;

    const SDL_Rect box = ClipVertexBounds(q.data(), q.size());
    if (box.w <= 0 || box.h <= 0)
    {
        return;
    }
    FlushForHazard(tile.textured, tile.semi, m_gpu.cur_tpage, tile.clut, box, kQuadVertices,
                   kQuadIndices);
    constexpr std::array<std::uint16_t, kQuadIndices> kIdx = {0U, 1U, 2U, 2U, 1U, 3U};
    AppendVertices(q.data(), q.size(), kIdx.data(), kIdx.size(), tile.textured, tile.semi, box,
                   m_gpu.cur_tpage, tile.clut);
}

int VulkanVideo::PushTile(const std::uint32_t* packets, int max_len, std::uint8_t code)
{
    TileSpec tile{};
    tile.textured = (code & kPrimTextured) != 0U;
    tile.semi = (code & kPrimSemiTrans) != 0U;
    tile.shade = (code & 1U) == 0U || !tile.textured;
    tile.color_word = packets[0];
    int at = 1;
    if (at >= max_len)
    {
        return at;
    }
    const std::uint32_t xy = packets[at++];
    tile.x = static_cast<std::int16_t>(core::SignExtend<kCoordBits>(xy));
    tile.y = static_cast<std::int16_t>(core::SignExtend<kCoordBits>(xy >> kHalfWordShift));
    if (tile.textured && at < max_len)
    {
        const std::uint32_t uv = packets[at++];
        tile.tu = static_cast<int>(uv & kByteMask);
        tile.tv = static_cast<int>((uv >> kByteShift) & kByteMask);
        tile.clut = static_cast<std::uint16_t>(uv >> kHalfWordShift);
    }
    if (at <= max_len)
    {
        DecodeTileSize(code, packets, at, max_len, tile.w, tile.h);
    }
    if (tile.w > 0 && tile.h > 0)
    {
        EmitTileQuad(tile);
    }
    return at;
}

void VulkanVideo::UpdateScissor()
{
    const int width = m_gpu.area_end_x - m_gpu.area_start_x + 1;
    const int height = m_gpu.area_end_y - m_gpu.area_start_y + 1;
    const SDL_Rect next =
        (width <= 0 || height <= 0)
            ? SDL_Rect{0, 0, 0, 0}
            : ClampToVram({m_gpu.area_start_x, m_gpu.area_start_y, width, height});
    if (next.x == m_gpu.scissor.x && next.y == m_gpu.scissor.y && next.w == m_gpu.scissor.w &&
        next.h == m_gpu.scissor.h)
    {
        return;
    }
    FlushBuffer();
    m_gpu.scissor = next;
}

bool VulkanVideo::UploadBatchGeometry(SDL_GPUCommandBuffer* cmd, bool needs_dst)
{
    SDL_GPUDevice* dev = m_gpu.device.get();
    const auto vtx_bytes = static_cast<Uint32>(m_gpu.vertex_count * sizeof(GpuVertex));
    const auto idx_bytes = static_cast<Uint32>(m_gpu.index_count * sizeof(std::uint16_t));
    const Uint32 vtx_aligned = AlignRingBytes(vtx_bytes);
    const Uint32 total_bytes = vtx_aligned + idx_bytes;

    Uint32 xfer_off = 0U;
    bool xfer_cycle = true;
    AllocGpuRingSlot(total_bytes, kVtxTransferRingBytes, m_gpu.vtx_transfer_used,
                     m_gpu.vtx_transfer_cycle, xfer_off, xfer_cycle);
    auto* mapped = static_cast<std::uint8_t*>(
        SDL_MapGPUTransferBuffer(dev, m_gpu.vtx_transfer.Get(), xfer_cycle));
    if (mapped == nullptr)
    {
        return false;
    }
    std::memcpy(mapped + xfer_off, m_gpu.vertices.data(), vtx_bytes);
    std::memcpy(mapped + xfer_off + vtx_aligned, m_gpu.indices.data(), idx_bytes);
    SDL_UnmapGPUTransferBuffer(dev, m_gpu.vtx_transfer.Get());

    bool vbuf_cycle = true;
    AllocGpuRingSlot(vtx_bytes, kVbufRingBytes, m_gpu.vbuf_used, m_gpu.vbuf_cycle,
                     m_gpu.batch_vbuf_offset, vbuf_cycle);
    bool ibuf_cycle = true;
    AllocGpuRingSlot(idx_bytes, kIbufRingBytes, m_gpu.ibuf_used, m_gpu.ibuf_cycle,
                     m_gpu.batch_ibuf_offset, ibuf_cycle);

    const bool sync_vram_tex =
        m_gpu.batch_has_texture && TilesOverlap(m_gpu.vram_dirty_tiles, m_gpu.batch_sample_tiles);
    SDL_Rect copy_1x = sync_vram_tex ? m_gpu.vram_dirty : SDL_Rect{0, 0, 0, 0};
    if (needs_dst)
    {
        copy_1x = UnionRect(copy_1x, TileMaskBounds(m_gpu.pending_tiles));
    }

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTransferBufferLocation vsrc{m_gpu.vtx_transfer.Get(), xfer_off};
    const SDL_GPUBufferRegion vdst{m_gpu.vbuf.Get(), m_gpu.batch_vbuf_offset, vtx_bytes};
    SDL_UploadToGPUBuffer(copy, &vsrc, &vdst, vbuf_cycle);
    const SDL_GPUTransferBufferLocation isrc{m_gpu.vtx_transfer.Get(), xfer_off + vtx_aligned};
    const SDL_GPUBufferRegion idst{m_gpu.ibuf.Get(), m_gpu.batch_ibuf_offset, idx_bytes};
    SDL_UploadToGPUBuffer(copy, &isrc, &idst, ibuf_cycle);
    CopyTextureRegion(copy, m_gpu.vram_1x.Get(), m_gpu.vram_sample.Get(), copy_1x);
    if (sync_vram_tex)
    {
        m_gpu.vram_dirty = {0, 0, 0, 0};
        m_gpu.vram_dirty_tiles.fill(0ULL);
    }
    SDL_EndGPUCopyPass(copy);
    return true;
}

void VulkanVideo::ResetBatchBuffer() noexcept
{
    m_gpu.vertex_count = 0U;
    m_gpu.index_count = 0U;
    m_gpu.batch_has_texture = false;
    m_gpu.batch_has_semitrans = false;
    m_gpu.pending_tiles.fill(0ULL);
    m_gpu.batch_sample_tiles.fill(0ULL);
}

void VulkanVideo::Reset()
{
    FlushBuffer();
    m_gpu.cur_tpage = 0U;
    m_gpu.cur_twin = kDefaultTwin;
    m_gpu.tex_flip_x = false;
    m_gpu.tex_flip_y = false;
    m_gpu.dither_flag = false;
    m_gpu.set_mask = false;
    m_gpu.check_mask = false;
}

void VulkanVideo::DisplayEnable(bool on)
{
    m_gpu.disp_on = on;
}

void VulkanVideo::DisplayArea(unsigned int x, unsigned int y)
{
    m_gpu.disp_x = static_cast<int>(x);
    m_gpu.disp_y = static_cast<int>(y);
}

void VulkanVideo::DisplayHorizontalRange(unsigned int start, unsigned int end)
{
    m_gpu.disp_horiz = static_cast<int>(end - start) / kHorizRangeDivisor;
}

void VulkanVideo::DisplayVerticalRange(unsigned int start, unsigned int end)
{
    if (end > start)
    {
        m_gpu.disp_v_lines = static_cast<int>(end - start);
    }
}

void VulkanVideo::SetDisplayMode(const psx::VideoDisplayMode& mode)
{
    m_gpu.display_rgb24 = mode.rgb24 != 0U;
    m_gpu.display_pal = mode.pal != 0U;
    constexpr std::array<int, 4> kWidths = {
        static_cast<int>(kDefaultDisplayWidth),
        static_cast<int>(kWidth320),
        static_cast<int>(kWidth512),
        static_cast<int>(kWidth640),
    };
    m_gpu.disp_w = mode.horizontal_resolution_384 != 0U
                       ? static_cast<int>(kWidth384)
                       : kWidths[mode.horizontal_resolution & kTwoBitMask];
    m_gpu.disp_h = mode.vertical_resolution != 0U ? static_cast<int>(kHeight480)
                                                  : static_cast<int>(kDefaultDisplayHeight);
}

void VulkanVideo::SetTexpageMode(const psx::VideoTexpageMode& mode)
{
    constexpr unsigned kTexYShift = 4U;
    constexpr unsigned kSemiShift = 5U;
    constexpr unsigned kBppShift = 7U;
    constexpr unsigned kDitherShift = 9U;
    constexpr unsigned kDfeShift = 10U;
    constexpr unsigned kExtraVramShift = 11U;
    constexpr std::uint32_t kMask4 = 0xFU;
    constexpr std::uint32_t kMask2 = 0x3U;
    const auto packed = static_cast<std::uint16_t>(
        (mode.tex_x & kMask4) | ((mode.tex_y & 1U) << kTexYShift) |
        ((mode.semi_transparency & kMask2) << kSemiShift) | ((mode.bpp & kMask2) << kBppShift) |
        ((mode.dither & 1U) << kDitherShift) | ((mode.dfe & 1U) << kDfeShift) |
        ((mode.tex_y_extra_vram & 1U) << kExtraVramShift));
    m_gpu.dither_flag = (packed & kTpageDitherFlag) != 0U;
    m_gpu.cur_tpage = static_cast<std::uint16_t>(packed & kTpageMask);
    m_gpu.tex_flip_x = mode.tex_flip_x != 0U;
    m_gpu.tex_flip_y = mode.tex_flip_y != 0U;
}

void VulkanVideo::SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                                   unsigned int off_y)
{
    constexpr unsigned kMask5 = 0x1FU;
    constexpr unsigned kStep = 8U;
    const auto mx = static_cast<std::uint8_t>(~((mask_x & kMask5) * kStep));
    const auto my = static_cast<std::uint8_t>(~((mask_y & kMask5) * kStep));
    const auto ox = static_cast<std::uint8_t>(((off_x & mask_x) & kMask5) * kStep);
    const auto oy = static_cast<std::uint8_t>(((off_y & mask_y) & kMask5) * kStep);
    m_gpu.cur_twin = static_cast<std::uint32_t>(mx) |
                     (static_cast<std::uint32_t>(my) << kByteShift) |
                     (static_cast<std::uint32_t>(ox) << kHalfWordShift) |
                     (static_cast<std::uint32_t>(oy) << kTopByteShift);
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
    const int next_x = core::SignExtend<kCoordBits>(static_cast<std::uint32_t>(x));
    const int next_y = core::SignExtend<kCoordBits>(static_cast<std::uint32_t>(y));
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
    if (packets == nullptr || max_len <= 0)
    {
        return 0;
    }
    const auto code = static_cast<std::uint8_t>((packets[0] >> kTopByteShift) & kByteMask);
    if ((code & kPrimLineFlag) == 0U && (code & kPrimTriangle) != 0U)
    {
        return PushPolygon(packets, max_len, code);
    }
    if ((code & kPrimTypeMask) == kPrimLineFlag)
    {
        return PushLine(packets, max_len, code);
    }
    if ((code & kPrimTypeMask) == kPrimTileFlag)
    {
        return PushTile(packets, max_len, code);
    }
    return 1;
}

void VulkanVideo::FlushBuffer()
{
    if (m_gpu.vertex_count == 0U || m_gpu.index_count == 0U)
    {
        return;
    }
    if (m_gpu.scissor.w <= 0 || m_gpu.scissor.h <= 0 || !m_gpu.device)
    {
        ResetBatchBuffer();
        return;
    }
    SDL_GPUCommandBuffer* cmd = AcquireCmd();
    const bool needs_dst = m_gpu.batch_has_semitrans || m_gpu.check_mask;
    if (cmd == nullptr || !UploadBatchGeometry(cmd, needs_dst))
    {
        return;
    }

    DrawBatchToVram(cmd);
    MarkVramDirty(TileMaskBounds(m_gpu.pending_tiles));
    ResetBatchBuffer();
}

}
