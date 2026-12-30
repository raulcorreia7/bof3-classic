// SPDX-License-Identifier: MIT
// Integer rasterization adapted from bof3-player, psx-machine/src/gpu/raster.rs.
// Copyright (c) 2026 Raúl Correia and BOF3 contributors. See NOTICE.

#include "platform/video/psx_raster.h"

#include "base/bits.h"
#include "base/endian.h"
#include "base/strings.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <utility>

namespace host
{
namespace psx_raster_detail
{
namespace
{

constexpr int kWidth = static_cast<int>(psx::kCanonicalVramWidth);
constexpr int kHeight = static_cast<int>(psx::kCanonicalVramHeight);
constexpr int kXMask = kWidth - 1;
constexpr int kYMask = kHeight - 1;
constexpr int kMaskBit = 0x8000;
constexpr int kFracBits = 12;
constexpr int kOne = 1 << kFracBits;
constexpr int kDither[4][4] = {
    {-4, 0, -3, 1},
    {2, -2, 3, -1},
    {-3, 1, -4, 0},
    {3, -1, 2, -2},
};

using Pixel = std::uint16_t;

struct Vertex
{
    int x = 0;
    int y = 0;
    std::array<int, 5> attr{};
};

struct Paint
{
    bool textured = false;
    bool raw = false;
    bool semi = false;
    bool dither = false;
    bool shaded = false;
    int clut = 0;
};

struct RasterState
{
    Pixel* vram = nullptr;
    const Pixel* clut_row = nullptr;
    int clut_x = 0;
    int page_x = 0;
    int page_y = 0;
    int keep_u = 255;
    int keep_v = 255;
    int set_u = 0;
    int set_v = 0;
    int set_mask = 0;
    int check_mask = 0;
    int blend_mode = 0;
    int depth = 0;
    int left = 0;
    int top = 0;
    int right = kWidth - 1;
    int bottom = kHeight - 1;
    bool flip_x = false;
    bool flip_y = false;
};

struct Plane
{
    std::int64_t base = 0;
    std::int64_t dx = 0;
    std::int64_t dy = 0;
};

constexpr int FloorDiv(int n, int d) noexcept
{
    return (n / d) - (n % d < 0 ? 1 : 0);
}

struct EdgeStepper
{
    int dx = 0;
    int dy = 0;
    int abs_dy = 0;
    int q = 0;
    int r = 0;
    int step_q = 0;
    int step_r = 0;
    int rest = 0;

    static EdgeStepper Create(const Vertex& a, const Vertex& b, int y0) noexcept
    {
        EdgeStepper e{};
        e.dx = b.x - a.x;
        e.dy = b.y - a.y;
        const int thresh = (e.dy < 0 || (e.dy == 0 && e.dx > 0)) ? 0 : 1;
        e.rest = (e.dx * (y0 - a.y)) + (e.dy * a.x) - thresh;
        if (e.dy != 0)
        {
            e.abs_dy = std::abs(e.dy);
            e.q = FloorDiv(e.rest, e.abs_dy);
            e.r = e.rest - (e.q * e.abs_dy);
            e.step_q = FloorDiv(e.dx, e.abs_dy);
            e.step_r = e.dx - (e.step_q * e.abs_dy);
        }
        return e;
    }

    void Clip(int& left, int& right) const noexcept
    {
        left = dy < 0 ? std::max(left, -q) : left;
        right = dy > 0 ? std::min(right, q) : ((dy == 0 && rest < 0) ? (left - 1) : right);
    }

