// SPDX-License-Identifier: MIT
// Integer rasterization adapted from bof3-player, psx-machine/src/gpu/raster.rs.
// Copyright (c) 2026 Raúl Correia and BOF3 contributors. See NOTICE.

#include "platform/video/psx_raster.h"

#include "base/bits.h"
#include "base/endian.h"

#include "platform/video/video.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace host
{
namespace
{

constexpr int kWidth = 1024;
constexpr int kHeight = 512;
constexpr int kXMask = kWidth - 1;
constexpr int kYMask = kHeight - 1;
constexpr int kMaskBit = 0x8000;
constexpr int kFracBits = 12;
constexpr int kOne = 1 << kFracBits;
constexpr int kChannelBits = 5;
constexpr int kBlueShift = 2 * kChannelBits;
constexpr int kChannelMax = (1 << kChannelBits) - 1;
constexpr int kColorMax = 255;
constexpr int kColorDropBits = 3;
constexpr int kModulateShift = 4;
constexpr int kDitherMask = 3;
constexpr int kDither[4][4] = {
    {-4, 0, -3, 1},
    {2, -2, 3, -1},
    {-3, 1, -4, 0},
    {3, -1, 2, -2},
};
constexpr int kPageDepthShift = 7;
constexpr int kPageSemiShift = 5;
constexpr int kRasterTwoBitMask = 3;
constexpr int kPageXMask = 15;
constexpr int kPageXStep = 64;
constexpr int kPageYBit = 16;
constexpr int kPageYStep = 256;
constexpr int kClutXMask = 63;
constexpr int kClutXStep = 16;
constexpr int kRasterClutYShift = 6;
constexpr int kDepth4 = 0;
constexpr int kDepth8 = 1;
constexpr int kDepth16 = 2;
constexpr int kNibbleMask = 15;
constexpr int kNeutralTint = 128;

constexpr float kAspectFourThirds = 4.0F / 3.0F;
constexpr float kBaseHorizRange = 256.0F;
constexpr float kNtscActiveHorizRange = 280.0F;
constexpr float kPalActiveHorizRange = 276.66F;
constexpr float kNtscVisibleLines = 240.0F;
constexpr float kPalVisibleLines = 288.0F;

using Pixel = std::uint16_t;

struct Plane
{
    std::int64_t base = 0;
    std::int64_t dx = 0;
    std::int64_t dy = 0;
};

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

    void Clip(int& left, int& right) const noexcept
    {
        if (dy < 0)
        {
            left = std::max(left, -q);
        }
        else if (dy > 0)
        {
            right = std::min(right, q);
        }
        else if (rest < 0)
        {
            right = left - 1;
        }
    }

    void Step() noexcept
    {
        if (dy != 0)
        {
            q += step_q;
            r += step_r;
            if (r >= abs_dy)
            {
                r -= abs_dy;
                ++q;
            }
        }
        else
        {
            rest += dx;
        }
    }
};

constexpr int FloorDiv(int numerator, int denominator) noexcept
{
    return (numerator / denominator) - (numerator % denominator < 0 ? 1 : 0);
}

constexpr std::size_t VramAddress(int x, int y) noexcept
{
    return (static_cast<std::size_t>(y & kYMask) * static_cast<std::size_t>(kWidth)) +
           static_cast<std::size_t>(x & kXMask);
}

constexpr int ClampTo5(int value) noexcept
{
    return std::clamp(value, 0, kColorMax) >> kColorDropBits;
}

constexpr Pixel PackRgb5(int r5, int g5, int b5, int mask_bits) noexcept
{
    return static_cast<Pixel>(mask_bits | r5 | (g5 << kChannelBits) | (b5 << kBlueShift));
}

constexpr int BlendChannel(int mode, int back, int front) noexcept
{
    switch (mode)
    {
    case 0:
        return (back + front) >> 1;
    case 1:
        return std::min(kChannelMax, back + front);
    case 2:
        return std::max(0, back - front);
    default:
        return std::min(kChannelMax, back + (front >> 2));
    }
}

constexpr Pixel BlendRgb(int mode, Pixel dest, int r5, int g5, int b5, int mask_bits) noexcept
{
    const int br = dest & kChannelMax;
    const int bg = (dest >> kChannelBits) & kChannelMax;
    const int bb = (dest >> kBlueShift) & kChannelMax;
    return PackRgb5(BlendChannel(mode, br, r5), BlendChannel(mode, bg, g5),
                    BlendChannel(mode, bb, b5), mask_bits);
}

constexpr std::uint32_t ExpandRgb5551(Pixel p) noexcept
{
    const std::uint32_t w = p;
    const std::uint32_t rgb = ((w & 31U) << 19U) | ((w & 992U) << 6U) | ((w & 31744U) >> 7U);
    return rgb | ((rgb >> 5U) & 0x070707U);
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

PresentRect FitRectToWindow(float aspect, int win_w, int win_h) noexcept
{
    if (aspect <= 0.0F || win_w <= 0 || win_h <= 0)
    {
        return {0, 0, win_w, win_h};
    }
    const float win_aspect = static_cast<float>(win_w) / static_cast<float>(win_h);
    PresentRect r{};
    if (win_aspect > aspect)
    {
        r.h = win_h;
        r.w = core::RoundAwayFromZero(static_cast<float>(win_h) * aspect);
    }
    else
    {
        r.w = win_w;
        r.h = core::RoundAwayFromZero(static_cast<float>(win_w) / aspect);
    }
    r.x = (win_w - r.w) / 2;
    r.y = (win_h - r.h) / 2;
    return r;
}

template <typename VertexT>
Plane AttributePlane(const VertexT& a, const VertexT& b, const VertexT& c, int area,
                     std::size_t index) noexcept
{
    const auto u = static_cast<std::int64_t>(b.attributes[index] - a.attributes[index]) * kOne;
    const auto v = static_cast<std::int64_t>(c.attributes[index] - a.attributes[index]) * kOne;
    const auto dx = ((u * (c.y - a.y)) - (v * (b.y - a.y))) / area;
    const auto dy = ((v * (b.x - a.x)) - (u * (c.x - a.x))) / area;
    const auto base = (static_cast<std::int64_t>(a.attributes[index]) * kOne) + (kOne / 2) -
                      (a.x * dx) - (a.y * dy);
    return {base, dx, dy};
}

template <typename VertexT>
EdgeStepper MakeEdgeStepper(const VertexT& a, const VertexT& b, int y0) noexcept
{
    EdgeStepper e{};
    e.dx = b.x - a.x;
    e.dy = b.y - a.y;
    const int threshold = (e.dy < 0 || (e.dy == 0 && e.dx > 0)) ? 0 : 1;
    e.rest = (e.dx * (y0 - a.y)) + (e.dy * a.x) - threshold;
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

template <typename StateT>
Pixel SampleTexelRow(const StateT& st, const Pixel* tex_row, int u_raw) noexcept
{
    const int u = (u_raw & st.keep_u) | st.set_u;
    if (st.depth == kDepth4)
    {
        const int packed = tex_row[(st.page_x + (u >> 2)) & kXMask];
        const int index = (packed >> ((u & 3) << 2)) & kNibbleMask;
        return st.clut_row[(st.clut_x + index) & kXMask];
    }
    if (st.depth == kDepth8)
    {
        const int packed = tex_row[(st.page_x + (u >> 1)) & kXMask];
        const int index = (packed >> ((u & 1) << 3)) & kColorMax;
        return st.clut_row[(st.clut_x + index) & kXMask];
    }
    return tex_row[(st.page_x + u) & kXMask];
}

template <typename PaintT, typename StateT>
void ShadeTexel(Pixel& dest, Pixel texel, int r, int g, int b, int dither, const PaintT& paint,
                const StateT& st) noexcept
{
    const int mask_bits = st.set_mask | (texel & kMaskBit);
    if (paint.raw)
    {
        if (paint.semi && (texel & kMaskBit) != 0)
        {
            dest = BlendRgb(st.blend_mode, dest, texel & kChannelMax,
                            (texel >> kChannelBits) & kChannelMax,
                            (texel >> kBlueShift) & kChannelMax, mask_bits);
        }
        else
        {
            dest = static_cast<Pixel>(texel | st.set_mask);
        }
        return;
    }
    const int sr = texel & kChannelMax;
    const int sg = (texel >> kChannelBits) & kChannelMax;
    const int sb = (texel >> kBlueShift) & kChannelMax;
    const int d = paint.dither ? dither : 0;
    const int r5 = ClampTo5(((sr * r) >> kModulateShift) + d);
    const int g5 = ClampTo5(((sg * g) >> kModulateShift) + d);
    const int b5 = ClampTo5(((sb * b) >> kModulateShift) + d);
    if (paint.semi && (texel & kMaskBit) != 0)
    {
        dest = BlendRgb(st.blend_mode, dest, r5, g5, b5, mask_bits);
        return;
    }
    dest = PackRgb5(r5, g5, b5, mask_bits);
}

}

PresentLayout ComputePresentLayout(int win_w, int win_h, PresentRect full_src,
                                   float display_aspect) noexcept
{
    return {full_src, FitRectToWindow(display_aspect, win_w, win_h)};
}

float ConsoleDisplayAspect(int disp_horiz, int disp_v_lines, bool is_pal) noexcept
{
    const float active_h = is_pal ? kPalActiveHorizRange : kNtscActiveHorizRange;
    const float active_v = is_pal ? kPalVisibleLines : kNtscVisibleLines;
    const float h = disp_horiz > 0 ? static_cast<float>(disp_horiz) : kBaseHorizRange;
    const float v = disp_v_lines > 0 ? static_cast<float>(disp_v_lines) : active_v;
    return kAspectFourThirds * (h / active_h) * (active_v / v);
}

PsxRasterizer::PsxRasterizer()
    : m_vram(static_cast<std::size_t>(kWidth) * static_cast<std::size_t>(kHeight), 0U)
{
}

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
    std::fill(m_vram.begin(), m_vram.end(), static_cast<Pixel>(0U));
    SetOffset(0, 0);
    SetAreaStart(0, 0);
    SetAreaEnd(kWidth - 1, kHeight - 1);
    m_horizontal = 256;
    m_vertical = 240;
    m_pal = false;
}

void PsxRasterizer::DisplayArea(unsigned int x, unsigned int y)
{
    m_frame.display_x = static_cast<int>(x & static_cast<unsigned int>(kXMask));
    m_frame.display_y = static_cast<int>(y & static_cast<unsigned int>(kYMask));
}

void PsxRasterizer::DisplayHorizontalRange(unsigned int start, unsigned int end)
{
    m_horizontal = end > start ? static_cast<int>((end - start) / 10U) : 256;
}

void PsxRasterizer::DisplayVerticalRange(unsigned int start, unsigned int end)
{
    m_vertical = end > start ? static_cast<int>(end - start) : 240;
}

void PsxRasterizer::SetDisplayMode(const psx::VideoDisplayMode& mode)
{
    constexpr std::array<int, 4> kWidths = {256, 320, 512, 640};
    m_frame.display_w =
        mode.horizontal_resolution_384 != 0U ? 384 : kWidths[mode.horizontal_resolution & 3U];
    m_frame.display_h = mode.vertical_resolution != 0U ? 480 : 240;
    m_frame.color_24bit = mode.rgb24 != 0U;
    m_pal = mode.pal != 0U;
}

void PsxRasterizer::SetTexpageMode(const psx::VideoTexpageMode& mode)
{
    m_page = static_cast<int>((mode.tex_x & 0xFU) | ((mode.tex_y & 1U) << 4U) |
                              ((mode.semi_transparency & 3U) << 5U) | ((mode.bpp & 3U) << 7U));
    m_flip_x = mode.tex_flip_x != 0U;
    m_flip_y = mode.tex_flip_y != 0U;
    m_dither = mode.dither != 0U;
}

void PsxRasterizer::SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                                     unsigned int off_y)
{
    m_keep_u = static_cast<int>(255U & ~(mask_x << 3U));
    m_keep_v = static_cast<int>(255U & ~(mask_y << 3U));
    m_set_u = static_cast<int>((off_x & mask_x & 31U) << 3U);
    m_set_v = static_cast<int>((off_y & mask_y & 31U) << 3U);
}

