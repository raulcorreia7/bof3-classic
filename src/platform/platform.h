#pragma once

#include "console/gpu/video.h"
#include "platform/input/pad_input.h"
#include "platform/video/video.h"

#include <chrono>
#include <cstdint>
#include <memory>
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

class IPlatform
{
public:
    virtual ~IPlatform() = default;

    [[nodiscard]] virtual psx::IVideo& Video() noexcept = 0;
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

struct FrameView
{
    const std::uint32_t* xrgb8888 = nullptr;
    int width = 0;
    int height = 0;
    int stride_pixels = 0;
    float display_aspect = 4.0F / 3.0F;
    bool display_on = false;
};

class IGenericPort
{
public:
    virtual ~IGenericPort() = default;

    virtual void DrawFrame(const FrameView& frame) = 0;
    [[nodiscard]] virtual std::uint16_t PollInput() = 0;

    [[nodiscard]] virtual bool PumpEvents() { return true; }

    virtual void PushAudio(std::span<const std::int16_t> /*stereo_s16*/) {}

    virtual void SleepNs(std::int64_t ns) noexcept
    {
        if (ns > 0)
        {
            std::this_thread::sleep_for(std::chrono::nanoseconds(ns));
        }
    }

    [[nodiscard]] virtual bool IsVsyncActive() const noexcept { return false; }

    [[nodiscard]] virtual bool IsPaused() const noexcept { return false; }

    [[nodiscard]] virtual bool ConsumeClockReset() noexcept { return false; }

    [[nodiscard]] virtual std::string_view Name() const noexcept { return "generic"; }
};

[[nodiscard]] std::unique_ptr<IPlatform> CreateGenericPlatform(IGenericPort& port);

}
