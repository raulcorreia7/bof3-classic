#include "base/bits.h"
#include "base/math.h"
#include "console/gpu/video.h"
#include "console/kernel/vsync.h"
#include "console/psyq/libetc.h"
#include "console/psyq/libgpu.h"

#include "gpu_tag.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

namespace
{
using psx::GpuDecodePtr;
using psx::GpuEncodePtr;
using psx::GpuGetCode;
using psx::GpuLoadTag;
using psx::GpuPayloadWords;
using psx::GpuSetAddr;
using psx::GpuSetCode;
using psx::GpuSetLen;
using psx::GpuSetLine;
using psx::GpuSetPrim;
using psx::kGpuLenShift;
using psx::kGpuTermAddr;

constexpr int kNtscFieldLines = 256;
constexpr int kPalFieldLines = 288;

constexpr std::uint8_t kOpClearCache = 0x01U;
constexpr std::uint8_t kOpFillRect = 0x02U;
constexpr std::uint8_t kOpVramCopy = 0x80U;
constexpr std::uint8_t kOpDrawMode = 0xE1U;
constexpr std::uint8_t kOpTexWindow = 0xE2U;
constexpr std::uint8_t kOpAreaStart = 0xE3U;
constexpr std::uint8_t kOpAreaEnd = 0xE4U;
constexpr std::uint8_t kOpDrawOffset = 0xE5U;
constexpr std::uint8_t kOpMaskBit = 0xE6U;

constexpr std::uint32_t kAreaCoordMask = 0x3FFU;
constexpr std::uint32_t kHalfMask = 0xFFFFU;
constexpr std::size_t kMaxPendingStoreTracking = 64U;

constexpr std::uint32_t Gp0Op(std::uint8_t op) noexcept
{
    return static_cast<std::uint32_t>(op) << 24U;
}

std::uint32_t RectPixels(int w, int h) noexcept
{
    return static_cast<std::uint32_t>(std::max(0, w) * std::max(0, h));
}

struct PendingStoreRange
{
    const std::uint8_t* ptr = nullptr;
    std::size_t bytes = 0;
};

using DrawSyncCbFn = void (*)();
DrawSyncCbFn s_draw_sync_cb = nullptr;
psx::IVideo* s_active_video = nullptr;
std::array<PendingStoreRange, kMaxPendingStoreTracking> s_pending_stores{};
std::size_t s_pending_store_count = 0U;
bool s_gpu_busy = false;

psx::VideoRect ToVideoRect(const RECT& r) noexcept
{
    return {.x = r.x, .y = r.y, .w = r.w, .h = r.h};
}

std::uint32_t PackXY(int x, int y) noexcept
{
    return (static_cast<std::uint32_t>(y) << 16U) | static_cast<std::uint16_t>(x);
}

std::uint32_t DrawModeWord(int dfe, int dtd, int tpage) noexcept
{
    return Gp0Op(kOpDrawMode) | (dtd != 0 ? 0x0200U : 0U) | (dfe != 0 ? 0x0400U : 0U) |
           (static_cast<std::uint32_t>(tpage) & 0x09FFU);
}

std::uint32_t TexWindowWord(const RECT* tw) noexcept
{
    if (tw == nullptr)
    {
        return 0U;
    }
    const auto field = [](int v) noexcept { return (static_cast<std::uint32_t>(v) & 0xFFU) >> 3U; };
    return Gp0Op(kOpTexWindow) | (field(tw->y) << 15U) | (field(tw->x) << 10U) |
           (field(-tw->h) << 5U) | field(-tw->w);
}

std::uint32_t CoordPairWord(std::uint8_t op, int x, int y, std::uint32_t mask,
                            unsigned shift) noexcept
{
    return Gp0Op(op) | ((static_cast<std::uint32_t>(y) & mask) << shift) |
           (static_cast<std::uint32_t>(x) & mask);
}

OT_TYPE* ClearOrderingTable(OT_TYPE* ot, int n, bool reverse) noexcept
{
    if (n <= 0)
    {
        return ot;
    }
    auto* base = reinterpret_cast<std::uint8_t*>(ot);
    const auto count = static_cast<std::size_t>(n);
    constexpr std::size_t kStride = sizeof(OT_TYPE);
    const std::uint64_t first = GpuEncodePtr(base);
    const std::uint64_t last = count > 1U ? GpuEncodePtr(base + ((count - 1U) * kStride)) : first;
    const bool linear =
        count == 1U ||
        (last >= first && (last - first) == static_cast<std::uint64_t>(count - 1U) * kStride);
    for (std::size_t i = 0U; i + 1U < count; ++i)
    {
        const std::size_t dst = reverse ? (i + 1U) : i;
        const std::size_t src = reverse ? i : (i + 1U);
        const std::uint64_t target = linear ? (first + (static_cast<std::uint64_t>(src) * kStride))
                                            : GpuEncodePtr(base + (src * kStride));
        psx::GpuStoreTag(base + (dst * kStride), target);
    }
    psx::GpuStoreTag(base + ((reverse ? 0U : (count - 1U)) * kStride), kGpuTermAddr);
    return ot;
}

std::uint32_t EncodeDrawEnvWords(const DRAWENV& env, std::uint32_t* out) noexcept
{
    const RECT& c = env.clip;
    std::uint32_t count = 0;
    out[count++] = CoordPairWord(kOpAreaStart, c.x, c.y, kAreaCoordMask, 10U);
    out[count++] = CoordPairWord(kOpAreaEnd, c.x + c.w - 1, c.y + c.h - 1, kAreaCoordMask, 10U);
    out[count++] = CoordPairWord(kOpDrawOffset, env.ofs[0], env.ofs[1], 0x7FFU, 11U);
    out[count++] = DrawModeWord(env.dfe, env.dtd, env.tpage);
    out[count++] = TexWindowWord(&env.tw);
    out[count++] = Gp0Op(kOpMaskBit);
    if (env.isbg != 0)
    {
        out[count++] = Gp0Op(kOpFillRect) | (std::uint32_t{env.b0} << 16U) |
                       (std::uint32_t{env.g0} << 8U) | env.r0;
        out[count++] = PackXY(c.x, c.y);
        out[count++] = PackXY(c.w, c.h);
    }
    return count;
}

void SyncPendingStores()
{
    if (psx::IVideo* video = psx::ActiveVideo())
    {
        video->ExequeSync();
    }
    s_pending_store_count = 0U;
}

std::size_t TransferBytes(const RECT& rect) noexcept
{
    return ((static_cast<std::size_t>(RectPixels(rect.w, rect.h)) + 1U) & ~std::size_t{1U}) *
           sizeof(std::uint16_t);
}

bool OverlapsPendingStore(const RECT& rect, const std::uint32_t* data) noexcept
{
    const auto* p = reinterpret_cast<const std::uint8_t*>(data);
    const std::size_t bytes = TransferBytes(rect);
    for (std::size_t i = 0; i < s_pending_store_count; ++i)
    {
        const PendingStoreRange& r = s_pending_stores[i];
        if (p < r.ptr + r.bytes && r.ptr < p + bytes)
        {
            return true;
        }
    }
    return false;
}

psx::VideoTexpageMode DecodeTexpageMode(std::uint32_t op) noexcept
{
    return {
        .tex_x = op & 0xFU,
        .tex_y = (op >> 4U) & 1U,
        .semi_transparency = (op >> 5U) & 3U,
        .bpp = (op >> 7U) & 3U,
        .dither = (op >> 9U) & 1U,
        .dfe = (op >> 10U) & 1U,
        .tex_y_extra_vram = (op >> 11U) & 1U,
        .tex_flip_x = (op >> 12U) & 1U,
        .tex_flip_y = (op >> 13U) & 1U,
    };
}

std::uint32_t DispatchGp0StateOp(psx::IVideo& video, std::uint8_t code, std::uint32_t op)
{
    switch (code)
    {
    case kOpDrawMode:
        video.SetTexpageMode(DecodeTexpageMode(op));
        break;
    case kOpTexWindow:
        video.SetTextureWindow(op & 0x1FU, (op >> 5U) & 0x1FU, (op >> 10U) & 0x1FU,
                               (op >> 15U) & 0x1FU);
        break;
    case kOpAreaStart:
        video.SetAreaStart(static_cast<int>(op & kAreaCoordMask),
                           static_cast<int>((op >> 10U) & 0x1FFU));
        break;
    case kOpAreaEnd:
        video.SetAreaEnd(static_cast<int>(op & kAreaCoordMask),
                         static_cast<int>((op >> 10U) & 0x1FFU));
        break;
    case kOpDrawOffset:
        video.SetOffset(core::SignExtend<11U>(op), core::SignExtend<11U>(op >> 11U));
        break;
    case kOpMaskBit:
        video.SetMask((op & 1U) != 0U ? 1 : 0, (op & 2U) != 0U ? 1 : 0);
        break;
    default:
        break;
    }
    return 1U;
}

std::uint32_t DispatchGp0Command(psx::IVideo& video, const std::uint32_t* words,
                                 std::uint32_t remaining)
{
    const std::uint32_t op = words[0];
    const auto code = static_cast<std::uint8_t>(op >> 24U);
    if (code >= 0x20U && code < kOpVramCopy)
    {
        const int consumed = video.PushPrim(words, static_cast<int>(remaining));
        const std::uint32_t n = consumed > 0 ? static_cast<std::uint32_t>(consumed) : 1U;
        psx::NoteGpuCycles((40U + (n * 16U)) * ((code & 0x02U) != 0U ? 2U : 1U));
        return n;
    }
    if (code == 0x00U || code == kOpClearCache)
    {
        psx::NoteGpuCycles(4U);
        return 1U;
    }
    if (code == kOpFillRect && remaining >= 3U)
    {
        const psx::VideoRect rect{static_cast<std::int16_t>(words[1] & kHalfMask),
                                  static_cast<std::int16_t>(words[1] >> 16U),
                                  static_cast<std::int16_t>(words[2] & kHalfMask),
                                  static_cast<std::int16_t>(words[2] >> 16U)};
        psx::NoteGpuCycles(RectPixels(rect.w, rect.h) / 2U);
        video.ClearImage(rect, static_cast<std::uint8_t>(op), static_cast<std::uint8_t>(op >> 8U),
                         static_cast<std::uint8_t>(op >> 16U));
        return 3U;
    }
    if (code == kOpVramCopy && remaining >= 4U)
    {
        const psx::VideoRect rect{static_cast<std::int16_t>(words[1] & kHalfMask),
                                  static_cast<std::int16_t>(words[1] >> 16U),
                                  static_cast<std::int16_t>(words[3] & kHalfMask),
                                  static_cast<std::int16_t>(words[3] >> 16U)};
        psx::NoteGpuCycles(RectPixels(rect.w, rect.h) * 2U);
        video.MoveImage(rect, static_cast<unsigned int>(words[2] & kHalfMask),
                        static_cast<unsigned int>(words[2] >> 16U));
        return 4U;
    }
    psx::NoteGpuCycles(8U);
    return DispatchGp0StateOp(video, code, op);
}

void DispatchGp0Words(psx::IVideo* video, const std::uint32_t* words, std::uint32_t count)
{
    if (video == nullptr || words == nullptr || count == 0U)
    {
        return;
    }
    s_gpu_busy = true;
    for (std::uint32_t i = 0U; i < count;)
    {
        i += DispatchGp0Command(*video, words + i, count - i);
    }
}

void ApplyDisplayRanges(psx::IVideo& video, const DISPENV& env, bool is_pal)
{
    int h_start = (env.screen.x * 10) + 0x260;
    int v_start = env.screen.y + (is_pal ? 0x13 : 0x10);
    int h_end = h_start + (env.screen.w != 0 ? (env.screen.w * 10) : 2560);
    int v_end = v_start + (env.screen.h != 0 ? env.screen.h : 240);
    h_start = core::Clamp(h_start, 500, 3290);
    h_end = core::Clamp(h_end, h_start + 0x50, 3290);
    const int v_max = is_pal ? 310 : 256;
    v_start = core::Clamp(v_start, 0x10, v_max);
    v_end = core::Clamp(v_end, v_start + 2, v_max + 2);
    video.DisplayHorizontalRange(static_cast<unsigned int>(h_start),
                                 static_cast<unsigned int>(h_end));
    video.DisplayVerticalRange(static_cast<unsigned int>(v_start),
                               static_cast<unsigned int>(v_end));
}

psx::VideoDisplayMode BuildDisplayMode(const DISPENV& env, bool is_pal) noexcept
{
    psx::VideoDisplayMode mode{};
    mode.pal = is_pal ? 1U : 0U;
    mode.rgb24 = env.isrgb24 != 0 ? 1U : 0U;
    mode.interlaced = env.isinter != 0 ? 1U : 0U;
    if (env.disp.w > 560)
    {
        mode.horizontal_resolution = 3U;
    }
    else if (env.disp.w > 400)
    {
        mode.horizontal_resolution = 2U;
    }
    else if (env.disp.w > 352)
    {
        mode.horizontal_resolution_384 = 1U;
    }
    else if (env.disp.w > 280)
    {
        mode.horizontal_resolution = 1U;
    }
    if (env.disp.h > (is_pal ? kPalFieldLines : kNtscFieldLines))
    {
        mode.vertical_resolution = 1U;
        mode.interlaced = 1U;
    }
    return mode;
}

void SetDraw2(void* p, std::uint32_t w0, std::uint32_t w1) noexcept
{
    GpuSetLen(p, 2);
    std::uint32_t* code = GpuPayloadWords(p);
    code[0] = w0;
    code[1] = w1;
}

void SetCodeFlag(void* p, std::uint8_t flag, int on) noexcept
{
    const std::uint8_t c = GpuGetCode(p);
    GpuSetCode(p, static_cast<std::uint8_t>(on != 0 ? (c | flag) : (c & ~flag)));
}

}