    void Step() noexcept
    {
        if (dy == 0)
        {
            rest += dx;
            return;
        }
        q += step_q;
        r += step_r;
        if (r >= abs_dy)
        {
            r -= abs_dy;
            ++q;
        }
    }
};

template <typename P> P* RowPtr(P* vram, int y) noexcept
{
    return vram + (static_cast<std::size_t>(y & kYMask) * static_cast<std::size_t>(kWidth));
}

constexpr int ClampTo5(int v) noexcept
{
    return std::clamp(v, 0, 255) >> 3;
}

constexpr Pixel PackRgb5(int r5, int g5, int b5, int mask) noexcept
{
    return static_cast<Pixel>(mask | r5 | (g5 << 5) | (b5 << 10));
}

constexpr int BlendChannel(int mode, int back, int front) noexcept
{
    return mode == 0   ? ((back + front) >> 1)
           : mode == 1 ? std::min(31, back + front)
           : mode == 2 ? std::max(0, back - front)
                       : std::min(31, back + (front >> 2));
}

constexpr Pixel BlendRgb(int mode, Pixel dest, int r5, int g5, int b5, int mask) noexcept
{
    return PackRgb5(BlendChannel(mode, dest & 31, r5), BlendChannel(mode, (dest >> 5) & 31, g5),
                    BlendChannel(mode, (dest >> 10) & 31, b5), mask);
}

void WriteSolidSpan(Pixel* row, int start, int end, Pixel solid, int check_mask) noexcept
{
    if (check_mask == 0)
    {
        std::fill_n(row + start, end - start + 1, solid);
        return;
    }
    for (int x = start; x <= end; ++x)
    {
        if ((row[x] & check_mask) == 0)
        {
            row[x] = solid;
        }
    }
}

Plane AttributePlane(const Vertex& a, const Vertex& b, const Vertex& c, int area,
                     std::size_t idx) noexcept
{
    const auto u = static_cast<std::int64_t>(b.attr[idx] - a.attr[idx]) * kOne;
    const auto v = static_cast<std::int64_t>(c.attr[idx] - a.attr[idx]) * kOne;
    const auto dx = ((u * (c.y - a.y)) - (v * (b.y - a.y))) / area;
    const auto dy = ((v * (b.x - a.x)) - (u * (c.x - a.x))) / area;
    return {(static_cast<std::int64_t>(a.attr[idx]) * kOne) + (kOne / 2) - (a.x * dx) - (a.y * dy),
            dx, dy};
}

Pixel SampleTexelRow(const RasterState& st, const Pixel* tex_row, int u_raw) noexcept
{
    const int u = (u_raw & st.keep_u) | st.set_u;
    if (st.depth == 2)
    {
        return tex_row[(st.page_x + u) & kXMask];
    }
    const int shift = st.depth == 0 ? 2 : 1;
    const int packed = tex_row[(st.page_x + (u >> shift)) & kXMask];
    const int idx =
        st.depth == 0 ? ((packed >> ((u & 3) << 2)) & 15) : ((packed >> ((u & 1) << 3)) & 255);
    return st.clut_row[(st.clut_x + idx) & kXMask];
}

void ShadePixel(Pixel& dest, int r, int g, int b, int dither, const Paint& paint,
                const RasterState& st, const Pixel* tex_row = nullptr, int u = 0) noexcept
{
    if (st.check_mask != 0 && (dest & st.check_mask) != 0)
    {
        return;
    }
    int mask_bits = st.set_mask;
    int r5 = 0;
    int g5 = 0;
    int b5 = 0;
    bool blend = paint.semi;
    const int d = paint.dither ? dither : 0;
    if (tex_row != nullptr)
    {
        const Pixel texel = SampleTexelRow(st, tex_row, u);
        if (texel == 0U)
        {
            return;
        }
        mask_bits |= texel & kMaskBit;
        blend = blend && ((texel & kMaskBit) != 0);
        r5 = texel & 31;
        g5 = (texel >> 5) & 31;
        b5 = (texel >> 10) & 31;
        if (!paint.raw)
        {
            r5 = ClampTo5(((r5 * r) >> 4) + d);
            g5 = ClampTo5(((g5 * g) >> 4) + d);
            b5 = ClampTo5(((b5 * b) >> 4) + d);
        }
    }
    else
    {
        r5 = ClampTo5(r + d);
        g5 = ClampTo5(g + d);
        b5 = ClampTo5(b + d);
    }
    dest = blend ? BlendRgb(st.blend_mode, dest, r5, g5, b5, mask_bits)
                 : PackRgb5(r5, g5, b5, mask_bits);
}

void DrawRect(const RasterState& st, const Vertex& a, int w, int h, const Paint& paint) noexcept
{
    const int y0 = std::max(a.y, st.top);
    const int y1 = std::min(st.bottom, a.y + h - 1);
    const int x0 = std::max(a.x, st.left);
    const int x1 = std::min(st.right, a.x + w - 1);
    if (y0 > y1 || x0 > x1)
    {
        return;
    }
    const int cr = a.attr[0];
    const int cg = a.attr[1];
    const int cb = a.attr[2];
    if (!paint.textured && !paint.semi)
    {
        const Pixel solid = PackRgb5(ClampTo5(cr), ClampTo5(cg), ClampTo5(cb), st.set_mask);
        for (int y = y0; y <= y1; ++y)
        {
            WriteSolidSpan(RowPtr(st.vram, y), x0, x1, solid, st.check_mask);
        }
        return;
    }
    Paint eff = paint;
    eff.raw = paint.raw || (cr == 128 && cg == 128 && cb == 128);
    const int du = st.flip_x ? -1 : 1;
    const int u0 = a.attr[3] + (st.flip_x ? (a.x - x0) : (x0 - a.x));
    for (int y = y0; y <= y1; ++y)
    {
        Pixel* dst_row = RowPtr(st.vram, y);
        const int v_raw = a.attr[4] + (st.flip_y ? (a.y - y) : (y - a.y));
        const Pixel* tex_row = paint.textured
                                   ? RowPtr(st.vram, st.page_y + ((v_raw & st.keep_v) | st.set_v))
                                   : nullptr;
        for (int x = x0, u = u0; x <= x1; ++x, u += du)
        {
            ShadePixel(dst_row[x], cr, cg, cb, 0, eff, st, tex_row, u);
        }
    }
}

void DrawTriangle(const RasterState& st, Vertex a, Vertex b, Vertex c, const Paint& paint) noexcept
{
    const int left = std::min({a.x, b.x, c.x});
    const int right = std::max({a.x, b.x, c.x});
    const int top = std::min({a.y, b.y, c.y});
    const int bottom = std::max({a.y, b.y, c.y});
    const int y0 = std::max(top, st.top);
    const int y1 = std::min(bottom, st.bottom);
    const int min_x = std::max(left, st.left);
    const int max_x = std::min(right, st.right);
    if (right - left >= kWidth || bottom - top >= kHeight || y0 > y1 || min_x > max_x)
    {
        return;
    }
    if (std::pair{b.x, b.y} < std::pair{a.x, a.y})
    {
        std::swap(a, b);
    }
    if (std::pair{c.x, c.y} < std::pair{a.x, a.y})
    {
        std::swap(a, c);
    }
    int area = ((b.x - a.x) * (c.y - a.y)) - ((b.y - a.y) * (c.x - a.x));
    if (area == 0)
    {
        return;
    }
    if (area < 0)
    {
        std::swap(b, c);
        area = -area;
    }

    Paint eff = paint;
    eff.raw = paint.raw || (paint.textured && !paint.shaded && !paint.dither && a.attr[0] == 128 &&
                            a.attr[1] == 128 && a.attr[2] == 128);
    const bool flat_opaque = !paint.textured && !paint.semi && !paint.dither && !paint.shaded;
    const Pixel flat_solid = flat_opaque ? PackRgb5(ClampTo5(a.attr[0]), ClampTo5(a.attr[1]),
                                                    ClampTo5(a.attr[2]), st.set_mask)
                                         : Pixel{0U};
    std::array<Plane, 5> planes{};
    for (std::size_t i = 0U; i < 5U; ++i)
    {
        if ((i < 3U && paint.shaded) || (i >= 3U && paint.textured))
        {
            planes[i] = AttributePlane(a, b, c, area, i);
        }
    }

    EdgeStepper e0 = EdgeStepper::Create(a, b, y0);
    EdgeStepper e1 = EdgeStepper::Create(b, c, y0);
    EdgeStepper e2 = EdgeStepper::Create(c, a, y0);
    for (int y = y0; y <= y1; ++y, e0.Step(), e1.Step(), e2.Step())
    {
        int start = min_x;
        int end = max_x;
        e0.Clip(start, end);
        e1.Clip(start, end);
        e2.Clip(start, end);
        if (start > end)
        {
            continue;
        }
        Pixel* dst_row = RowPtr(st.vram, y);
        if (flat_opaque)
        {
            WriteSolidSpan(dst_row, start, end, flat_solid, st.check_mask);
            continue;
        }
        std::array<std::int64_t, 5> cur{};
        for (std::size_t i = 0U; i < 5U; ++i)
        {
            cur[i] = planes[i].base + (planes[i].dx * start) + (planes[i].dy * y);
        }
        for (int x = start; x <= end; ++x)
        {
            const int cr = paint.shaded ? static_cast<int>(cur[0] >> kFracBits) : a.attr[0];
            const int cg = paint.shaded ? static_cast<int>(cur[1] >> kFracBits) : a.attr[1];
            const int cb = paint.shaded ? static_cast<int>(cur[2] >> kFracBits) : a.attr[2];
            const Pixel* tex_row =
                paint.textured
                    ? RowPtr(st.vram,
                             st.page_y +
                                 ((static_cast<int>(cur[4] >> kFracBits) & st.keep_v) | st.set_v))
                    : nullptr;
            ShadePixel(dst_row[x], cr, cg, cb, kDither[y & 3][x & 3], eff, st, tex_row,
                       static_cast<int>(cur[3] >> kFracBits));
            for (std::size_t i = 0U; i < 5U; ++i)
            {
                cur[i] += planes[i].dx;
            }
        }
    }
}

void DrawLine(const RasterState& st, const Vertex& a, const Vertex& b, const Paint& paint) noexcept
{
    const int dx = b.x - a.x;
    const int dy = b.y - a.y;
    if (std::abs(dx) >= kWidth || std::abs(dy) >= kHeight)
    {
        return;
    }
    const int steps = std::max(std::abs(dx), std::abs(dy));
    const auto step = [steps](std::int64_t d) noexcept
    { return steps == 0 ? 0 : ((d * (1LL << 32)) + (d < 0 ? 1 - steps : steps - 1)) / steps; };
    const std::int64_t step_x = step(dx);
    const std::int64_t step_y = step(dy);
    const std::int64_t bias_y = dy < 0 ? 1024 : 0;
    const int denom = std::max(1, steps);
    for (int i = 0; i <= steps; ++i)
    {
        const int x = a.x + static_cast<int>(((step_x * i) + (1LL << 31) - 1024) >> 32);
        const int y = a.y + static_cast<int>(((step_y * i) + (1LL << 31) - bias_y) >> 32);
        if (x < st.left || x > st.right || y < st.top || y > st.bottom)
        {
            continue;
        }
        const auto ch = [&](std::size_t j) noexcept
        {
            return a.attr[j] +
                   ((((b.attr[j] - a.attr[j]) * kOne / denom) * i + (kOne / 2)) >> kFracBits);
        };
        ShadePixel(RowPtr(st.vram, y)[x & kXMask], ch(0U), ch(1U), ch(2U), kDither[y & 3][x & 3],
                   paint, st);
    }
}

template <typename VramPtr, typename BytePtr, typename CopyRowFn, typename PixelFn>
void TransferVramRows(VramPtr vram, const psx::VideoRect& rect, BytePtr bytes, bool can_memcpy,
                      CopyRowFn copy_row, PixelFn per_pixel) noexcept
{
    if (bytes == nullptr || rect.w <= 0 || rect.h <= 0)
    {
        return;
    }
    const int rx = rect.x & kXMask;
    const std::size_t row_bytes = static_cast<std::size_t>(rect.w) * sizeof(Pixel);
    const bool fast =
        std::endian::native == std::endian::little && can_memcpy && rx + rect.w <= kWidth;
    for (int y = 0; y < rect.h; ++y)
    {
        VramPtr row = RowPtr(vram, rect.y + y);
        if (fast)
        {
            copy_row(row + rx, bytes, row_bytes);
            bytes += row_bytes;
            continue;
        }
        for (int x = 0; x < rect.w; ++x, bytes += sizeof(Pixel))
        {
            per_pixel(row[(rx + x) & kXMask], bytes);
        }
    }
}

}
}

bool ParseRendererMode(std::string_view text, RendererMode& out) noexcept
{
    static constexpr std::array<std::pair<std::string_view, RendererMode>, 6> kAliases = {{
        {"auto", RendererMode::Auto},
        {"vulkan", RendererMode::Vulkan},
        {"opengles", RendererMode::OpenGLES},
        {"gles", RendererMode::OpenGLES},
        {"opengl", RendererMode::OpenGLES},
        {"software", RendererMode::Software},
    }};
    const std::string_view trimmed = core::TrimAscii(text);
    for (const auto& [name, mode] : kAliases)
    {
        if (core::EqualsIgnoreCaseAscii(trimmed, name))
        {
            out = mode;
            return true;
        }
    }
    return false;
}

PresentLayout ComputePresentLayout(int win_w, int win_h, PresentRect full_src,
                                   float display_aspect) noexcept
{
    if (display_aspect <= 0.0F || win_w <= 0 || win_h <= 0)
    {
        return {full_src, {0, 0, win_w, win_h}};
    }
    const bool wide = (static_cast<float>(win_w) / static_cast<float>(win_h)) > display_aspect;
    const int w =
        wide ? core::RoundAwayFromZero(static_cast<float>(win_h) * display_aspect) : win_w;
    const int h =
        wide ? win_h : core::RoundAwayFromZero(static_cast<float>(win_w) / display_aspect);
    return {full_src, {(win_w - w) / 2, (win_h - h) / 2, w, h}};
}

float ConsoleDisplayAspect(int disp_horiz, int disp_v_lines, bool is_pal) noexcept
{
    const float active_h = is_pal ? 276.66F : 280.0F;
    const float active_v = is_pal ? 288.0F : 240.0F;
    const float h = disp_horiz > 0 ? static_cast<float>(disp_horiz) : 256.0F;
    const float v = disp_v_lines > 0 ? static_cast<float>(disp_v_lines) : active_v;
    return (4.0F / 3.0F) * (h / active_h) * (active_v / v);
}

PsxRasterizer::PsxRasterizer() : m_vram(psx::kCanonicalVramWidth * psx::kCanonicalVramHeight, 0U) {}

void PsxRasterizer::Reset()
{
    SetTexpageMode({});
    SetTextureWindow(0U, 0U, 0U, 0U);
    SetMask(0, 0);
}

void PsxRasterizer::HardReset()
{
    Reset();
    m_frame = {};
    std::fill(m_vram.begin(), m_vram.end(), psx_raster_detail::Pixel{0U});
    SetOffset(0, 0);
    SetAreaStart(0, 0);
    SetAreaEnd(psx_raster_detail::kWidth - 1, psx_raster_detail::kHeight - 1);
    m_horizontal = 256;
    m_vertical = 240;
    m_pal = false;
}

void PsxRasterizer::SetDisplayMode(const psx::VideoDisplayMode& mode)
{
    const auto [w, h] = DecodeDisplayResolution(mode);
    m_frame.display_w = w;
    m_frame.display_h = h;
    m_frame.color_24bit = mode.rgb24 != 0U;
    m_pal = mode.pal != 0U;
}

void PsxRasterizer::SetTexpageMode(const psx::VideoTexpageMode& mode)
{
    m_page = static_cast<int>(PackTpageMode(mode));
    m_flip_x = mode.tex_flip_x != 0U;
    m_flip_y = mode.tex_flip_y != 0U;
    m_dither = mode.dither != 0U;
}

void PsxRasterizer::SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                                     unsigned int off_y)
{
    const std::uint32_t twin = PackTextureWindow(mask_x, mask_y, off_x, off_y);
    m_keep_u = static_cast<int>(twin & 0xFFU);
    m_keep_v = static_cast<int>((twin >> 8U) & 0xFFU);
    m_set_u = static_cast<int>((twin >> 16U) & 0xFFU);
    m_set_v = static_cast<int>((twin >> 24U) & 0xFFU);
}

