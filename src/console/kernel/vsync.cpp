#include "console/kernel/vsync.h"

#include "console/bus/console.h"
#include "console/kernel/kernel.h"
#include "console/psyq/_backend.h"
#include "console/psyq/kernel.h"
#include "console/psyq/libetc.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void PsxBackend_KernelPoll(void);
    void PsxBackend_KernelVBlank(void);
    void PsxBackend_PadsGet(int port, char* dst, int len);
    int PsxBackend_InitPad(char* buf_a, int len_a, char* buf_b, int len_b);
}

// NOLINTEND(readability-identifier-naming)

namespace psx
{
namespace
{
constexpr std::uint32_t kEventSlotMask = 0xFFFFU;

constexpr std::uint32_t kSystemClockHz = 33868800U;
constexpr std::uint32_t kSystemClockDiv8 = 8U;
constexpr std::uint32_t kDotClockHz = 6711647U;
constexpr std::uint32_t kHBlankNtscHz = 15734U;
constexpr std::uint32_t kHBlankPalHz = 15625U;
constexpr std::uint32_t kMinPeriodUs = 32U;
constexpr std::int32_t kMaxCatchupUs = 200000;
constexpr std::uint64_t kPalVBlankUs = 20000U;
constexpr std::uint64_t kNtscVBlankUsNum = 1001000U;
constexpr std::uint64_t kNtscVBlankUsDen = 60U;
constexpr std::uint32_t kScaleBase = 15625U;
constexpr std::uint32_t kScaleShift = 64U;
constexpr std::uint32_t kDefaultTarget = 0x10000U;

constexpr int kIrqVBlank = 0;
constexpr int kIrqDma = 3;
constexpr int kIrqRCnt0 = 4;
constexpr int kIrqRCnt2 = 6;

constexpr int kBaseHBlankLine = 0x20;
constexpr int kHBlankStep = 0x10;
constexpr int kMaxIdleHBlankLine = 0xC0;
constexpr std::uint64_t kNtscGpuCyclesPerHBlank = 3413ULL;
constexpr std::uint64_t kPalGpuCyclesPerHBlank = 3406ULL;
constexpr int kNtscMaxHBlankLine = 262;
constexpr int kPalMaxHBlankLine = 313;

bool IsDue(std::uint32_t deadline_us, std::uint32_t now_us)
{
    return static_cast<std::int32_t>(now_us - deadline_us) >= 0;
}

}

int EventKernel::NextRand() noexcept
{
    constexpr std::uint32_t kRandMult = 1103515245U;
    constexpr std::uint32_t kRandInc = 12345U;
    constexpr unsigned kRandShift = 16U;
    constexpr std::uint32_t kRandMask = 0x7FFFU;
    m_rand_seed = (m_rand_seed * kRandMult) + kRandInc;
    return static_cast<int>((m_rand_seed >> kRandShift) & kRandMask);
}

bool EventKernel::IsPal() const noexcept
{
    return m_video_mode != nullptr && m_video_mode() == MODE_PAL;
}

std::uint32_t EventKernel::NowUs() const
{
    const bool pal = m_video_mode != nullptr && m_video_mode() == MODE_PAL;
    return static_cast<std::uint32_t>(pal ? m_vsync_count * kPalVBlankUs
                                          : m_vsync_count * kNtscVBlankUsNum / kNtscVBlankUsDen);
}

void EventKernel::Reset()
{
    const VideoModeFn saved_video = m_video_mode;
    *this = EventKernel{};
    m_video_mode = saved_video;
}

void EventKernel::ResetVSyncState()
{
    m_vsync_count = 0;
    m_gpu_cycles_in_vblank = 0;
    m_pending_vblanks = 0;
    m_hblank_queries = 0;
}

void EventKernel::ConsumeOneVBlank() noexcept
{
    ++m_vsync_count;
    m_gpu_cycles_in_vblank = 0;
    m_hblank_queries = 0;
    if (m_pending_vblanks > 0)
    {
        --m_pending_vblanks;
    }
}

void EventKernel::NoteGpuCycles(std::uint32_t cycles) noexcept
{
    m_gpu_cycles_in_vblank += cycles;
}

int EventKernel::SyntheticHBlank() noexcept
{
    const bool pal = m_video_mode != nullptr && m_video_mode() == MODE_PAL;
    const std::uint64_t per_line = pal ? kPalGpuCyclesPerHBlank : kNtscGpuCyclesPerHBlank;
    const int max_line = pal ? kPalMaxHBlankLine : kNtscMaxHBlankLine;
    const int poll_line =
        std::min(kBaseHBlankLine + (m_hblank_queries * kHBlankStep), kMaxIdleHBlankLine);
    ++m_hblank_queries;
    const std::uint64_t gpu_lines = std::min<std::uint64_t>(m_gpu_cycles_in_vblank / per_line,
                                                            static_cast<std::uint64_t>(max_line));
    return std::min(poll_line + static_cast<int>(gpu_lines), max_line);
}

void EventKernel::SetPadBuffers(char* buf_a, int len_a, char* buf_b, int len_b) noexcept
{
    m_pad_buffers = {buf_a, buf_b};
    m_pad_lens = {len_a, len_b};
}

EventKernel::EventSlot* EventKernel::EventAt(std::int32_t event)
{
    const auto slot = static_cast<std::size_t>(static_cast<std::uint32_t>(event) & kEventSlotMask);
    return slot < kEventCount ? &m_events[slot] : nullptr;
}

std::int32_t EventKernel::SetEventStatus(std::int32_t event, std::int32_t status)
{
    EventSlot* ev = EventAt(event);
    if (ev == nullptr)
    {
        return 0;
    }
    if (ev->status != EvStUNUSED)
    {
        ev->status = status;
    }
    return 1;
}

void EventKernel::DeliverNow(std::uint32_t desc, std::uint32_t spec)
{
    for (EventSlot& ev : m_events)
    {
        if (ev.status != EvStACTIVE || ev.desc != desc || ev.spec != spec)
        {
            continue;
        }
        if (ev.mode == EvMdNOINTR)
        {
            ev.status = EvStALREADY;
        }
        else if (ev.mode == EvMdINTR && ev.handler != nullptr)
        {
            ev.handler();
        }
    }
}

void EventKernel::DispatchDmaCallbacks()
{
    const unsigned completed = m_dma_pending;
    m_dma_pending = 0;
    for (std::size_t i = 0; i < kDmaChCount; ++i)
    {
        const CallbackFn cb = m_dma_callbacks[i];
        if (((completed & (1U << i)) != 0U) && cb != nullptr)
        {
            cb();
        }
    }
}

void EventKernel::ServiceLine(int line)
{
    m_irq_latched &= ~(1U << static_cast<unsigned>(line));
    if (line == kIrqVBlank)
    {
        DeliverNow(RCntCNT3, EvSpINT);
        DeliverNow(HwVBLANK, EvSpTRAP);
    }
    else if (line >= kIrqRCnt0 && line <= kIrqRCnt2)
    {
        DeliverNow(RCntCNT0 + static_cast<std::uint32_t>(line - kIrqRCnt0), EvSpINT);
    }
    else if (line == kIrqDma)
    {
        DispatchDmaCallbacks();
    }
    const auto idx = static_cast<std::size_t>(line);
    const CallbackFn cb =
        (line == kIrqVBlank && m_default_vsync_dispatch) ? m_vsync_callback : m_irq_callbacks[idx];
    if (cb != nullptr)
    {
        cb();
    }
}

void EventKernel::ServicePending()
{
    if (m_in_interrupt || m_in_critical_section)
    {
        return;
    }
    m_in_interrupt = true;
    for (;;)
    {
        if (const unsigned ready = m_irq_latched & m_irq_mask; ready != 0U)
        {
            int line = 0;
            while ((ready & (1U << static_cast<unsigned>(line))) == 0U)
            {
                ++line;
            }
            ServiceLine(line);
        }
        else if (m_pending_len > 0U)
        {
            const PendingEvent ev = m_pending[0];
            --m_pending_len;
            std::move(m_pending.begin() + 1,
                      m_pending.begin() + static_cast<std::ptrdiff_t>(m_pending_len + 1U),
                      m_pending.begin());
            DeliverNow(ev.desc, ev.spec);
        }
        else
        {
            break;
        }
    }
    m_in_interrupt = false;
}

std::uint32_t EventKernel::CounterClock(std::size_t index, std::int32_t mode) const
{
    if ((mode & RCntMdSC) != 0)
    {
        return kSystemClockHz;
    }
    if (index == 0U)
    {
        return kDotClockHz;
    }
    if (index == 1U)
    {
        const bool pal = (m_video_mode != nullptr && m_video_mode() == MODE_PAL);
        return pal ? kHBlankPalHz : kHBlankNtscHz;
    }
    return kSystemClockHz / kSystemClockDiv8;
}

void EventKernel::ServiceSingleTimer(std::size_t idx, std::uint32_t now)
{
    RootCounter& c = m_counters[idx];
    if (c.period_us == 0U || !c.irq)
    {
        return;
    }
    const int line = kIrqRCnt0 + static_cast<int>(idx);
    const unsigned bit = 1U << static_cast<unsigned>(line);
    if (static_cast<std::int32_t>(now - c.next_us) > kMaxCatchupUs)
    {
        c.last_us = now;
        c.next_us = now + c.period_us;
        c.frac_acc = 0;
    }
    while (IsDue(c.next_us, now))
    {
        c.last_us = c.next_us;
        c.next_us += c.period_us;
        c.frac_acc += c.period_frac;
        if (c.frac_acc >= c.clock_hz)
        {
            c.frac_acc -= c.clock_hz;
            ++c.next_us;
        }
        if ((m_irq_mask & bit) != 0U)
        {
            ServiceLine(line);
        }
        else
        {
            m_irq_latched |= bit;
        }
    }
}

void EventKernel::ServiceTimers()
{
    if (!m_any_timer_active || m_in_interrupt || m_in_critical_section)
    {
        return;
    }
    const std::uint32_t now = NowUs();
    m_in_interrupt = true;
    for (std::size_t i = 0; i < kCounterCount; ++i)
    {
        ServiceSingleTimer(i, now);
    }
    m_in_interrupt = false;
    ServicePending();
}

void EventKernel::DmaComplete(int channel)
{
    if (channel < 0 || std::cmp_greater_equal(channel, kDmaChCount))
    {
        return;
    }
    if (m_dma_callbacks[static_cast<std::size_t>(channel)] != nullptr)
    {
        m_dma_pending |= 1U << static_cast<unsigned>(channel);
        m_irq_latched |= 1U << kIrqDma;
        ServicePending();
    }
}

void* EventKernel::DmaCallback(int channel, CallbackFn callback)
{
    if (channel < 0 || std::cmp_greater_equal(channel, kDmaChCount))
    {
        return nullptr;
    }
    const auto idx = static_cast<std::size_t>(channel);
    const CallbackFn prev = m_dma_callbacks[idx];
    m_dma_callbacks[idx] = callback;
    if (callback == nullptr)
    {
        m_dma_pending &= ~(1U << static_cast<unsigned>(channel));
        if (m_dma_pending == 0U)
        {
            m_irq_latched &= ~(1U << kIrqDma);
        }
    }
    const bool any_dma =
        std::ranges::any_of(m_dma_callbacks, [](CallbackFn fn) { return fn != nullptr; });
    unsigned& mask = m_callbacks_running ? m_irq_mask : m_irq_saved_mask;
    if (any_dma || m_irq_callbacks[kIrqDma] != nullptr)
    {
        mask |= 1U << kIrqDma;
    }
    else
    {
        mask &= ~(1U << kIrqDma);
    }
    ServicePending();
    return reinterpret_cast<void*>(prev);
}

void EventKernel::Raise(std::uint32_t desc, std::uint32_t spec)
{
    if (m_pending_len < kPendingCap)
    {
        m_pending[m_pending_len++] = PendingEvent{.desc = desc, .spec = spec};
    }
    ServicePending();
}

void EventKernel::Poll()
{
    ServiceTimers();
}

void EventKernel::VBlank()
{
    ServiceTimers();
    m_irq_latched |= 1U << kIrqVBlank;
    ServicePending();
}

void EventKernel::ExitCriticalSection()
{
    if (!m_in_critical_section)
    {
        return;
    }
    m_in_critical_section = false;
    ServicePending();
}

std::int32_t EventKernel::OpenEvent(std::uint32_t desc, std::uint32_t spec, std::int32_t mode,
                                    EventHandlerFn func)
{
    for (std::size_t i = 0; i < kEventCount; ++i)
    {
        EventSlot& ev = m_events[i];
        if (ev.status == EvStUNUSED)
        {
            ev.desc = desc;
            ev.spec = spec;
            ev.mode = mode;
            ev.handler = func;
            ev.status = EvStWAIT;
            return static_cast<std::int32_t>(DescEv | static_cast<std::uint32_t>(i));
        }
    }
    return -1;
}

std::int32_t EventKernel::CloseEvent(std::int32_t event)
{
    EventSlot* ev = EventAt(event);
    if (ev == nullptr)
    {
        return 0;
    }
    ev->status = EvStUNUSED;
    return 1;
}

std::int32_t EventKernel::EnableEvent(std::int32_t event)
{
    return SetEventStatus(event, EvStACTIVE);
}

std::int32_t EventKernel::DisableEvent(std::int32_t event)
{
    return SetEventStatus(event, EvStWAIT);
}

std::int32_t EventKernel::TestEvent(std::int32_t event)
{
    EventSlot* ev = EventAt(event);
    if (ev == nullptr)
    {
        return 0;
    }
    if (ev->status == EvStALREADY)
    {
        ev->status = EvStACTIVE;
        return 1;
    }
    ServiceTimers();
    if (ev->status == EvStALREADY)
    {
        ev->status = EvStACTIVE;
        return 1;
    }
    return 0;
}

std::int32_t EventKernel::WaitEvent(std::int32_t event)
{
    EventSlot* ev = EventAt(event);
    if (ev == nullptr)
    {
        return 0;
    }
    if (ev->status == EvStALREADY)
    {
        ev->status = EvStACTIVE;
        return 1;
    }
    if (ev->status != EvStACTIVE)
    {
        return 0;
    }
    const bool was_crit = m_in_critical_section;
    if (was_crit)
    {
        ExitCriticalSection();
    }
    ServiceTimers();
    const std::int32_t ret = (ev->status == EvStALREADY) ? (ev->status = EvStACTIVE, 1) : 0;
    if (was_crit)
    {
        EnterCriticalSection();
    }
    return ret;
}

void EventKernel::DeliverEvent(std::uint32_t ev1, std::uint32_t ev2)
{
    DeliverNow(ev1, ev2);
}

std::int32_t EventKernel::SetRCnt(std::int32_t spec, std::uint16_t target, std::int32_t mode)
{
    const auto idx = static_cast<std::size_t>(static_cast<unsigned>(spec) & kEventSlotMask);
    if (idx >= kCounterCount)
    {
        return 0;
    }
    RootCounter& c = m_counters[idx];
    const std::uint32_t clock = CounterClock(idx, mode);
    const std::uint32_t effective_target = target != 0U ? target : kDefaultTarget;
    const std::uint32_t scaled = effective_target * kScaleBase;
    const std::uint32_t rem = (scaled % clock) * kScaleShift;
    c.clock_hz = clock;
    c.period_us = ((scaled / clock) * kScaleShift) + (rem / clock);
    c.period_frac = rem % clock;
    if (c.period_us < kMinPeriodUs)
    {
        c.period_us = kMinPeriodUs;
        c.period_frac = 0;
    }
    c.irq = (mode & RCntMdINTR) != 0;
    const std::uint32_t now_us = NowUs();
    c.last_us = now_us;
    c.next_us = now_us + c.period_us;
    c.frac_acc = 0;
    m_any_timer_active = true;
    return 1;
}

std::int32_t EventKernel::ResetRCnt(std::int32_t spec)
{
    const auto idx = static_cast<std::size_t>(static_cast<unsigned>(spec) & kEventSlotMask);
    if (idx >= kCounterCount)
    {
        return 0;
    }
    RootCounter& c = m_counters[idx];
    const std::uint32_t now_us = NowUs();
    c.last_us = now_us;
    c.next_us = now_us + c.period_us;
    c.frac_acc = 0;
    return 1;
}

std::intptr_t EventKernel::VSyncCallback(CallbackFn f)
{
    return reinterpret_cast<std::intptr_t>(std::exchange(m_vsync_callback, f));
}

void* EventKernel::InterruptCallback(int irq, CallbackFn cb)
{
    if (irq < 0 || irq >= kIrqCount)
    {
        return nullptr;
    }
    const auto idx = static_cast<std::size_t>(irq);
    const CallbackFn prev = std::exchange(m_irq_callbacks[idx], cb);
    if (irq == kIrqVBlank)
    {
        m_default_vsync_dispatch = false;
    }
    const unsigned bit = 1U << static_cast<unsigned>(irq);
    m_irq_mask = cb != nullptr ? (m_irq_mask | bit) : (m_irq_mask & ~bit);
    ServicePending();
    return reinterpret_cast<void*>(prev);
}

int EventKernel::ResetCallback()
{
    if (m_callbacks_running)
    {
        return 0;
    }
    m_irq_callbacks.fill(nullptr);
    m_vsync_callback = nullptr;
    m_dma_callbacks.fill(nullptr);
    m_dma_pending = 0;
    m_default_vsync_dispatch = true;
    m_irq_mask = 1U << kIrqVBlank;
    m_irq_latched = 0;
    m_callbacks_running = true;
    return 1;
}

int EventKernel::StopCallback()
{
    if (!m_callbacks_running)
    {
        return 0;
    }
    m_irq_saved_mask = m_irq_mask;
    m_irq_mask = 0;
    m_irq_latched = 0;
    m_dma_pending = 0;
    m_callbacks_running = false;
    return 1;
}

int EventKernel::RestartCallback()
{
    if (m_callbacks_running)
    {
        return 0;
    }
    m_irq_mask = m_irq_saved_mask;
    m_callbacks_running = true;
    ServicePending();
    return 1;
}

void ResetVSyncState()
{
    ActiveConsole()->events.ResetVSyncState();
}

std::uint64_t VSyncCount()
{
    return ActiveConsole()->events.VSyncCount();
}

int PendingVBlanks()
{
    return ActiveConsole()->events.PendingVBlanks();
}

void ConsumeOneVBlank()
{
    ActiveConsole()->events.ConsumeOneVBlank();
}

void NoteGpuCycles(std::uint32_t cycles) noexcept
{
    if (HasActiveConsole())
    {
        ActiveConsole()->events.NoteGpuCycles(cycles);
    }
}

void RefreshPadBuffers()
{
    const EventKernel& events = ActiveConsole()->events;
    for (std::size_t port = 0; port < EventKernel::kPadPortCount; ++port)
    {
        char* buf = events.PadBuffer(port);
        const int len = events.PadBufferLen(port);
        if (buf != nullptr && len > 0)
        {
            PsxBackend_PadsGet(static_cast<int>(port), buf, len);
        }
    }
}

void RunKernelVBlank()
{
    PsxBackend_KernelPoll();
    PsxBackend_KernelVBlank();
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    int InitPAD(char* buf_a, int len_a, char* buf_b, int len_b)
    {
        psx::ActiveConsole()->events.SetPadBuffers(buf_a, len_a, buf_b, len_b);
        return PsxBackend_InitPad(buf_a, len_a, buf_b, len_b);
    }

    int VSync(int mode)
    {
        psx::EventKernel& events = psx::ActiveConsole()->events;
        if (mode < 0)
        {
            return static_cast<int>(events.VSyncCount());
        }
        if (mode == 1)
        {
            return events.SyntheticHBlank();
        }
        PsxBackend_KernelPoll();
        const int hblank = events.SyntheticHBlank();
        events.SetPendingVBlanks(mode > 0 ? mode : 1);
        psx::YieldAtVSync();
        return hblank;
    }

    int PsxBackend_VideoVSync(int mode)
    {
        (void)mode;
        return 0;
    }

    void MyPadInit(int mode)
    {
        (void)mode;
    }

    void PsxBackend_PadsPoll(void) {}
}
// NOLINTEND(readability-identifier-naming)