void PsxRasterizer::SetAreaStart(int x, int y)
{
    m_left = std::max(0, x);
    m_top = std::max(0, y);
}

void PsxRasterizer::SetAreaEnd(int x, int y)
{
    m_right = std::min(kWidth - 1, x);
    m_bottom = std::min(kHeight - 1, y);
}

void PsxRasterizer::SetOffset(int x, int y)
{
    m_offset_x = core::SignExtend<11U>(static_cast<std::uint32_t>(x));
    m_offset_y = core::SignExtend<11U>(static_cast<std::uint32_t>(y));
}

void PsxRasterizer::SetMask(int set_mask, int check_mask)
{
    m_set_mask = set_mask != 0 ? kMaskBit : 0;
    m_check_mask = check_mask != 0 ? kMaskBit : 0;
}

void PsxRasterizer::WritePixel(int x, int y, Pixel value) noexcept
{
    Pixel& p = m_vram[VramAddress(x, y)];
    if ((p & m_check_mask) == 0)
    {
        p = static_cast<Pixel>(value | m_set_mask);
    }
}

PsxRasterizer::RasterState PsxRasterizer::MakeRasterState(int clut) const noexcept
{
    const int clut_x = (clut & kClutXMask) * kClutXStep;
    const int clut_y = (clut >> kRasterClutYShift) & kYMask;
    return {
        .vram = m_vram.data(),
        .clut_row = m_vram.data() + (static_cast<std::size_t>(clut_y) * kWidth),
        .clut_x = clut_x,
        .page_x = (m_page & kPageXMask) * kPageXStep,
        .page_y = (m_page & kPageYBit) != 0 ? kPageYStep : 0,
        .keep_u = m_keep_u,
        .keep_v = m_keep_v,
        .set_u = m_set_u,
        .set_v = m_set_v,
        .set_mask = m_set_mask,
        .check_mask = m_check_mask,
        .blend_mode = (m_page >> kPageSemiShift) & kRasterTwoBitMask,
        .depth = std::min((m_page >> kPageDepthShift) & kRasterTwoBitMask, kDepth16),
    };
}

