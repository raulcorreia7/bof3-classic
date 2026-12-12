// SPDX-License-Identifier: MIT
// Integer rasterization adapted from bof3-player, psx-machine/src/gpu/raster.rs.
// Copyright (c) 2026 Raúl Correia and BOF3 contributors. See NOTICE.
#include "core/bits.h"
#include "core/endian.h"
#include "core/log.h"
#include "frontend/host.h"
#include "frontend/video_sdl3.h"
#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace frontend
{
namespace
{
constexpr int kWidth = 1024;
constexpr int kHeight = 512;
constexpr int kMask = 0x8000;
constexpr int kOne = 4096;
constexpr int kDither[4][4] = {{-4, 0, -3, 1}, {2, -2, 3, -1}, {-3, 1, -4, 0}, {3, -1, 2, -2}};

using Word = std::uint32_t;
using Pixel = std::uint16_t;
using Attributes = std::array<int, 5>; // R, G, B, U, V

struct Vertex
{
    int x;
    int y;
    Attributes attributes;
};

struct Paint
{
    bool textured;
    bool raw;
    bool semi;
    bool dither;
    int clut;
};

struct Plane
{
    std::int64_t base;
    std::int64_t dx;
    std::int64_t dy;

    int At(int x, int y) const { return static_cast<int>((base + dx * x + dy * y) >> 12); }
};

// Interpolate from the leftmost vertex, with 12 fractional bits and truncating gradients.
Plane AttributePlane(const Vertex& a, const Vertex& b, const Vertex& c, int area, std::size_t index)
{
    const std::int64_t u = (b.attributes[index] - a.attributes[index]) * kOne;
    const std::int64_t v = (c.attributes[index] - a.attributes[index]) * kOne;
    const auto dx = (u * (c.y - a.y) - v * (b.y - a.y)) / area;
    const auto dy = (v * (b.x - a.x) - u * (c.x - a.x)) / area;
    const auto base = a.attributes[index] * kOne + kOne / 2 - a.x * dx - a.y * dy;
    return {base, dx, dy};
}

int FloorDiv(int numerator, int denominator)
{
    return numerator / denominator - (numerator % denominator < 0 ? 1 : 0);
}

// A shared edge belongs to exactly one triangle, including for translucent quads.
void ClipRow(const Vertex& a, const Vertex& b, int y, int& left, int& right)
{
    const int dx = b.x - a.x;
    const int dy = b.y - a.y;
    const int threshold = dy < 0 || (dy == 0 && dx > 0) ? 0 : 1;
    const int rest = dx * (y - a.y) + dy * a.x - threshold;
    if (dy < 0)
    {
        left = std::max(left, -FloorDiv(rest, -dy));
    }
    else if (dy > 0)
    {
        right = std::min(right, FloorDiv(rest, dy));
    }
    else if (rest < 0)
    {
        right = left - 1;
    }
}

int Blend(int mode, int back, int front)
{
    switch (mode)
    {
    case 0:
        return (back + front) / 2;
    case 1:
        return std::min(31, back + front);
    case 2:
        return std::max(0, back - front);
    default:
        return std::min(31, back + front / 4);
    }
}

std::size_t Address(int x, int y)
{
    return static_cast<std::size_t>((y & 511) * kWidth + (x & 1023));
}

class SoftwareVideo final : public IHostVideo
{
public:
    bool Open(SDL_Window* window);
    void Present(bool) override;
    void Reset() override;
    void HardReset() override;

    void DisplayEnable(bool on) override { m_frame.display_on = on; }

    void DisplayArea(unsigned x, unsigned y) override
    {
        m_frame.display_x = static_cast<int>(x & 1023U);
        m_frame.display_y = static_cast<int>(y & 511U);
    }

    void DisplayHorizontalRange(unsigned start, unsigned end) override
    {
        m_horizontal = end > start ? static_cast<int>((end - start) / 10U) : 256;
    }

    void DisplayVerticalRange(unsigned start, unsigned end) override
    {
        m_vertical = end > start ? static_cast<int>(end - start) : 240;
    }

    void SetDisplayMode(const psx::VideoDisplayMode& mode) override;
    void SetTexpageMode(const psx::VideoTexpageMode& mode) override;
    void SetTextureWindow(unsigned mx, unsigned my, unsigned ox, unsigned oy) override;

    void SetAreaStart(int x, int y) override
    {
        m_left = std::max(0, x);
        m_top = std::max(0, y);
    }

    void SetAreaEnd(int x, int y) override
    {
        m_right = std::min(1023, x);
        m_bottom = std::min(511, y);
    }

    void SetOffset(int x, int y) override
    {
        m_x = x;
        m_y = y;
    }

    void SetMask(int set, int check) override
    {
        m_set = set ? kMask : 0;
        m_check = check ? kMask : 0;
    }

    void ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                    std::uint8_t b) override;
    void LoadImage(const psx::VideoRect& rect, const Word* pixels) override;
    void StoreImage(const psx::VideoRect& rect, Word* pixels) override;
    void MoveImage(const psx::VideoRect& rect, unsigned x, unsigned y) override;
    int PushPrim(const Word* packets, int count) override;

    void FlushBuffer() override {}

    int ExequeSync() override { return 0; }

    psx::FrameInfo GetFrameInfo() const override { return m_frame; }

    // Classic saves through memory cards. GPU snapshots use backend-specific formats.
    bool CaptureSnapshot(std::vector<std::uint8_t>&, std::vector<std::uint8_t>&) override
    {
        return false;
    }

    bool RestoreSnapshot(std::span<const std::uint8_t>, std::span<const std::uint8_t>) override
    {
        return false;
    }

private:
    Pixel Texel(int u, int v, int clut) const;
    void Plot(int x, int y, const Attributes& attr, const Paint& paint);
    void Rect(Vertex a, int w, int h, const Paint& paint);
    void Triangle(Vertex a, Vertex b, Vertex c, const Paint& paint);
    void Line(Vertex a, Vertex b, const Paint& paint);
    bool Scanout();
    Word DisplayPixel(int x, int y) const;

    void Write(int x, int y, Pixel value)
    {
        Pixel& p = m_vram[Address(x, y)];
        if ((p & m_check) == 0)
        {
            p = static_cast<Pixel>(value | m_set);
        }
    }

    std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> m_renderer{nullptr,
                                                                             SDL_DestroyRenderer};
    std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)> m_texture{nullptr,
                                                                          SDL_DestroyTexture};
    std::array<Pixel, kWidth * kHeight> m_vram{};
    psx::FrameInfo m_frame{};
    int m_horizontal = 256, m_vertical = 240;
    bool m_pal = false;
    int m_left = 0, m_top = 0, m_right = 1023, m_bottom = 511;
    int m_x = 0, m_y = 0;
    int m_set = 0, m_check = 0;
    int m_page = 0;
    int m_keep_u = 255, m_keep_v = 255, m_set_u = 0, m_set_v = 0;
    bool m_flip_x = false, m_flip_y = false, m_dither = false;
};

