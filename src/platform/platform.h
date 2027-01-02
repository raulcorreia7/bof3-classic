#pragma once

#include "console/gpu/video.h"
#include "platform/input/pad_input.h"
#include "platform/video/video.h"

#include <chrono>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <thread>

namespace host
{

struct PlatformConfig
{
    std::string title;
    RendererMode renderer = RendererMode::Auto;
    PadSettings pad{};
    bool fullscreen = false;
    bool gpu_debug = false;
};

class Platform
{
public:
    virtual ~Platform() = default;

    [[nodiscard]] virtual psx::Video& Video() noexcept = 0;
    [[nodiscard]] virtual bool PumpFrame() = 0;
    [[nodiscard]] virtual std::uint16_t PollPad1() = 0;
    virtual void PushAudio(std::span<const std::int16_t> stereo_s16) = 0;
    virtual void Present(bool flush = true) = 0;

    [[nodiscard]] virtual std::string_view RendererName() const noexcept { return {}; }

    [[nodiscard]] virtual bool IsDriverVsyncActive() const noexcept { return false; }

    [[nodiscard]] virtual bool IsPaused() const noexcept { return false; }

    [[nodiscard]] virtual bool ConsumeClockReset() noexcept { return false; }

    virtual void SleepNs(std::int64_t ns) noexcept
    {
        if (ns > 0)
        {
            std::this_thread::sleep_for(std::chrono::nanoseconds(ns));
        }
    }
};

}