void PsxRasterizer::ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                               std::uint8_t b)
{
    if (rect.w <= 0 || rect.h <= 0)
    {
        return;
    }
    const Pixel color =
        static_cast<Pixel>((r >> kColorDropBits) | ((g >> kColorDropBits) << kChannelBits) |
                           ((b >> kColorDropBits) << kBlueShift));
    const int rx = rect.x & kXMask;
    if (rx + rect.w <= kWidth)
    {
        for (int y = 0; y < rect.h; ++y)
        {
            Pixel* row = m_vram.data() + (static_cast<std::size_t>((rect.y + y) & kYMask) * kWidth);
            std::fill_n(row + rx, rect.w, color);
        }
        return;
    }
    for (int y = 0; y < rect.h; ++y)
    {
        for (int x = 0; x < rect.w; ++x)
        {
            m_vram[VramAddress(rect.x + x, rect.y + y)] = color;
        }
    }
}

void PsxRasterizer::LoadImage(const psx::VideoRect& rect, const std::uint32_t* pixels)
{
    if (pixels == nullptr || rect.w <= 0 || rect.h <= 0)
    {
        return;
    }
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(pixels);
    const int rx = rect.x & kXMask;
    if constexpr (std::endian::native == std::endian::little)
    {
        if (m_check_mask == 0 && m_set_mask == 0 && rx + rect.w <= kWidth)
        {
            const std::size_t row_bytes = static_cast<std::size_t>(rect.w) * sizeof(Pixel);
            for (int y = 0; y < rect.h; ++y, bytes += row_bytes)
            {
                Pixel* row =
                    m_vram.data() + (static_cast<std::size_t>((rect.y + y) & kYMask) * kWidth);
                std::memcpy(row + rx, bytes, row_bytes);
            }
            return;
        }
    }
    for (int y = 0; y < rect.h; ++y)
    {
        for (int x = 0; x < rect.w; ++x, bytes += sizeof(Pixel))
        {
            WritePixel(rect.x + x, rect.y + y, core::ReadLe16(bytes));
        }
    }
}