void SoftwareVideo::Reset()
{
    SetTexpageMode({});
    SetTextureWindow(0, 0, 0, 0);
    SetMask(0, 0);
}

void SoftwareVideo::HardReset()
{
    Reset();
    m_frame = {};
    m_vram.fill(0);
    SetOffset(0, 0);
    SetAreaStart(0, 0);
    SetAreaEnd(1023, 511);
    m_horizontal = 256;
    m_vertical = 240;
    m_pal = false;
}

void SoftwareVideo::SetDisplayMode(const psx::VideoDisplayMode& mode)
{
    constexpr std::array widths{256, 320, 512, 640};
    m_frame.display_w =
        mode.horizontal_resolution_384 ? 384 : widths[mode.horizontal_resolution & 3U];
    m_frame.display_h = mode.vertical_resolution ? 480 : 240;
    m_frame.color_24bit = mode.rgb24 != 0;
    m_pal = mode.pal != 0;
}

void SoftwareVideo::SetTexpageMode(const psx::VideoTexpageMode& mode)
{
    m_page = static_cast<int>(mode.tex_x | mode.tex_y << 4U | mode.semi_transparency << 5U |
                              mode.bpp << 7U);
    m_flip_x = mode.tex_flip_x != 0;
    m_flip_y = mode.tex_flip_y != 0;
    m_dither = mode.dither != 0;
}

void SoftwareVideo::SetTextureWindow(unsigned mx, unsigned my, unsigned ox, unsigned oy)
{
    m_keep_u = static_cast<int>(255U & ~(mx << 3U));
    m_keep_v = static_cast<int>(255U & ~(my << 3U));
    m_set_u = static_cast<int>((ox & mx & 31U) << 3U);
    m_set_v = static_cast<int>((oy & my & 31U) << 3U);
}

