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
    static constexpr unsigned kMaxBatchVBlanks = 4U;
    static constexpr std::int64_t kMaxCatchupNs = 100'000'000LL;
    static constexpr std::int64_t kBackgroundSleepNs = 50'000'000LL;

    [[nodiscard]] static std::int64_t NowNs() noexcept
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }

    void ResetClock() noexcept
    {
        m_accum_ns = 0;
        m_first_frame = true;
        m_prev_ns = 0;
    }

    [[nodiscard]] PacedTick BeginTick(host::IPlatform& platform, bool is_pal,
                                      std::int64_t now_ns = NowNs()) noexcept
    {
        PacedTick out{};
        if (platform.IsPaused())
        {
            platform.SleepNs(kBackgroundSleepNs);
            ResetClock();
            out.paused = true;
            return out;
        }
        if (platform.ConsumeClockReset())
        {
            ResetClock();
        }
        out.period_ns = static_cast<std::int64_t>(is_pal ? psx::kPalPeriodNs : psx::kNtscPeriodNs);
        out.tick_start_ns = now_ns;
        const std::int64_t dt_ns =
            m_first_frame ? out.period_ns : std::max<std::int64_t>(0, now_ns - m_prev_ns);
        m_prev_ns = now_ns;
        m_first_frame = false;

        m_accum_ns = std::min(m_accum_ns + dt_ns, kMaxCatchupNs);
        if (m_accum_ns >= out.period_ns)
        {
            const auto whole = static_cast<unsigned>(m_accum_ns / out.period_ns);
            out.vblanks = std::clamp(whole, 1U, kMaxBatchVBlanks);
            m_accum_ns -= static_cast<std::int64_t>(out.vblanks) * out.period_ns;
            if (m_accum_ns >= out.period_ns)
            {
                m_accum_ns %= out.period_ns;
            }
            out.time_to_next_ns = out.period_ns - m_accum_ns;
        }
        else
        {
            out.time_to_next_ns = out.period_ns - m_accum_ns;
            if (!platform.IsDriverVsyncActive() && out.time_to_next_ns > 0)
            {
                platform.SleepNs(out.time_to_next_ns);
            }
        }
        return out;
    }

    void EndTick(host::IPlatform& platform, const PacedTick& tick, bool flush = true,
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
    bool m_first_frame = true;
    std::int64_t m_accum_ns = 0;
    std::int64_t m_prev_ns = 0;
};

class Session
{
public:
    Session(machine::Machine& machine, host::IPlatform& platform) noexcept
        : m_machine(machine), m_platform(platform)
    {
    }

    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    machine::VBlankStep StepVBlank(bool present = true, bool flush = true)
    {
        const machine::VBlankStep step = m_machine.RunVBlank({.port1 = m_platform.PollPad1()});
        if (step.running)
        {
            m_platform.PushAudio(m_machine.Audio());
        }
        if (present)
        {
            m_platform.Present(flush);
        }
        return step;
    }

    bool Tick(std::int64_t now_ns = -1)
    {
        if (!m_platform.PumpFrame())
        {
            return false;
        }
        const bool deterministic = now_ns >= 0;
        const std::int64_t start_ns = deterministic ? now_ns : PacedLoop::NowNs();
        const PacedTick tick = m_loop.BeginTick(m_platform, psx::IsPalVideoMode(), start_ns);
        if (tick.paused || tick.vblanks == 0U)
        {
            return true;
        }
        bool running = true;
        for (unsigned i = 0U; i < tick.vblanks && running; ++i)
        {
            running = StepVBlank(false).running;
        }
        m_loop.EndTick(m_platform, tick, true, deterministic ? start_ns : -1);
        return running;
    }

    void Run()
    {
        while (Tick())
        {
        }
    }

    void ResetClock() noexcept { m_loop.ResetClock(); }

private:
    machine::Machine& m_machine;
    host::IPlatform& m_platform;
    PacedLoop m_loop;
};

}