void PsxRasterizer::ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                               std::uint8_t b)
{
    using namespace psx_raster_detail;
    if (rect.w <= 0 || rect.h <= 0)
    {
        return;
    }
    const Pixel color = PackRgb5(r >> 3, g >> 3, b >> 3, 0);
    const int rx = rect.x & kXMask;
    for (int y = 0; y < rect.h; ++y)
    {
        Pixel* row = RowPtr(m_vram.data(), rect.y + y);
        if (rx + rect.w <= kWidth)
        {
            std::fill_n(row + rx, rect.w, color);
        }
        else
        {
            for (int x = 0; x < rect.w; ++x)
            {
                row[(rx + x) & kXMask] = color;
            }
        }
    }
}

void PsxRasterizer::LoadImage(const psx::VideoRect& rect, const std::uint32_t* pixels)
{
    using namespace psx_raster_detail;
    TransferVramRows(
        m_vram.data(), rect, reinterpret_cast<const std::uint8_t*>(pixels),
        m_check_mask == 0 && m_set_mask == 0,
        [](Pixel* dst, const std::uint8_t* src, std::size_t n) noexcept
        { std::memcpy(dst, src, n); },
        [&](Pixel& dst, const std::uint8_t* src) noexcept
        {
            if ((dst & m_check_mask) == 0)
            {
                dst = static_cast<Pixel>(core::ReadLe16(src) | m_set_mask);
            }
        });
}