void SoftwareVideo::ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                               std::uint8_t b)
{
    const Pixel color = static_cast<Pixel>(r / 8 | (g / 8) << 5 | (b / 8) << 10);
    for (int y = 0; y < rect.h; ++y)
    {
        for (int x = 0; x < rect.w; ++x)
        {
            m_vram[Address(rect.x + x, rect.y + y)] = color;
        }
    }
}

void SoftwareVideo::LoadImage(const psx::VideoRect& rect, const Word* pixels)
{
    auto* bytes = reinterpret_cast<const std::uint8_t*>(pixels);
    for (int y = 0; y < rect.h; ++y)
    {
        for (int x = 0; x < rect.w; ++x, bytes += 2)
        {
            Write(rect.x + x, rect.y + y, core::ReadLe16(bytes));
        }
    }
}

void SoftwareVideo::StoreImage(const psx::VideoRect& rect, Word* pixels)
{
    auto* bytes = reinterpret_cast<std::uint8_t*>(pixels);
    for (int y = 0; y < rect.h; ++y)
    {
        for (int x = 0; x < rect.w; ++x, bytes += 2)
        {
            core::WriteLe16(bytes, m_vram[Address(rect.x + x, rect.y + y)]);
        }
    }
}

void SoftwareVideo::MoveImage(const psx::VideoRect& rect, unsigned x, unsigned y)
{
    const int width = std::min<int>(rect.w, kWidth);
    const int height = std::min<int>(rect.h, kHeight);
    std::array<Pixel, kWidth> row{};
    for (int j = 0; j < height; ++j)
    {
        for (int i = 0; i < width; ++i)
        {
            row[static_cast<std::size_t>(i)] = m_vram[Address(rect.x + i, rect.y + j)];
        }
        for (int i = 0; i < width; ++i)
        {
            Write(static_cast<int>(x & 1023U) + i, static_cast<int>(y & 511U) + j,
                  row[static_cast<std::size_t>(i)]);
        }
    }
}

Pixel SoftwareVideo::Texel(int u, int v, int clut) const
{
    u = (u & m_keep_u) | m_set_u;
    v = (v & m_keep_v) | m_set_v;
    const int depth = (m_page >> 7) & 3;
    const int page_x = (m_page & 15) * 64;
    const int page_y = (m_page & 16) * 16;
    if (depth >= 2)
    {
        return m_vram[Address(page_x + u, page_y + v)];
    }
    const int bits = 4 << depth;
    const int group = 16 / bits;
    const int packed = m_vram[Address(page_x + u / group, page_y + v)];
    const int index = (packed >> ((u % group) * bits)) & ((1 << bits) - 1);
    return m_vram[Address((clut & 63) * 16 + index, clut >> 6)];
}

void SoftwareVideo::Plot(int x, int y, const Attributes& attr, const Paint& paint)
{
    Pixel& dest = m_vram[Address(x, y)];
    if ((dest & m_check) != 0)
    {
        return;
    }
    const int texel = paint.textured ? Texel(attr[3], attr[4], paint.clut) : 0;
    if (paint.textured && !texel)
    {
        return;
    }
    const bool semi = paint.semi && (!paint.textured || (texel & kMask) != 0);
    const int dither = paint.dither ? kDither[y & 3][x & 3] : 0;
    int result = m_set | (texel & kMask);
    for (std::size_t i = 0; i < 3; ++i)
    {
        const auto shift = i * 5;
        const int sample = (texel >> shift) & 31;
        const int value = paint.textured ? (sample * attr[i]) >> 4 : attr[i];
        int front = paint.raw ? sample : std::clamp(value + dither, 0, 255) >> 3;
        if (semi)
        {
            front = Blend((m_page >> 5) & 3, (dest >> shift) & 31, front);
        }
        result |= front << shift;
    }
    dest = static_cast<Pixel>(result);
}

void SoftwareVideo::Rect(Vertex a, int w, int h, const Paint& paint)
{
    auto attr = a.attributes;
    for (int y = std::max(a.y, m_top); y <= std::min(m_bottom, a.y + h - 1); ++y)
    {
        attr[4] = a.attributes[4] + (m_flip_y ? a.y - y : y - a.y);
        for (int x = std::max(a.x, m_left); x <= std::min(m_right, a.x + w - 1); ++x)
        {
            attr[3] = a.attributes[3] + (m_flip_x ? 1 + a.x - x : x - a.x);
            Plot(x, y, attr, paint);
        }
    }
}

