#pragma once

#include "console/gpu/video.h"

#include <array>
#include <cstdint>
#include <vector>

namespace host
{

class PsxRasterizer final : public psx::IVideo
{
public:
    PsxRasterizer();

    void Reset() override;
    void HardReset() override;

    void DisplayEnable(bool on) override { m_frame.display_on = on; }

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

    void FlushBuffer() override {}

    int ExequeSync() override { return 0; }

    [[nodiscard]] psx::FrameInfo GetFrameInfo() const override { return m_frame; }

    void ScanoutXrgb8888(std::uint32_t* dst, int pitch_bytes) const noexcept;
    [[nodiscard]] float DisplayAspect() const noexcept;

private:
    using Attributes = std::array<int, 5>;

    struct Vertex
    {
        int x = 0;
        int y = 0;
        Attributes attributes{};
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
        const std::uint16_t* vram = nullptr;
        const std::uint16_t* clut_row = nullptr;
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
    };

    [[nodiscard]] RasterState MakeRasterState(int clut) const noexcept;
    void WritePixel(int x, int y, std::uint16_t value) noexcept;
    void PlotLinePixel(int x, int y, const Attributes& attr, const Paint& paint,
                       const RasterState& st) noexcept;
    void DrawRect(Vertex a, int w, int h, const Paint& paint) noexcept;
    void DrawTriangle(Vertex a, Vertex b, Vertex c, const Paint& paint) noexcept;
    void DrawLine(Vertex a, Vertex b, const Paint& paint) noexcept;
    [[nodiscard]] std::uint32_t DisplayPixel24(int x, int y) const noexcept;

    std::vector<std::uint16_t> m_vram;
    psx::FrameInfo m_frame{};
    int m_horizontal = 256;
    int m_vertical = 240;
    bool m_pal = false;
    int m_left = 0;
    int m_top = 0;
    int m_right = 1023;
    int m_bottom = 511;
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