void PsxRasterizer::StoreImage(const psx::VideoRect& rect, std::uint32_t* pixels)
{
    using namespace psx_raster_detail;
    TransferVramRows(
        m_vram.data(), rect, reinterpret_cast<std::uint8_t*>(pixels), true,
        [](const Pixel* src, std::uint8_t* dst, std::size_t n) noexcept
        { std::memcpy(dst, src, n); },
        [](Pixel src, std::uint8_t* dst) noexcept { core::WriteLe16(dst, src); });
}

void PsxRasterizer::MoveImage(const psx::VideoRect& rect, unsigned int dst_x, unsigned int dst_y)
{
    using namespace psx_raster_detail;
    const int width = std::min<int>(rect.w, kWidth);
    const int height = std::min<int>(rect.h, kHeight);
    if (width <= 0 || height <= 0)
    {
        return;
    }
    const int sx = rect.x & kXMask;
    const int sy = rect.y & kYMask;
    const int dx = static_cast<int>(dst_x & static_cast<unsigned int>(kXMask));
    const int dy = static_cast<int>(dst_y & static_cast<unsigned int>(kYMask));
    const int delta_y = (dy - sy) & kYMask;
    const bool bidirectional_wrap = delta_y > 0 && delta_y < height && height + delta_y > kHeight;
    const bool reverse_y = delta_y > 0 && delta_y < height && !bidirectional_wrap;
    const bool fast =
        m_check_mask == 0 && m_set_mask == 0 && sx + width <= kWidth && dx + width <= kWidth;
    if (bidirectional_wrap)
    {
        std::vector<Pixel> snapshot(static_cast<std::size_t>(width) *
                                    static_cast<std::size_t>(height));
        for (int j = 0; j < height; ++j)
        {
            const Pixel* src_row = RowPtr(m_vram.data(), sy + j);
            Pixel* snap_row =
                snapshot.data() + (static_cast<std::size_t>(j) * static_cast<std::size_t>(width));
            for (int i = 0; i < width; ++i)
            {
                snap_row[i] = src_row[(sx + i) & kXMask];
            }
        }
        for (int j = 0; j < height; ++j)
        {
            const Pixel* snap_row =
                snapshot.data() + (static_cast<std::size_t>(j) * static_cast<std::size_t>(width));
            Pixel* dst_row = RowPtr(m_vram.data(), dy + j);
            for (int i = 0; i < width; ++i)
            {
                Pixel& dst = dst_row[(dx + i) & kXMask];
                if ((dst & m_check_mask) == 0)
                {
                    dst = static_cast<Pixel>(snap_row[i] | m_set_mask);
                }
            }
        }
        return;
    }
    std::array<Pixel, static_cast<std::size_t>(kWidth)> scratch{};
    for (int j = 0; j < height; ++j)
    {
        const int r = reverse_y ? (height - 1 - j) : j;
        const Pixel* src_row = RowPtr(m_vram.data(), sy + r);
        Pixel* dst_row = RowPtr(m_vram.data(), dy + r);
        if (fast)
        {
            std::memmove(dst_row + dx, src_row + sx,
                         static_cast<std::size_t>(width) * sizeof(Pixel));
            continue;
        }
        for (int i = 0; i < width; ++i)
        {
            scratch[static_cast<std::size_t>(i)] = src_row[(sx + i) & kXMask];
        }
        for (int i = 0; i < width; ++i)
        {
            Pixel& dst = dst_row[(dx + i) & kXMask];
            if ((dst & m_check_mask) == 0)
            {
                dst = static_cast<Pixel>(scratch[static_cast<std::size_t>(i)] | m_set_mask);
            }
        }
    }
}