void PsxRasterizer::StoreImage(const psx::VideoRect& rect, std::uint32_t* pixels)
{
    if (pixels == nullptr || rect.w <= 0 || rect.h <= 0)
    {
        return;
    }
    auto* bytes = reinterpret_cast<std::uint8_t*>(pixels);
    const int rx = rect.x & kXMask;
    if constexpr (std::endian::native == std::endian::little)
    {
        if (rx + rect.w <= kWidth)
        {
            const std::size_t row_bytes = static_cast<std::size_t>(rect.w) * sizeof(Pixel);
            for (int y = 0; y < rect.h; ++y, bytes += row_bytes)
            {
                const Pixel* row =
                    m_vram.data() + (static_cast<std::size_t>((rect.y + y) & kYMask) * kWidth);
                std::memcpy(bytes, row + rx, row_bytes);
            }
            return;
        }
    }
    for (int y = 0; y < rect.h; ++y)
    {
        for (int x = 0; x < rect.w; ++x, bytes += sizeof(Pixel))
        {
            core::WriteLe16(bytes, m_vram[VramAddress(rect.x + x, rect.y + y)]);
        }
    }
}

void PsxRasterizer::MoveImage(const psx::VideoRect& rect, unsigned int dst_x, unsigned int dst_y)
{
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
    const bool reverse_y =
        dy > sy && dy < sy + height && sy + height <= kHeight && dy + height <= kHeight;
    if (m_check_mask == 0 && m_set_mask == 0 && sx + width <= kWidth && dx + width <= kWidth)
    {
        const std::size_t row_bytes = static_cast<std::size_t>(width) * sizeof(Pixel);
        for (int j = 0; j < height; ++j)
        {
            const int row = reverse_y ? (height - 1 - j) : j;
            const Pixel* src_row =
                m_vram.data() + (static_cast<std::size_t>((sy + row) & kYMask) * kWidth) + sx;
            Pixel* dst_row =
                m_vram.data() + (static_cast<std::size_t>((dy + row) & kYMask) * kWidth) + dx;
            std::memmove(dst_row, src_row, row_bytes);
        }
        return;
    }
    std::array<Pixel, kWidth> scratch{};
    for (int j = 0; j < height; ++j)
    {
        const int row = reverse_y ? (height - 1 - j) : j;
        for (int i = 0; i < width; ++i)
        {
            scratch[static_cast<std::size_t>(i)] = m_vram[VramAddress(sx + i, sy + row)];
        }
        for (int i = 0; i < width; ++i)
        {
            WritePixel(dx + i, dy + row, scratch[static_cast<std::size_t>(i)]);
        }
    }
}