namespace psx
{
IVideo* ActiveVideo() noexcept
{
    return s_active_video;
}

IVideo* SetActiveVideo(IVideo* video) noexcept
{
    return std::exchange(s_active_video, video);
}

void ResetGpuGlobals() noexcept
{
    s_draw_sync_cb = nullptr;
    s_pending_stores.fill({});
    s_pending_store_count = 0U;
    s_gpu_busy = false;
}

}

// NOLINTBEGIN(readability-identifier-naming,bugprone-macro-parentheses)
extern "C"
{
    int ResetGraph(int mode)
    {
        if (psx::IVideo* video = psx::ActiveVideo())
        {
            video->FlushBuffer();
        }
        SyncPendingStores();
        s_gpu_busy = false;
        const int kind = mode & 7;
        if (kind == 0 || kind == 3 || kind == 5)
        {
            if (psx::IVideo* video = psx::ActiveVideo())
            {
                video->Reset();
            }
        }
        return 0;
    }

    int GetGraphType(void)
    {
        return 0;
    }

    void SetDispMask(int mask)
    {
        if (psx::IVideo* video = psx::ActiveVideo())
        {
            video->DisplayEnable(mask != 0);
        }
    }

    int ClearImage(RECT* rect, std::uint8_t r, std::uint8_t g, std::uint8_t b)
    {
        if (rect == nullptr)
        {
            return -1;
        }
        RECT clamped = *rect;
        clamped.w = static_cast<std::int16_t>(
            core::Clamp<int>(clamped.w, 0, static_cast<int>(psx::kCanonicalVramWidth) - 1));
        clamped.h = static_cast<std::int16_t>(
            core::Clamp<int>(clamped.h, 0, static_cast<int>(psx::kCanonicalVramHeight) - 1));
        if (psx::IVideo* video = psx::ActiveVideo())
        {
            psx::NoteGpuCycles(RectPixels(clamped.w, clamped.h) / 2U);
            video->ClearImage(ToVideoRect(clamped), r, g, b);
        }
        return 0;
    }

    int LoadImage(RECT* rect, std::uint32_t* p)
    {
        if (rect == nullptr || p == nullptr)
        {
            return -1;
        }
        if (psx::IVideo* video = psx::ActiveVideo())
        {
            video->FlushBuffer();
            if (OverlapsPendingStore(*rect, p))
            {
                SyncPendingStores();
            }
            psx::NoteGpuCycles(RectPixels(rect->w, rect->h));
            video->LoadImage(ToVideoRect(*rect), p);
        }
        return 0;
    }

    int StoreImage(RECT* rect, std::uint32_t* p)
    {
        if (rect == nullptr || p == nullptr)
        {
            return -1;
        }
        if (psx::IVideo* video = psx::ActiveVideo())
        {
            video->FlushBuffer();
            if (s_pending_store_count == s_pending_stores.size())
            {
                SyncPendingStores();
            }
            psx::NoteGpuCycles(RectPixels(rect->w, rect->h));
            video->StoreImage(ToVideoRect(*rect), p);
            s_pending_stores[s_pending_store_count++] = {reinterpret_cast<const std::uint8_t*>(p),
                                                         TransferBytes(*rect)};
            if (!s_gpu_busy)
            {
                SyncPendingStores();
            }
        }
        return 0;
    }

    int MoveImage(RECT* rect, int x, int y)
    {
        if (rect == nullptr || rect->w <= 0 || rect->h <= 0)
        {
            return -1;
        }
        if (psx::IVideo* video = psx::ActiveVideo())
        {
            psx::NoteGpuCycles(RectPixels(rect->w, rect->h) * 2U);
            video->MoveImage(ToVideoRect(*rect), static_cast<unsigned int>(x),
                             static_cast<unsigned int>(y));
        }
        return 0;
    }

    OT_TYPE* ClearOTag(OT_TYPE* ot, int n)
    {
        return ClearOrderingTable(ot, n, false);
    }

    OT_TYPE* ClearOTagR(OT_TYPE* ot, int n)
    {
        return ClearOrderingTable(ot, n, true);
    }

    void DrawPrim(void* p)
    {
        if (p != nullptr)
        {
            DispatchGp0Words(psx::ActiveVideo(), GpuPayloadWords(p),
                             static_cast<std::uint32_t>(GpuLoadTag(p) >> kGpuLenShift));
        }
    }

    void DrawOTag(OT_TYPE* p)
    {
        psx::IVideo* const video = psx::ActiveVideo();
        void* cur = p;
        for (std::uint32_t n = 0; cur != nullptr && n < (1U << 20U); ++n)
        {
            const std::uint64_t tag = GpuLoadTag(cur);
            if (const auto len = static_cast<std::uint32_t>(tag >> kGpuLenShift); len > 0U)
            {
                DispatchGp0Words(video, GpuPayloadWords(cur), len);
            }
            const std::uint64_t next = tag & kGpuTermAddr;
            cur = next == kGpuTermAddr ? nullptr : GpuDecodePtr(next);
        }
    }

    void AddPrim(void* ot, void* p)
    {
        GpuSetAddr(p, GpuLoadTag(ot));
        GpuSetAddr(ot, GpuEncodePtr(p));
    }

    void AddPrims(void* ot, void* p0, void* p1)
    {
        GpuSetAddr(p1, GpuLoadTag(ot));
        GpuSetAddr(ot, GpuEncodePtr(p0));
    }

    void CatPrim(void* p0, void* p1)
    {
        GpuSetAddr(p0, GpuEncodePtr(p1));
    }

    void TermPrim(void* p)
    {
        GpuSetAddr(p, kGpuTermAddr);
    }

    int DrawSync(int mode)
    {
        if (psx::IVideo* video = psx::ActiveVideo())
        {
            video->FlushBuffer();
        }
        SyncPendingStores();
        s_gpu_busy = false;
        if (mode == 0 && s_draw_sync_cb != nullptr)
        {
            s_draw_sync_cb();
        }
        return 0;
    }

    std::uintptr_t DrawSyncCallback(void (*func)())
    {
        return reinterpret_cast<std::uintptr_t>(std::exchange(s_draw_sync_cb, func));
    }

    DRAWENV* PutDrawEnv(DRAWENV* env)
    {
        if (env == nullptr)
        {
            return nullptr;
        }
        std::array<std::uint32_t, 9> words{};
        DispatchGp0Words(psx::ActiveVideo(), words.data(), EncodeDrawEnvWords(*env, words.data()));
        return env;
    }

    DISPENV* PutDispEnv(DISPENV* env)
    {
        if (env == nullptr)
        {
            return nullptr;
        }
        if (psx::IVideo* video = psx::ActiveVideo())
        {
            video->FlushBuffer();
            const bool is_pal = GetVideoMode() == MODE_PAL;
            video->DisplayArea(static_cast<unsigned int>(env->disp.x) & kAreaCoordMask,
                               static_cast<unsigned int>(env->disp.y) & kAreaCoordMask);
            ApplyDisplayRanges(*video, *env, is_pal);
            video->SetDisplayMode(BuildDisplayMode(*env, is_pal));
        }
        return env;
    }

    DRAWENV* SetDefDrawEnv(DRAWENV* env, int x, int y, int w, int h)
    {
        env->clip = {static_cast<std::int16_t>(x), static_cast<std::int16_t>(y),
                     static_cast<std::int16_t>(w), static_cast<std::int16_t>(h)};
        env->ofs[0] = static_cast<std::int16_t>(x);
        env->ofs[1] = static_cast<std::int16_t>(y);
        env->tw = {};
        env->tpage = 0x000AU;
        env->dtd = 1;
        env->dfe = h <= (GetVideoMode() == MODE_PAL ? kPalFieldLines : kNtscFieldLines) ? 1 : 0;
        env->isbg = 0;
        env->r0 = env->g0 = env->b0 = 0;
        return env;
    }

    DISPENV* SetDefDispEnv(DISPENV* env, int x, int y, int w, int h)
    {
        *env = {};
        env->disp = {static_cast<std::int16_t>(x), static_cast<std::int16_t>(y),
                     static_cast<std::int16_t>(w), static_cast<std::int16_t>(h)};
        return env;
    }

    std::uint16_t GetTPage(int tp, int abr, int x, int y)
    {
        return getTPage(tp, abr, x, y);
    }

    std::uint16_t GetClut(int x, int y)
    {
        return getClut(x, y);
    }

    std::uint16_t LoadTPage(std::uint32_t* pix, int tp, int abr, int x, int y, int w, int h)
    {
        const int scaled_w = tp == 0 ? (w / 4) : (tp == 1 ? (w / 2) : w);
        RECT rect{static_cast<std::int16_t>(x), static_cast<std::int16_t>(y),
                  static_cast<std::int16_t>(scaled_w), static_cast<std::int16_t>(h)};
        LoadImage(&rect, pix);
        return GetTPage(tp, abr, x, y);
    }

    std::uint16_t LoadClut(std::uint32_t* clut, int x, int y)
    {
        RECT rect{static_cast<std::int16_t>(x), static_cast<std::int16_t>(y), 256, 1};
        LoadImage(&rect, clut);
        return GetClut(x, y);
    }

    void SetDrawMode(DR_MODE* p, int dfe, int dtd, int tpage, RECT* tw)
    {
        SetDraw2(p, DrawModeWord(dfe, dtd, tpage), TexWindowWord(tw));
    }

    void SetTexWindow(DR_TWIN* p, RECT* tw)
    {
        SetDraw2(p, TexWindowWord(tw), 0);
    }

    void SetDrawArea(DR_AREA* p, RECT* r)
    {
        SetDraw2(p, CoordPairWord(kOpAreaStart, r->x, r->y, kAreaCoordMask, 10U),
                 CoordPairWord(kOpAreaEnd, r->x + r->w - 1, r->y + r->h - 1, kAreaCoordMask, 10U));
    }

    void SetDrawOffset(DR_OFFSET* p, std::uint16_t* ofs)
    {
        SetDraw2(p, CoordPairWord(kOpDrawOffset, ofs[0], ofs[1], 0x7FFU, 11U), 0);
    }

    void SetDrawMove(DR_MOVE* p, RECT* rect, int x, int y)
    {
        if (rect->w == 0 || rect->h == 0)
        {
            GpuSetLen(p, 0);
            return;
        }
        GpuSetLen(p, 5U);
        std::uint32_t* code = GpuPayloadWords(p);
        code[0] = Gp0Op(kOpClearCache);
        code[1] = Gp0Op(kOpVramCopy);
        code[2] = PackXY(rect->x, rect->y);
        code[3] = PackXY(x, y);
        code[4] = PackXY(rect->w, rect->h);
    }

#define DEF_PRIM(Name, Type, Words, Code)                                                          \
    void Name(Type* p)                                                                             \
    {                                                                                              \
        GpuSetPrim(p, Words, Code);                                                                \
    }
#define DEF_LINE(Name, Type, Words, Code)                                                          \
    void Name(Type* p)                                                                             \
    {                                                                                              \
        GpuSetLine(p, Words, Code);                                                                \
    }

    DEF_PRIM(SetPolyF3, POLY_F3, 4U, 0x20U)
    DEF_PRIM(SetPolyFT3, POLY_FT3, 7U, 0x24U)
    DEF_PRIM(SetPolyG3, POLY_G3, 6U, 0x30U)
    DEF_PRIM(SetPolyGT3, POLY_GT3, 9U, 0x34U)
    DEF_PRIM(SetPolyF4, POLY_F4, 5U, 0x28U)
    DEF_PRIM(SetPolyFT4, POLY_FT4, 9U, 0x2CU)
    DEF_PRIM(SetPolyG4, POLY_G4, 8U, 0x38U)
    DEF_PRIM(SetPolyGT4, POLY_GT4, 12U, 0x3CU)
    DEF_PRIM(SetSprt8, SPRT_8, 3U, 0x74U)
    DEF_PRIM(SetSprt16, SPRT_16, 3U, 0x7CU)
    DEF_PRIM(SetSprt, SPRT, 4U, 0x64U)
    DEF_PRIM(SetTile1, TILE_1, 2U, 0x68U)
    DEF_PRIM(SetTile8, TILE_8, 2U, 0x70U)
    DEF_PRIM(SetTile16, TILE_16, 2U, 0x78U)
    DEF_PRIM(SetTile, TILE, 3U, 0x60U)
    DEF_PRIM(SetLineF2, LINE_F2, 3U, 0x40U)
    DEF_PRIM(SetLineG2, LINE_G2, 4U, 0x50U)
    DEF_LINE(SetLineF3, LINE_F3, 5U, 0x48U)
    DEF_LINE(SetLineG3, LINE_G3, 7U, 0x58U)
    DEF_LINE(SetLineF4, LINE_F4, 6U, 0x4CU)
    DEF_LINE(SetLineG4, LINE_G4, 9U, 0x5CU)

#undef DEF_PRIM
#undef DEF_LINE

    void SetSemiTrans(void* p, int abe)
    {
        SetCodeFlag(p, 0x02U, abe);
    }

    void SetShadeTex(void* p, int tge)
    {
        SetCodeFlag(p, 0x01U, tge);
    }
}
// NOLINTEND(readability-identifier-naming,bugprone-macro-parentheses)