int PsxRasterizer::PushPrim(const std::uint32_t* packets, int max_len)
{
    using namespace psx_raster_detail;
    if (packets == nullptr || max_len <= 0)
    {
        return 0;
    }
    const std::uint32_t code = packets[0] >> 24U;
    const bool is_line = (code & 0x60U) == 0x40U;
    const bool is_rect = (code & 0x60U) == 0x60U;
    const bool shaded = !is_rect && ((code & 16U) != 0U);
    const bool textured = !is_line && ((code & 4U) != 0U);
    const bool raw = textured && ((code & 1U) != 0U);
    const unsigned int line_count = ((code >> 2U) & 3U) + 1U;
    const unsigned int vertices =
        is_rect ? 1U : (is_line ? std::max(2U, line_count) : (((code & 8U) != 0U) ? 4U : 3U));
    const unsigned int words =
        1U + vertices + (textured ? vertices : 0U) + (shaded ? (vertices - 1U) : 0U);
    if (std::cmp_greater(words, max_len))
    {
        return max_len;
    }

    Paint paint{textured,
                raw,
                (code & 2U) != 0U,
                m_dither && !is_rect && !raw && (is_line || textured || shaded),
                shaded,
                0};
    std::array<Vertex, 4> v{};
    std::uint32_t rgb = packets[0];
    int at = 1;
    for (unsigned int i = 0U; i < vertices; ++i)
    {
        if (i != 0U && shaded)
        {
            rgb = packets[at++];
        }
        const std::uint32_t xy = packets[at++];
        const std::uint32_t uv = textured ? packets[at++] : 0U;
        if (textured && i == 0U)
        {
            paint.clut = static_cast<int>(uv >> 16U);
        }
        if (textured && i == 1U)
        {
            m_page = static_cast<int>((uv >> 16U) & 511U);
        }
        v[i] = {core::SignExtend<11U>(xy) + m_offset_x,
                core::SignExtend<11U>(xy >> 16U) + m_offset_y,
                {static_cast<int>(rgb & 255U), static_cast<int>((rgb >> 8U) & 255U),
                 static_cast<int>((rgb >> 16U) & 255U), static_cast<int>(uv & 255U),
                 static_cast<int>((uv >> 8U) & 255U)}};
    }

    const RasterState st{m_vram.data(),
                         RowPtr(m_vram.data(), paint.clut >> 6),
                         (paint.clut & 63) * 16,
                         (m_page & 15) * 64,
                         (m_page & 16) != 0 ? 256 : 0,
                         m_keep_u,
                         m_keep_v,
                         m_set_u,
                         m_set_v,
                         m_set_mask,
                         m_check_mask,
                         (m_page >> 5) & 3,
                         std::min((m_page >> 7) & 3, 2),
                         m_left,
                         m_top,
                         m_right,
                         m_bottom,
                         m_flip_x,
                         m_flip_y};

    if (is_rect)
    {
        constexpr std::array<int, 4> kSizes = {0, 1, 8, 16};
        const int size = kSizes[(code >> 3U) & 3U];
        if (size == 0 && at == max_len)
        {
            return max_len;
        }
        const std::uint32_t wh = size != 0 ? 0U : packets[at++];
        DrawRect(st, v[0], size != 0 ? size : static_cast<int>(wh & 1023U),
                 size != 0 ? size : static_cast<int>((wh >> 16U) & 511U), paint);
    }
    else if (is_line)
    {
        for (unsigned int i = 1U; i < vertices; ++i)
        {
            DrawLine(st, v[i - 1U], v[i], paint);
        }
        if (line_count > 1U && at < max_len)
        {
            ++at;
        }
    }
    else
    {
        DrawTriangle(st, v[0], v[1], v[2], paint);
        if (vertices == 4U)
        {
            DrawTriangle(st, v[1], v[2], v[3], paint);
        }
    }
    return at;
}