void PsxRasterizer::PlotLinePixel(int x, int y, const Attributes& attr, const Paint& paint,
                                  const RasterState& st) noexcept
{
    Pixel& dest = m_vram[VramAddress(x, y)];
    if ((dest & st.check_mask) != 0)
    {
        return;
    }
    const int d = paint.dither ? kDither[y & kDitherMask][x & kDitherMask] : 0;
    const int r5 = ClampTo5(attr[0] + d);
    const int g5 = ClampTo5(attr[1] + d);
    const int b5 = ClampTo5(attr[2] + d);
    dest = paint.semi ? BlendRgb(st.blend_mode, dest, r5, g5, b5, st.set_mask)
                      : PackRgb5(r5, g5, b5, st.set_mask);
}

void PsxRasterizer::DrawRect(Vertex a, int w, int h, const Paint& paint) noexcept
{
    const int y0 = std::max(a.y, m_top);
    const int y1 = std::min(m_bottom, a.y + h - 1);
    const int x0 = std::max(a.x, m_left);
    const int x1 = std::min(m_right, a.x + w - 1);
    if (y0 > y1 || x0 > x1)
    {
        return;
    }
    const RasterState st = MakeRasterState(paint.clut);
    const int cr = a.attributes[0];
    const int cg = a.attributes[1];
    const int cb = a.attributes[2];
    if (!paint.textured)
    {
        const int r5 = ClampTo5(cr);
        const int g5 = ClampTo5(cg);
        const int b5 = ClampTo5(cb);
        if (!paint.semi)
        {
            const Pixel solid = PackRgb5(r5, g5, b5, st.set_mask);
            for (int y = y0; y <= y1; ++y)
            {
                WriteSolidSpan(m_vram.data() + (static_cast<std::size_t>(y) * kWidth), x0, x1,
                               solid, st.check_mask);
            }
            return;
        }
        for (int y = y0; y <= y1; ++y)
        {
            Pixel* dst_row = m_vram.data() + (static_cast<std::size_t>(y) * kWidth);
            for (int x = x0; x <= x1; ++x)
            {
                if (st.check_mask == 0 || (dst_row[x] & st.check_mask) == 0)
                {
                    dst_row[x] = BlendRgb(st.blend_mode, dst_row[x], r5, g5, b5, st.set_mask);
                }
            }
        }
        return;
    }
    Paint eff = paint;
    eff.raw = paint.raw || (cr == kNeutralTint && cg == kNeutralTint && cb == kNeutralTint);
    const int du = m_flip_x ? -1 : 1;
    const int u0 = a.attributes[3] + (m_flip_x ? (1 + a.x - x0) : (x0 - a.x));
    for (int y = y0; y <= y1; ++y)
    {
        const int v_raw = a.attributes[4] + (m_flip_y ? (a.y - y) : (y - a.y));
        const int v = (v_raw & st.keep_v) | st.set_v;
        const Pixel* tex_row =
            m_vram.data() + (static_cast<std::size_t>((st.page_y + v) & kYMask) * kWidth);
        Pixel* dst_row = m_vram.data() + (static_cast<std::size_t>(y) * kWidth);
        int u = u0;
        for (int x = x0; x <= x1; ++x, u += du)
        {
            Pixel& dest = dst_row[x];
            if (st.check_mask != 0 && (dest & st.check_mask) != 0)
            {
                continue;
            }
            const Pixel texel = SampleTexelRow(st, tex_row, u);
            if (texel != 0U)
            {
                ShadeTexel(dest, texel, cr, cg, cb, 0, eff, st);
            }
        }
    }
}

