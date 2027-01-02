#pragma once

#include "base/bits.h"
#include "console/gpu/video.h"
#include "platform/video/video.h"

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <vector>

namespace host
{

class PsxRasterizer : public psx::Video
{
public:
    PsxRasterizer();

    void Present(bool /*flush*/ = true) override {}

    [[nodiscard]] std::string_view RendererName() const noexcept override { return "software"; }

    void Reset() override;
    void HardReset() override;

    void DisplayEnable(bool on) override { frame_.display_on = on; }

    void DisplayArea(unsigned int x, unsigned int y) override
    {
        frame_.display_x = static_cast<int>(x & 1023U);
        frame_.display_y = static_cast<int>(y & 511U);
    }

    void DisplayHorizontalRange(unsigned int start, unsigned int end) override
    {
        horizontal_ = end > start ? static_cast<int>((end - start) / 10U) : 256;
    }

    void DisplayVerticalRange(unsigned int start, unsigned int end) override
    {
        vertical_ = end > start ? static_cast<int>(end - start) : 240;
    }

    void SetDisplayMode(const psx::VideoDisplayMode& mode) override;
    void SetTexpageMode(const psx::VideoTexpageMode& mode) override;
    void SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                          unsigned int off_y) override;

    void SetAreaStart(int x, int y) override
    {
        left_ = std::max(0, x);
        top_ = std::max(0, y);
    }

    void SetAreaEnd(int x, int y) override
    {
        right_ = std::min(static_cast<int>(psx::canonical_vram_width) - 1, x);
        bottom_ = std::min(static_cast<int>(psx::canonical_vram_height) - 1, y);
    }

    void SetOffset(int x, int y) override
    {
        offset_x_ = core::SignExtend<11U>(static_cast<std::uint32_t>(x));
        offset_y_ = core::SignExtend<11U>(static_cast<std::uint32_t>(y));
    }

    void SetMask(int set_mask, int check_mask) override
    {
        set_mask_ = set_mask != 0 ? 0x8000 : 0;
        check_mask_ = check_mask != 0 ? 0x8000 : 0;
    }

    void ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                    std::uint8_t b) override;
    void LoadImage(const psx::VideoRect& rect, const std::uint32_t* pixels) override;
    void StoreImage(const psx::VideoRect& rect, std::uint32_t* pixels) override;
    void MoveImage(const psx::VideoRect& rect, unsigned int dst_x, unsigned int dst_y) override;
    int PushPrim(const std::uint32_t* packets, int max_len) override;

    void FlushBuffer() override {}

    [[nodiscard]] psx::FrameInfo GetFrameInfo() const override { return frame_; }

    void ScanoutXrgb8888(std::uint32_t* dst, int pitch_bytes) const noexcept;

    [[nodiscard]] float DisplayAspect() const noexcept
    {
        return ConsoleDisplayAspect(horizontal_, vertical_, pal_);
    }

private:
    std::vector<std::uint16_t> vram_;
    psx::FrameInfo frame_{};
    int horizontal_ = 256;
    int vertical_ = 240;
    bool pal_ = false;
    int left_ = 0;
    int top_ = 0;
    int right_ = static_cast<int>(psx::canonical_vram_width) - 1;
    int bottom_ = static_cast<int>(psx::canonical_vram_height) - 1;
    int offset_x_ = 0;
    int offset_y_ = 0;
    int set_mask_ = 0;
    int check_mask_ = 0;
    int page_ = 0;
    int keep_u_ = 255;
    int keep_v_ = 255;
    int set_u_ = 0;
    int set_v_ = 0;
    bool flip_x_ = false;
    bool flip_y_ = false;
    bool dither_ = false;
};

}