void PsxRasterizer::ScanoutXrgb8888(std::uint32_t* dst, int pitch_bytes) const noexcept
{
    using namespace psx_raster_detail;
    if (dst == nullptr || pitch_bytes <= 0 || m_frame.display_w <= 0 || m_frame.display_h <= 0)
    {
        return;
    }
    const int dx = m_frame.display_x & kXMask;
    auto* out_bytes = reinterpret_cast<std::uint8_t*>(dst);
    for (int y = 0; y < m_frame.display_h; ++y)
    {
        auto* row = reinterpret_cast<std::uint32_t*>(
            out_bytes + (static_cast<std::ptrdiff_t>(y) * pitch_bytes));
        const Pixel* src_row = RowPtr(m_vram.data(), m_frame.display_y + y);
        if (m_frame.color_24bit)
        {
            const auto byte = [&](int pos) noexcept -> std::uint32_t
            {
                return (static_cast<std::uint32_t>(src_row[(dx + (pos / 2)) & kXMask]) >>
                        static_cast<unsigned int>((pos & 1) * 8)) &
                       255U;
            };
            for (int x = 0; x < m_frame.display_w; ++x)
            {
                const int p = x * 3;
                row[x] = (byte(p) << 16U) | (byte(p + 1) << 8U) | byte(p + 2);
            }
        }
        else
        {
            for (int x = 0; x < m_frame.display_w; ++x)
            {
                const std::uint32_t w = src_row[(dx + x) & kXMask];
                const std::uint32_t rgb =
                    ((w & 31U) << 19U) | ((w & 992U) << 6U) | ((w & 31744U) >> 7U);
                row[x] = rgb | ((rgb >> 5U) & 0x070707U);
            }
        }
    }
}

}