void PsxRasterizer::DrawTriangle(Vertex a, Vertex b, Vertex c, const Paint& paint) noexcept
{
    const int left = std::min({a.x, b.x, c.x});
    const int right = std::max({a.x, b.x, c.x});
    const int top = std::min({a.y, b.y, c.y});
    const int bottom = std::max({a.y, b.y, c.y});
    if (right - left >= kWidth || bottom - top >= kHeight)
    {
        return;
    }
    const int y0 = std::max(top, m_top);
    const int y1 = std::min(bottom, m_bottom);
    const int min_x = std::max(left, m_left);
    const int max_x = std::min(right, m_right);
    if (y0 > y1 || min_x > max_x)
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

    const RasterState st = MakeRasterState(paint.clut);
    Paint eff = paint;
    if (paint.textured && !paint.raw && !paint.shaded && !paint.dither &&
        a.attributes[0] == kNeutralTint && a.attributes[1] == kNeutralTint &&
        a.attributes[2] == kNeutralTint)
    {
        eff.raw = true;
    }

    const Plane u_plane = paint.textured ? AttributePlane(a, b, c, area, 3U) : Plane{};
    const Plane v_plane = paint.textured ? AttributePlane(a, b, c, area, 4U) : Plane{};
    const Plane r_plane = paint.shaded ? AttributePlane(a, b, c, area, 0U) : Plane{};
    const Plane g_plane = paint.shaded ? AttributePlane(a, b, c, area, 1U) : Plane{};
    const Plane b_plane = paint.shaded ? AttributePlane(a, b, c, area, 2U) : Plane{};
    const Pixel flat_solid = (!paint.textured && !paint.semi && !paint.dither && !paint.shaded)
                                 ? PackRgb5(ClampTo5(a.attributes[0]), ClampTo5(a.attributes[1]),
                                            ClampTo5(a.attributes[2]), st.set_mask)
                                 : static_cast<Pixel>(0U);

    EdgeStepper e0 = MakeEdgeStepper(a, b, y0);
    EdgeStepper e1 = MakeEdgeStepper(b, c, y0);
    EdgeStepper e2 = MakeEdgeStepper(c, a, y0);
    for (int y = y0; y <= y1; ++y)
    {
        int start = min_x;
        int end = max_x;
        e0.Clip(start, end);
        e1.Clip(start, end);
        e2.Clip(start, end);
        if (start <= end)
        {
            Pixel* dst_row = m_vram.data() + (static_cast<std::size_t>(y) * kWidth);
            const int* dither_row = kDither[y & kDitherMask];
            if (!paint.textured && !paint.semi && !paint.dither && !paint.shaded)
            {
                WriteSolidSpan(dst_row, start, end, flat_solid, st.check_mask);
            }
            else
            {
                std::int64_t r_cur = paint.shaded
                                         ? (r_plane.base + (r_plane.dx * start) + (r_plane.dy * y))
                                         : a.attributes[0];
                std::int64_t g_cur = paint.shaded
                                         ? (g_plane.base + (g_plane.dx * start) + (g_plane.dy * y))
                                         : a.attributes[1];
                std::int64_t b_cur = paint.shaded
                                         ? (b_plane.base + (b_plane.dx * start) + (b_plane.dy * y))
                                         : a.attributes[2];
                std::int64_t u_cur =
                    paint.textured ? (u_plane.base + (u_plane.dx * start) + (u_plane.dy * y)) : 0;
                std::int64_t v_cur =
                    paint.textured ? (v_plane.base + (v_plane.dx * start) + (v_plane.dy * y)) : 0;
                for (int x = start; x <= end; ++x)
                {
                    Pixel& dest = dst_row[x];
                    if (st.check_mask == 0 || (dest & st.check_mask) == 0)
                    {
                        const int cr =
                            paint.shaded ? static_cast<int>(r_cur >> kFracBits) : a.attributes[0];
                        const int cg =
                            paint.shaded ? static_cast<int>(g_cur >> kFracBits) : a.attributes[1];
                        const int cb =
                            paint.shaded ? static_cast<int>(b_cur >> kFracBits) : a.attributes[2];
                        const int d = eff.dither ? dither_row[x & kDitherMask] : 0;
                        if (paint.textured)
                        {
                            const int v =
                                (static_cast<int>(v_cur >> kFracBits) & st.keep_v) | st.set_v;
                            const Pixel* tex_row =
                                st.vram +
                                (static_cast<std::size_t>((st.page_y + v) & kYMask) * kWidth);
                            const Pixel texel =
                                SampleTexelRow(st, tex_row, static_cast<int>(u_cur >> kFracBits));
                            if (texel != 0U)
                            {
                                ShadeTexel(dest, texel, cr, cg, cb, d, eff, st);
                            }
                        }
                        else
                        {
                            const int r5 = ClampTo5(cr + d);
                            const int g5 = ClampTo5(cg + d);
                            const int b5 = ClampTo5(cb + d);
                            dest = paint.semi
                                       ? BlendRgb(st.blend_mode, dest, r5, g5, b5, st.set_mask)
                                       : PackRgb5(r5, g5, b5, st.set_mask);
                        }
                    }
                    if (paint.shaded)
                    {
                        r_cur += r_plane.dx;
                        g_cur += g_plane.dx;
                        b_cur += b_plane.dx;
                    }
                    if (paint.textured)
                    {
                        u_cur += u_plane.dx;
                        v_cur += v_plane.dx;
                    }
                }
            }
        }
        e0.Step();
        e1.Step();
        e2.Step();
    }
}

