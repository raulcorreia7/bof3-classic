#include "console/gpu/video.h"

#include "platform/platform.h"
#include "platform/video/psx_raster.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace host
{
namespace
{

class GenericPlatform final : public IPlatform
{
public:
    explicit GenericPlatform(IGenericPort& port) : m_port(port) { psx::SetActiveVideo(&m_raster); }

    ~GenericPlatform() override
    {
        if (psx::ActiveVideo() == &m_raster)
        {
            psx::SetActiveVideo(nullptr);
        }
    }

    GenericPlatform(const GenericPlatform&) = delete;
    GenericPlatform& operator=(const GenericPlatform&) = delete;

    [[nodiscard]] psx::IVideo& Video() noexcept override { return m_raster; }

    [[nodiscard]] bool PumpFrame() override { return m_port.PumpEvents(); }

    [[nodiscard]] std::uint16_t PollPad1() override { return m_port.PollInput(); }

    void PushAudio(std::span<const std::int16_t> stereo_s16) override
    {
        m_port.PushAudio(stereo_s16);
    }

    void Present(bool /*flush*/) override
    {
        const psx::FrameInfo info = m_raster.GetFrameInfo();
        if (info.display_on && info.display_w > 0 && info.display_h > 0)
        {
            const std::size_t count =
                static_cast<std::size_t>(info.display_w) * static_cast<std::size_t>(info.display_h);
            if (m_scanout.size() < count)
            {
                m_scanout.resize(count);
            }
            m_raster.ScanoutXrgb8888(m_scanout.data(),
                                     info.display_w * static_cast<int>(sizeof(std::uint32_t)));
            m_port.DrawFrame({
                .xrgb8888 = m_scanout.data(),
                .width = info.display_w,
                .height = info.display_h,
                .stride_pixels = info.display_w,
                .display_aspect = m_raster.DisplayAspect(),
                .display_on = true,
            });
            return;
        }
        m_port.DrawFrame({
            .xrgb8888 = nullptr,
            .width = info.display_w,
            .height = info.display_h,
            .stride_pixels = 0,
            .display_aspect = m_raster.DisplayAspect(),
            .display_on = false,
        });
    }

    [[nodiscard]] std::string_view RendererName() const noexcept override { return m_port.Name(); }

    [[nodiscard]] bool IsDriverVsyncActive() const noexcept override
    {
        return m_port.IsVsyncActive();
    }

    [[nodiscard]] bool IsPaused() const noexcept override { return m_port.IsPaused(); }

    [[nodiscard]] bool ConsumeClockReset() noexcept override { return m_port.ConsumeClockReset(); }

    void SleepNs(std::int64_t ns) noexcept override { m_port.SleepNs(ns); }

private:
    IGenericPort& m_port;
    PsxRasterizer m_raster;
    std::vector<std::uint32_t> m_scanout;
};

}

std::unique_ptr<IPlatform> CreateGenericPlatform(IGenericPort& port)
{
    return std::make_unique<GenericPlatform>(port);
}

}
