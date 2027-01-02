#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace psx
{

inline constexpr std::size_t canonical_vram_width = 1024U;
inline constexpr std::size_t canonical_vram_height = 512U;
inline constexpr int retail_viewport_width = 320;

struct FrameInfo
{
    int display_x = 0;
    int display_y = 0;
    int display_w = retail_viewport_width;
    int display_h = 240;
    bool color_24bit = false;
    bool display_on = false;
};

struct VideoTexpageMode
{
    std::uint32_t tex_x = 0;
    std::uint32_t tex_y = 0;
    std::uint32_t semi_transparency = 0;
    std::uint32_t bpp = 0;
    std::uint32_t dither = 0;
    std::uint32_t dfe = 0;
    std::uint32_t tex_y_extra_vram = 0;
    std::uint32_t tex_flip_x = 0;
    std::uint32_t tex_flip_y = 0;
};

struct VideoDisplayMode
{
    unsigned int horizontal_resolution = 0;
    unsigned int vertical_resolution = 0;
    unsigned int pal = 0;
    unsigned int rgb24 = 0;
    unsigned int interlaced = 0;
    unsigned int horizontal_resolution_384 = 0;
    unsigned int reversed = 0;
};

struct VideoRect
{
    std::int16_t x = 0;
    std::int16_t y = 0;
    std::int16_t w = 0;
    std::int16_t h = 0;
};

void ResetGpuGlobals() noexcept;

class Video
{
public:
    virtual ~Video() = default;

    virtual void Reset() = 0;
    virtual void HardReset() = 0;
    virtual void DisplayEnable(bool on) = 0;
    virtual void DisplayArea(unsigned int x, unsigned int y) = 0;
    virtual void DisplayHorizontalRange(unsigned int start, unsigned int end) = 0;
    virtual void DisplayVerticalRange(unsigned int start, unsigned int end) = 0;
    virtual void SetDisplayMode(const VideoDisplayMode& mode) = 0;
    virtual void SetTexpageMode(const VideoTexpageMode& mode) = 0;
    virtual void SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                                  unsigned int off_y) = 0;
    virtual void SetAreaStart(int x, int y) = 0;
    virtual void SetAreaEnd(int x, int y) = 0;
    virtual void SetOffset(int x, int y) = 0;
    virtual void SetMask(int set_mask, int check_mask) = 0;
    virtual void ClearImage(const VideoRect& rect, std::uint8_t r, std::uint8_t g,
                            std::uint8_t b) = 0;
    virtual void LoadImage(const VideoRect& rect, const std::uint32_t* pixels) = 0;
    virtual void StoreImage(const VideoRect& rect, std::uint32_t* pixels) = 0;
    virtual void MoveImage(const VideoRect& rect, unsigned int dst_x, unsigned int dst_y) = 0;
    virtual int PushPrim(const std::uint32_t* packets, int max_len) = 0;
    virtual void FlushBuffer() = 0;

    [[nodiscard]] virtual FrameInfo GetFrameInfo() const = 0;

    virtual void Present(bool /*flush*/ = true) {}

    [[nodiscard]] virtual bool NeedsQuit() const noexcept { return false; }

    [[nodiscard]] virtual std::string_view RendererName() const noexcept { return {}; }

    [[nodiscard]] virtual bool IsDriverVsyncActive() const noexcept { return false; }

    virtual void OnSurfaceLost() {}

    virtual void OnSurfaceRestored() {}
};

[[nodiscard]] Video* ActiveVideo() noexcept;
Video* SetActiveVideo(Video* video) noexcept;

}