void PsxRasterizer::DrawLine(Vertex a, Vertex b, const Paint& paint) noexcept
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
    const RasterState st = MakeRasterState(paint.clut);
    for (int i = 0; i <= steps; ++i)
    {
        const int x = a.x + static_cast<int>(((step_x * i) + (1LL << 31) - 1024) >> 32);
        const int y = a.y + static_cast<int>(((step_y * i) + (1LL << 31) - bias_y) >> 32);
        if (x < m_left || x > m_right || y < m_top || y > m_bottom)
        {
            continue;
        }
        Attributes attr = a.attributes;
        for (std::size_t j = 0U; j < 3U; ++j)
        {
            attr[j] +=
                (((b.attributes[j] - attr[j]) * kOne / std::max(1, steps)) * i + (kOne / 2)) >>
                kFracBits;
        }
        PlotLinePixel(x, y, attr, paint, st);
    }
}

int PsxRasterizer::PushPrim(const std::uint32_t* packets, int max_len)
{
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

    Paint paint{
        .textured = textured,
        .raw = raw,
        .semi = (code & 2U) != 0U,
        .dither = m_dither && !is_rect && !raw && (is_line || textured || shaded),
        .shaded = shaded,
        .clut = 0,
    };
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
        v[i] = {
            .x = core::SignExtend<11U>(xy) + m_offset_x,
            .y = core::SignExtend<11U>(xy >> 16U) + m_offset_y,
            .attributes = {static_cast<int>(rgb & 255U), static_cast<int>((rgb >> 8U) & 255U),
                           static_cast<int>((rgb >> 16U) & 255U), static_cast<int>(uv & 255U),
                           static_cast<int>((uv >> 8U) & 255U)},
        };
    }

    if (is_rect)
    {
        constexpr std::array<int, 4> kSizes = {0, 1, 8, 16};
        const int size = kSizes[(code >> 3U) & 3U];
        if (size == 0 && at == max_len)
        {
            return max_len;
        }
        const std::uint32_t wh = size != 0 ? 0U : packets[at++];
        DrawRect(v[0], size != 0 ? size : static_cast<int>(wh & 1023U),
                 size != 0 ? size : static_cast<int>((wh >> 16U) & 511U), paint);
    }
    else if (is_line)
    {
        for (unsigned int i = 1U; i < vertices; ++i)
        {
            DrawLine(v[i - 1U], v[i], paint);
        }
        if (line_count > 1U && at < max_len)
        {
            ++at;
        }
    }
    else
    {
        DrawTriangle(v[0], v[1], v[2], paint);
        if (vertices == 4U)
        {
            DrawTriangle(v[1], v[2], v[3], paint);
        }
    }
    return at;
}

