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

class PsxRasterizer : public IHostVideo
{
public:
    PsxRasterizer();

    void Present(bool /*flush_pending*/ = true) override {}

    [[nodiscard]] std::string_view RendererName() const noexcept override { return "software"; }

    void Reset() override;
    void HardReset() override;

    void DisplayEnable(bool on) override { m_frame.display_on = on; }

    void DisplayArea(unsigned int x, unsigned int y) override
    {
        m_frame.display_x = static_cast<int>(x & 1023U);
        m_frame.display_y = static_cast<int>(y & 511U);
    }

    void DisplayHorizontalRange(unsigned int start, unsigned int end) override
    {
        m_horizontal = end > start ? static_cast<int>((end - start) / 10U) : 256;
    }

    void DisplayVerticalRange(unsigned int start, unsigned int end) override
    {
        m_vertical = end > start ? static_cast<int>(end - start) : 240;
    }

    void SetDisplayMode(const psx::VideoDisplayMode& mode) override;
    void SetTexpageMode(const psx::VideoTexpageMode& mode) override;
    void SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                          unsigned int off_y) override;

    void SetAreaStart(int x, int y) override
    {
        m_left = std::max(0, x);
        m_top = std::max(0, y);
    }

    void SetAreaEnd(int x, int y) override
    {
        m_right = std::min(static_cast<int>(psx::kCanonicalVramWidth) - 1, x);
        m_bottom = std::min(static_cast<int>(psx::kCanonicalVramHeight) - 1, y);
    }

    void SetOffset(int x, int y) override
    {
        m_offset_x = core::SignExtend<11U>(static_cast<std::uint32_t>(x));
        m_offset_y = core::SignExtend<11U>(static_cast<std::uint32_t>(y));
    }

    void SetMask(int set_mask, int check_mask) override
    {
        m_set_mask = set_mask != 0 ? 0x8000 : 0;
        m_check_mask = check_mask != 0 ? 0x8000 : 0;
    }

    void ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                    std::uint8_t b) override;
    void LoadImage(const psx::VideoRect& rect, const std::uint32_t* pixels) override;
    void StoreImage(const psx::VideoRect& rect, std::uint32_t* pixels) override;
    void MoveImage(const psx::VideoRect& rect, unsigned int dst_x, unsigned int dst_y) override;
    int PushPrim(const std::uint32_t* packets, int max_len) override;

    void FlushBuffer() override {}

    int ExequeSync() override { return 0; }

    [[nodiscard]] psx::FrameInfo GetFrameInfo() const override { return m_frame; }

    void ScanoutXrgb8888(std::uint32_t* dst, int pitch_bytes) const noexcept;

    [[nodiscard]] float DisplayAspect() const noexcept
    {
        return ConsoleDisplayAspect(m_horizontal, m_vertical, m_pal);
    }

private:
    std::vector<std::uint16_t> m_vram;
    psx::FrameInfo m_frame{};
    int m_horizontal = 256;
    int m_vertical = 240;
    bool m_pal = false;
    int m_left = 0;
    int m_top = 0;
    int m_right = static_cast<int>(psx::kCanonicalVramWidth) - 1;
    int m_bottom = static_cast<int>(psx::kCanonicalVramHeight) - 1;
    int m_offset_x = 0;
    int m_offset_y = 0;
    int m_set_mask = 0;
    int m_check_mask = 0;
    int m_page = 0;
    int m_keep_u = 255;
    int m_keep_v = 255;
    int m_set_u = 0;
    int m_set_v = 0;
    bool m_flip_x = false;
    bool m_flip_y = false;
    bool m_dither = false;
};

}