void SoftwareVideo::Triangle(Vertex a, Vertex b, Vertex c, const Paint& paint)
{
    const int left = std::min({a.x, b.x, c.x}), right = std::max({a.x, b.x, c.x});
    const int top = std::min({a.y, b.y, c.y}), bottom = std::max({a.y, b.y, c.y});
    if (right - left >= kWidth || bottom - top >= kHeight)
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
    int area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (!area)
    {
        return;
    }
    if (area < 0)
    {
        std::swap(b, c);
        area = -area;
    }
    std::array<Plane, 5> planes{};
    for (std::size_t i = 0; i < planes.size(); ++i)
    {
        planes[i] = AttributePlane(a, b, c, area, i);
    }
    for (int y = std::max(top, m_top); y <= std::min(bottom, m_bottom); ++y)
    {
        int start = std::max(left, m_left), end = std::min(right, m_right);
        ClipRow(a, b, y, start, end);
        ClipRow(b, c, y, start, end);
        ClipRow(c, a, y, start, end);
        for (int x = start; x <= end; ++x)
        {
            Attributes attr{};
            for (std::size_t i = 0; i < attr.size(); ++i)
            {
                attr[i] = planes[i].At(x, y);
            }
            Plot(x, y, attr, paint);
        }
    }
}

void SoftwareVideo::Line(Vertex a, Vertex b, const Paint& paint)
{
    const int dx = b.x - a.x, dy = b.y - a.y;
    if (std::abs(dx) >= kWidth || std::abs(dy) >= kHeight)
    {
        return;
    }
    const int steps = std::max(std::abs(dx), std::abs(dy));
    const auto step = [steps](std::int64_t d)
    { return steps == 0 ? 0 : (d * (1LL << 32) + (d < 0 ? 1 - steps : steps - 1)) / steps; };
    for (int i = 0; i <= steps; ++i)
    {
        const int x = a.x + static_cast<int>((step(dx) * i + (1LL << 31) - 1024) >> 32);
        const int y =
            a.y + static_cast<int>((step(dy) * i + (1LL << 31) - (dy < 0 ? 1024 : 0)) >> 32);
        if (x < m_left || x > m_right || y < m_top || y > m_bottom)
        {
            continue;
        }
        auto attr = a.attributes;
        for (std::size_t j = 0; j < 3; ++j)
        {
            attr[j] +=
                (((b.attributes[j] - attr[j]) * kOne / std::max(1, steps)) * i + kOne / 2) >> 12;
        }
        Plot(x, y, attr, paint);
    }
}

int SoftwareVideo::PushPrim(const Word* packets, int count)
{
    if (!packets || count <= 0)
    {
        return 0;
    }
    const Word code = packets[0] >> 24U;
    const bool line = (code & 0x60U) == 0x40U;
    const bool rect = (code & 0x60U) == 0x60U;
    const bool shaded = !rect && (code & 16U);
    const bool textured = !line && (code & 4U);
    const bool raw = textured && (code & 1U);
    const auto line_count = ((code >> 2U) & 3U) + 1U;
    const auto vertices = rect ? 1U : line ? std::max(2U, line_count) : (code & 8U) ? 4U : 3U;
    const auto words = 1U + vertices + (textured ? vertices : 0U) + (shaded ? vertices - 1U : 0U);
    if (std::cmp_greater(words, count))
    {
        return count;
    }
    Paint paint{textured, raw, (code & 2U) != 0,
                m_dither && !rect && !raw && (line || textured || shaded), 0};
    std::array<Vertex, 4> v{};
    Word rgb = packets[0];
    int at = 1;
    for (unsigned i = 0; i < vertices; ++i)
    {
        if (i && shaded)
        {
            rgb = packets[at++];
        }
        const Word xy = packets[at++];
        const Word uv = textured ? packets[at++] : 0U;
        if (textured && i == 0)
        {
            paint.clut = static_cast<int>(uv >> 16U);
        }
        if (textured && i == 1)
        {
            m_page = static_cast<int>((uv >> 16U) & 511U);
        }
        v[i] = {core::SignExtend<11>(xy) + m_x,
                core::SignExtend<11>(xy >> 16U) + m_y,
                {static_cast<int>(rgb & 255U), static_cast<int>((rgb >> 8U) & 255U),
                 static_cast<int>((rgb >> 16U) & 255U), static_cast<int>(uv & 255U),
                 static_cast<int>((uv >> 8U) & 255U)}};
    }
    if (rect)
    {
        constexpr std::array sizes{0, 1, 8, 16};
        const int size = sizes[(code >> 3U) & 3U];
        if (!size && at == count)
        {
            return count;
        }
        const Word wh = size ? 0U : packets[at++];
        Rect(v[0], size ? size : static_cast<int>(wh & 1023U),
             size ? size : static_cast<int>((wh >> 16U) & 511U), paint);
    }
    else if (line)
    {
        for (unsigned i = 1; i < vertices; ++i)
        {
            Line(v[i - 1], v[i], paint);
        }
        if (line_count > 1U && at < count)
        {
            ++at;
        }
    }
    else
    {
        Triangle(v[0], v[1], v[2], paint);
        if (vertices == 4U)
        {
            Triangle(v[1], v[2], v[3], paint);
        }
    }
    return at;
}