std::uint32_t PsxRasterizer::DisplayPixel24(int x, int y) const noexcept
{
    const int row = m_frame.display_y + y;
    const auto byte = [&](int i) noexcept -> std::uint32_t
    {
        const int pos = (x * 3) + i;
        return (static_cast<std::uint32_t>(
                    m_vram[VramAddress(m_frame.display_x + (pos / 2), row)]) >>
                static_cast<unsigned int>((pos & 1) * 8)) &
               255U;
    };
    return (byte(0) << 16U) | (byte(1) << 8U) | byte(2);
}

void PsxRasterizer::ScanoutXrgb8888(std::uint32_t* dst, int pitch_bytes) const noexcept
{
    if (dst == nullptr || pitch_bytes <= 0 || m_frame.display_w <= 0 || m_frame.display_h <= 0)
    {
        return;
    }
    const int w = m_frame.display_w;
    const int h = m_frame.display_h;
    auto* out_bytes = reinterpret_cast<std::uint8_t*>(dst);
    if (m_frame.color_24bit)
    {
        for (int y = 0; y < h; ++y)
        {
            auto* row = reinterpret_cast<std::uint32_t*>(
                out_bytes + (static_cast<std::ptrdiff_t>(y) * pitch_bytes));
            for (int x = 0; x < w; ++x)
            {
                row[x] = DisplayPixel24(x, y);
            }
        }
        return;
    }
    const int dx = m_frame.display_x & kXMask;
    const bool wraps = dx + w > kWidth;
    for (int y = 0; y < h; ++y)
    {
        auto* row = reinterpret_cast<std::uint32_t*>(
            out_bytes + (static_cast<std::ptrdiff_t>(y) * pitch_bytes));
        const Pixel* src_row =
            m_vram.data() + (static_cast<std::size_t>((m_frame.display_y + y) & kYMask) * kWidth);
        if (!wraps)
        {
            for (int x = 0; x < w; ++x)
            {
                row[x] = ExpandRgb5551(src_row[dx + x]);
            }
        }
        else
        {
            for (int x = 0; x < w; ++x)
            {
                row[x] = ExpandRgb5551(src_row[(dx + x) & kXMask]);
            }
        }
    }
}

float PsxRasterizer::DisplayAspect() const noexcept
{
    return ConsoleDisplayAspect(m_horizontal, m_vertical, m_pal);
}

}
