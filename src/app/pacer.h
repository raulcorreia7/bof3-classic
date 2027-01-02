#pragma once

#include "console/kernel/vsync.h"
#include "platform/platform.h"
#include "runtime/machine.h"

#include <algorithm>
#include <chrono>
#include <cstdint>

namespace classic
{

struct PacedTick
{
    unsigned vblanks = 0U;
    bool paused = false;
    std::int64_t period_ns = 0;
    std::int64_t time_to_next_ns = 0;
    std::int64_t tick_start_ns = 0;
};

class PacedLoop
{
public:
    static constexpr unsigned max_batch_v_blanks = 4U;
    static constexpr std::int64_t max_catchup_ns = 100'000'000LL;
    static constexpr std::int64_t background_sleep_ns = 50'000'000LL;

    [[nodiscard]] static std::int64_t NowNs() noexcept
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }

    void ResetClock() noexcept
    {
        accum_ns_ = 0;
        first_frame_ = true;
        prev_ns_ = 0;
    }

    [[nodiscard]] PacedTick BeginTick(host::Platform& platform, bool is_pal,
                                      std::int64_t now_ns = NowNs()) noexcept
    {
        PacedTick out{};
        if (platform.IsPaused())
        {
            platform.SleepNs(background_sleep_ns);
            ResetClock();
            out.paused = true;
            return out;
        }
        if (platform.ConsumeClockReset())
        {
            ResetClock();
        }
        out.period_ns =
            static_cast<std::int64_t>(is_pal ? psx::pal_period_ns : psx::ntsc_period_ns);
        out.tick_start_ns = now_ns;
        const std::int64_t dt_ns =
            first_frame_ ? out.period_ns : std::max<std::int64_t>(0, now_ns - prev_ns_);
        prev_ns_ = now_ns;
        first_frame_ = false;

        accum_ns_ = std::min(accum_ns_ + dt_ns, max_catchup_ns);
        if (accum_ns_ >= out.period_ns)
        {
            const auto whole = static_cast<unsigned>(accum_ns_ / out.period_ns);
            out.vblanks = std::clamp(whole, 1U, max_batch_v_blanks);
            accum_ns_ -= static_cast<std::int64_t>(out.vblanks) * out.period_ns;
            if (accum_ns_ >= out.period_ns)
            {
                accum_ns_ %= out.period_ns;
            }
            out.time_to_next_ns = out.period_ns - accum_ns_;
        }
        else
        {
            out.time_to_next_ns = out.period_ns - accum_ns_;
            if (!platform.IsDriverVsyncActive() && out.time_to_next_ns > 0)
            {
                platform.SleepNs(out.time_to_next_ns);
            }
        }
        return out;
    }

    void EndTick(host::Platform& platform, const PacedTick& tick, bool flush = true,
                 std::int64_t end_now_ns = -1)
    {
        platform.Present(flush);
        if (platform.IsDriverVsyncActive())
        {
            return;
        }
        const std::int64_t actual_now = end_now_ns >= 0 ? end_now_ns : NowNs();
        const std::int64_t spent_ns = std::max<std::int64_t>(0, actual_now - tick.tick_start_ns);
        const std::int64_t sleep_ns =
            std::clamp<std::int64_t>(tick.time_to_next_ns - spent_ns, 0, tick.period_ns);
        if (sleep_ns > 0)
        {
            platform.SleepNs(sleep_ns);
        }
    }

private:
    bool first_frame_ = true;
    std::int64_t accum_ns_ = 0;
    std::int64_t prev_ns_ = 0;
};

enum class StepPresent : std::uint8_t
{
    Skip,
    Present,
    PresentNoFlush,
};

class Session
{
public:
    Session(machine::Machine& machine, host::Platform& platform) noexcept
        : machine_(machine), platform_(platform)
    {
    }

    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    machine::VBlankStep StepVBlank(StepPresent present = StepPresent::Present)
    {
        const machine::VBlankStep step = machine_.RunVBlank({.port1 = platform_.PollPad1()});
        if (step.running)
        {
            platform_.PushAudio(machine_.Audio());
        }
        if (present != StepPresent::Skip)
        {
            platform_.Present(present == StepPresent::Present);
        }
        return step;
    }

    bool Tick(std::int64_t now_ns = -1)
    {
        if (!platform_.PumpFrame())
        {
            return false;
        }
        const bool deterministic = now_ns >= 0;
        const std::int64_t start_ns = deterministic ? now_ns : PacedLoop::NowNs();
        const PacedTick tick = loop_.BeginTick(platform_, psx::IsPalVideoMode(), start_ns);
        if (tick.paused || tick.vblanks == 0U)
        {
            return true;
        }
        bool running = true;
        for (unsigned i = 0U; i < tick.vblanks && running; ++i)
        {
            running = StepVBlank(StepPresent::Skip).running;
        }
        loop_.EndTick(platform_, tick, true, deterministic ? start_ns : -1);
        return running;
    }

    void Run()
    {
        while (Tick())
        {
        }
    }

    void ResetClock() noexcept { loop_.ResetClock(); }

private:
    machine::Machine& machine_;
    host::Platform& platform_;
    PacedLoop loop_;
};

}