bool SoftwareVideo::Open(SDL_Window* window)
{
    if (!window)
    {
        return true;
    }
    m_renderer.reset(SDL_CreateRenderer(window, "software"));
    if (!m_renderer)
    {
        return false;
    }
    m_texture.reset(SDL_CreateTexture(m_renderer.get(), SDL_PIXELFORMAT_XRGB8888,
                                      SDL_TEXTUREACCESS_STREAMING, 640, 480));
    return m_texture && SDL_SetTextureScaleMode(m_texture.get(), SDL_SCALEMODE_NEAREST);
}

Word SoftwareVideo::DisplayPixel(int x, int y) const
{
    const int row = m_frame.display_y + y;
    if (m_frame.color_24bit)
    {
        const auto byte = [&](int i) -> Word
        {
            const int pos = x * 3 + i;
            return (m_vram[Address(m_frame.display_x + pos / 2, row)] >> ((pos & 1) * 8)) & 255U;
        };
        return (byte(0) << 16U) | (byte(1) << 8U) | byte(2);
    }
    const Word p = m_vram[Address(m_frame.display_x + x, row)];
    const Word rgb = ((p & 31U) << 19U) | ((p & 992U) << 6U) | ((p & 31744U) >> 7U);
    return rgb | ((rgb >> 5U) & 0x070707U);
}

bool SoftwareVideo::Scanout()
{
    const int w = m_frame.display_w, h = m_frame.display_h;
    SDL_Rect pixels{0, 0, w, h};
    void* buffer = nullptr;
    int pitch = 0;
    if (!SDL_LockTexture(m_texture.get(), &pixels, &buffer, &pitch))
    {
        return false;
    }
    for (int y = 0; y < h; ++y)
    {
        auto* row = reinterpret_cast<Word*>(static_cast<std::uint8_t*>(buffer) + y * pitch);
        for (int x = 0; x < w; ++x)
        {
            row[x] = DisplayPixel(x, y);
        }
    }
    SDL_UnlockTexture(m_texture.get());
    int width = 0, height = 0;
    if (!SDL_GetCurrentRenderOutputSize(m_renderer.get(), &width, &height))
    {
        return false;
    }
    const auto layout =
        ComputePresentLayout(AspectMode::ConsolePar, width, height, {0, 0, w, h}, w, h,
                             ConsoleDisplayAspect(m_horizontal, m_vertical, m_pal));
    const SDL_FRect src{0, 0, static_cast<float>(w), static_cast<float>(h)};
    const SDL_FRect dst{static_cast<float>(layout.dst.x), static_cast<float>(layout.dst.y),
                        static_cast<float>(layout.dst.w), static_cast<float>(layout.dst.h)};
    return SDL_RenderTexture(m_renderer.get(), m_texture.get(), &src, &dst);
}

void SoftwareVideo::Present(bool)
{
    if (!m_renderer)
    {
        return;
    }
    if (!SDL_RenderClear(m_renderer.get()) || (m_frame.display_on && !Scanout()) ||
        !SDL_RenderPresent(m_renderer.get()))
    {
        core::Log::Error("video", "Software presentation failed: {}", SDL_GetError());
        RequestQuit();
    }
}

} // namespace

std::unique_ptr<IHostVideo> CreateSoftwareVideo(SDL_Window* window)
{
    auto video = std::make_unique<SoftwareVideo>();
    if (!video->Open(window))
    {
        return nullptr;
    }
    return video;
}
} // namespace frontend
