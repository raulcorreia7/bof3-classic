#include "console/kernel/vsync.h"

#include "console/bus/console.h"
#include "console/kernel/kernel.h"
#include "console/psyq/_backend.h"
#include "console/psyq/kernel.h"
#include "console/psyq/libetc.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <utility>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void PsxBackend_PadsGet(int port, char* dst, int len);
    int PsxBackend_InitPad(char* buf_a, int len_a, char* buf_b, int len_b);
}
// NOLINTEND(readability-identifier-naming)

namespace psx
{
namespace
{
constexpr std::uint32_t event_slot_mask = 0xFFFFU;
constexpr std::uint32_t system_clock_hz = 33868800U;
constexpr int irq_v_blank = 0;
constexpr int irq_dma = 3;
constexpr int irq_r_cnt0 = 4;
constexpr int irq_r_cnt2 = 6;

bool ConsumeAlready(auto* ev) noexcept
{
    if (ev->status != EvStALREADY)
    {
        return false;
    }
    ev->status = EvStACTIVE;
    return true;
}

void ArmCounter(auto& c, std::uint32_t now_us) noexcept
{
    c.next_us = now_us + c.period_us;
    c.frac_acc = 0;
}

}

int EventKernel::NextRand() noexcept
{
    rand_seed_ = (rand_seed_ * 1103515245U) + 12345U;
    return static_cast<int>((rand_seed_ >> 16U) & 0x7FFFU);
}

bool EventKernel::IsPal() const noexcept
{
    return video_mode_ != nullptr && video_mode_() == MODE_PAL;
}

std::uint32_t EventKernel::NowUs() const
{
    const auto period_ns = static_cast<std::uint64_t>(IsPal() ? pal_period_ns : ntsc_period_ns);
    return static_cast<std::uint32_t>((vsync_count_ * period_ns) / 1'000ULL);
}

void EventKernel::Reset()
{
    const VideoModeFn saved_video = video_mode_;
    *this = EventKernel{};
    video_mode_ = saved_video;
}

void EventKernel::ResetVSyncState()
{
    vsync_count_ = 0;
    gpu_cycles_in_vblank_ = 0;
    pending_vblanks_ = 0;
    hblank_queries_ = 0;
}

void EventKernel::ConsumeOneVBlank() noexcept
{
    ++vsync_count_;
    gpu_cycles_in_vblank_ = 0;
    hblank_queries_ = 0;
    if (pending_vblanks_ > 0)
    {
        --pending_vblanks_;
    }
}

void EventKernel::NoteGpuCycles(std::uint32_t cycles) noexcept
{
    gpu_cycles_in_vblank_ += cycles;
}

int EventKernel::SyntheticHBlank() noexcept
{
    const bool pal = IsPal();
    const std::uint64_t per_line = pal ? 3406ULL : 3413ULL;
    const int max_line = pal ? 313 : 262;
    const int poll_line = std::min(0x20 + (hblank_queries_++ * 0x10), 0xC0);
    const std::uint64_t gpu_lines = std::min<std::uint64_t>(gpu_cycles_in_vblank_ / per_line,
                                                            static_cast<std::uint64_t>(max_line));
    return std::min(poll_line + static_cast<int>(gpu_lines), max_line);
}

void EventKernel::SetPadBuffers(char* buf_a, int len_a, char* buf_b, int len_b) noexcept
{
    pad_buffers_ = {buf_a, buf_b};
    pad_lens_ = {len_a, len_b};
}

EventKernel::EventSlot* EventKernel::EventAt(std::int32_t event)
{
    const auto slot = static_cast<std::size_t>(static_cast<std::uint32_t>(event) & event_slot_mask);
    return slot < event_count ? &events_[slot] : nullptr;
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
    for (EventSlot& ev : events_)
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
    const unsigned completed = std::exchange(dma_pending_, 0U);
    for (std::size_t i = 0; i < dma_ch_count; ++i)
    {
        if (((completed & (1U << i)) != 0U) && dma_callbacks_[i] != nullptr)
        {
            dma_callbacks_[i]();
        }
    }
}

void EventKernel::ServiceLine(int line)
{
    irq_latched_ &= ~(1U << static_cast<unsigned>(line));
    if (line == irq_v_blank)
    {
        DeliverNow(RCntCNT3, EvSpINT);
        DeliverNow(HwVBLANK, EvSpTRAP);
    }
    else if (line >= irq_r_cnt0 && line <= irq_r_cnt2)
    {
        DeliverNow(RCntCNT0 + static_cast<std::uint32_t>(line - irq_r_cnt0), EvSpINT);
    }
    else if (line == irq_dma)
    {
        DispatchDmaCallbacks();
    }
    const CallbackFn cb = (line == irq_v_blank && default_vsync_dispatch_)
                              ? vsync_callback_
                              : irq_callbacks_[static_cast<std::size_t>(line)];
    if (cb != nullptr)
    {
        cb();
    }
}

void EventKernel::ServicePending()
{
    if (in_interrupt_ || in_critical_section_)
    {
        return;
    }
    in_interrupt_ = true;
    for (;;)
    {
        if (const unsigned ready = irq_latched_ & irq_mask_; ready != 0U)
        {
            ServiceLine(std::countr_zero(ready));
        }
        else if (pending_len_ > 0U)
        {
            const PendingEvent ev = pending_[0];
            --pending_len_;
            std::move(pending_.begin() + 1,
                      pending_.begin() + static_cast<std::ptrdiff_t>(pending_len_ + 1U),
                      pending_.begin());
            DeliverNow(ev.desc, ev.spec);
        }
        else
        {
            break;
        }
    }
    in_interrupt_ = false;
}

std::uint32_t EventKernel::CounterClock(std::size_t index, std::int32_t mode) const
{
    if ((mode & RCntMdSC) != 0)
    {
        return system_clock_hz;
    }
    if (index == 0U)
    {
        return 6711647U;
    }
    if (index == 1U)
    {
        return IsPal() ? 15625U : 15734U;
    }
    return system_clock_hz / 8U;
}

void EventKernel::ServiceSingleTimer(std::size_t idx, std::uint32_t now)
{
    RootCounter& c = counters_[idx];
    if (c.period_us == 0U || !c.irq)
    {
        return;
    }
    const int line = irq_r_cnt0 + static_cast<int>(idx);
    const unsigned bit = 1U << static_cast<unsigned>(line);
    if (static_cast<std::int32_t>(now - c.next_us) > 200000)
    {
        ArmCounter(c, now);
    }
    while (static_cast<std::int32_t>(now - c.next_us) >= 0)
    {
        c.next_us += c.period_us;
        c.frac_acc += c.period_frac;
        if (c.frac_acc >= c.clock_hz)
        {
            c.frac_acc -= c.clock_hz;
            ++c.next_us;
        }
        if ((irq_mask_ & bit) != 0U)
        {
            ServiceLine(line);
        }
        else
        {
            irq_latched_ |= bit;
        }
    }
}

void EventKernel::ServiceTimers()
{
    if (!any_timer_active_ || in_interrupt_ || in_critical_section_)
    {
        return;
    }
    const std::uint32_t now = NowUs();
    in_interrupt_ = true;
    for (std::size_t i = 0; i < counter_count; ++i)
    {
        ServiceSingleTimer(i, now);
    }
    in_interrupt_ = false;
    ServicePending();
}

void EventKernel::DmaComplete(int channel)
{
    if (channel < 0 || std::cmp_greater_equal(channel, dma_ch_count))
    {
        return;
    }
    if (dma_callbacks_[static_cast<std::size_t>(channel)] != nullptr)
    {
        dma_pending_ |= 1U << static_cast<unsigned>(channel);
        irq_latched_ |= 1U << irq_dma;
        ServicePending();
    }
}

void* EventKernel::DmaCallback(int channel, CallbackFn callback)
{
    if (channel < 0 || std::cmp_greater_equal(channel, dma_ch_count))
    {
        return nullptr;
    }
    const CallbackFn prev =
        std::exchange(dma_callbacks_[static_cast<std::size_t>(channel)], callback);
    if (callback == nullptr)
    {
        dma_pending_ &= ~(1U << static_cast<unsigned>(channel));
        if (dma_pending_ == 0U)
        {
            irq_latched_ &= ~(1U << irq_dma);
        }
    }
    const bool any_dma =
        std::ranges::any_of(dma_callbacks_, [](CallbackFn fn) { return fn != nullptr; });
    unsigned& mask = callbacks_running_ ? irq_mask_ : irq_saved_mask_;
    mask = (any_dma || irq_callbacks_[irq_dma] != nullptr) ? (mask | (1U << irq_dma))
                                                           : (mask & ~(1U << irq_dma));
    ServicePending();
    return reinterpret_cast<void*>(prev);
}

void EventKernel::Raise(std::uint32_t desc, std::uint32_t spec)
{
    if (pending_len_ < pending_cap)
    {
        pending_[pending_len_++] = PendingEvent{.desc = desc, .spec = spec};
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
    irq_latched_ |= 1U << irq_v_blank;
    ServicePending();
}

void EventKernel::ExitCriticalSection()
{
    if (!in_critical_section_)
    {
        return;
    }
    in_critical_section_ = false;
    ServicePending();
}

std::int32_t EventKernel::OpenEvent(std::uint32_t desc, std::uint32_t spec, std::int32_t mode,
                                    EventHandlerFn func)
{
    for (std::size_t i = 0; i < event_count; ++i)
    {
        if (events_[i].status == EvStUNUSED)
        {
            events_[i] = {EvStWAIT, desc, spec, mode, func};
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
    if (ConsumeAlready(ev))
    {
        return 1;
    }
    ServiceTimers();
    return ConsumeAlready(ev) ? 1 : 0;
}

std::int32_t EventKernel::WaitEvent(std::int32_t event)
{
    EventSlot* ev = EventAt(event);
    if (ev == nullptr)
    {
        return 0;
    }
    if (ConsumeAlready(ev))
    {
        return 1;
    }
    if (ev->status != EvStACTIVE)
    {
        return 0;
    }
    const bool was_crit = in_critical_section_;
    if (was_crit)
    {
        ExitCriticalSection();
    }
    ServiceTimers();
    const std::int32_t ret = ConsumeAlready(ev) ? 1 : 0;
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
    const auto idx = static_cast<std::size_t>(static_cast<unsigned>(spec) & event_slot_mask);
    if (idx >= counter_count)
    {
        return 0;
    }
    RootCounter& c = counters_[idx];
    const std::uint32_t clock = CounterClock(idx, mode);
    const std::uint32_t scaled = (target != 0U ? target : 0x10000U) * 15625U;
    const std::uint32_t rem = (scaled % clock) * 64U;
    c.clock_hz = clock;
    c.period_us = ((scaled / clock) * 64U) + (rem / clock);
    c.period_frac = rem % clock;
    if (c.period_us < 32U)
    {
        c.period_us = 32U;
        c.period_frac = 0;
    }
    c.irq = (mode & RCntMdINTR) != 0;
    ArmCounter(c, NowUs());
    any_timer_active_ = true;
    return 1;
}

std::int32_t EventKernel::ResetRCnt(std::int32_t spec)
{
    const auto idx = static_cast<std::size_t>(static_cast<unsigned>(spec) & event_slot_mask);
    if (idx >= counter_count)
    {
        return 0;
    }
    ArmCounter(counters_[idx], NowUs());
    return 1;
}

std::intptr_t EventKernel::VSyncCallback(CallbackFn f)
{
    return reinterpret_cast<std::intptr_t>(std::exchange(vsync_callback_, f));
}

void* EventKernel::InterruptCallback(int irq, CallbackFn cb)
{
    if (irq < 0 || irq >= irq_count)
    {
        return nullptr;
    }
    const CallbackFn prev = std::exchange(irq_callbacks_[static_cast<std::size_t>(irq)], cb);
    if (irq == irq_v_blank)
    {
        default_vsync_dispatch_ = false;
    }
    const unsigned bit = 1U << static_cast<unsigned>(irq);
    unsigned& mask = callbacks_running_ ? irq_mask_ : irq_saved_mask_;
    mask = cb != nullptr ? (mask | bit) : (mask & ~bit);
    ServicePending();
    return reinterpret_cast<void*>(prev);
}

int EventKernel::ResetCallback()
{
    if (callbacks_running_)
    {
        return 0;
    }
    irq_callbacks_.fill(nullptr);
    vsync_callback_ = nullptr;
    dma_callbacks_.fill(nullptr);
    dma_pending_ = 0;
    default_vsync_dispatch_ = true;
    irq_mask_ = 1U << irq_v_blank;
    irq_latched_ = 0;
    callbacks_running_ = true;
    return 1;
}

int EventKernel::StopCallback()
{
    if (!callbacks_running_)
    {
        return 0;
    }
    irq_saved_mask_ = irq_mask_;
    irq_mask_ = 0;
    irq_latched_ = 0;
    dma_pending_ = 0;
    callbacks_running_ = false;
    return 1;
}

int EventKernel::RestartCallback()
{
    if (callbacks_running_)
    {
        return 0;
    }
    irq_mask_ = irq_saved_mask_;
    callbacks_running_ = true;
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
    for (std::size_t port = 0; port < EventKernel::pad_port_count; ++port)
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
    EventKernel& ev = ActiveConsole()->events;
    ev.Poll();
    ev.VBlank();
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void PsxBackend_KernelDmaComplete(int channel)
    {
        psx::ActiveConsole()->events.DmaComplete(channel);
    }

    void* DMACallback(int channel, void (*callback)())
    {
        return psx::ActiveConsole()->events.DmaCallback(channel, callback);
    }

    void PsxBackend_KernelRaise(unsigned int desc, unsigned int spec)
    {
        psx::ActiveConsole()->events.Raise(desc, spec);
    }

    void PsxBackend_KernelPoll(void)
    {
        psx::ActiveConsole()->events.Poll();
    }

    void PsxBackend_KernelVBlank(void)
    {
        psx::ActiveConsole()->events.VBlank();
    }

    void PS1_EnterCriticalSection(void)
    {
        psx::ActiveConsole()->events.EnterCriticalSection();
    }

    void PS1_ExitCriticalSection(void)
    {
        psx::ActiveConsole()->events.ExitCriticalSection();
    }

    std::int32_t OpenEvent(std::uint32_t desc, std::int32_t spec, std::int32_t mode,
                           std::int32_t (*func)())
    {
        return psx::ActiveConsole()->events.OpenEvent(desc, static_cast<std::uint32_t>(spec), mode,
                                                      func);
    }

    std::int32_t CloseEvent(std::int32_t event)
    {
        return psx::ActiveConsole()->events.CloseEvent(event);
    }

    std::int32_t EnableEvent(std::int32_t event)
    {
        return psx::ActiveConsole()->events.EnableEvent(event);
    }

    std::int32_t DisableEvent(std::int32_t event)
    {
        return psx::ActiveConsole()->events.DisableEvent(event);
    }

    std::int32_t TestEvent(std::int32_t event)
    {
        return psx::ActiveConsole()->events.TestEvent(event);
    }

    std::int32_t WaitEvent(std::int32_t event)
    {
        return psx::ActiveConsole()->events.WaitEvent(event);
    }

    void DeliverEvent(std::uint32_t ev1, std::int32_t ev2)
    {
        psx::ActiveConsole()->events.DeliverEvent(ev1, static_cast<std::uint32_t>(ev2));
    }

    std::int32_t SetRCnt(std::int32_t spec, std::uint16_t target, std::int32_t mode)
    {
        return psx::ActiveConsole()->events.SetRCnt(spec, target, mode);
    }

    std::int32_t ResetRCnt(std::int32_t spec)
    {
        return psx::ActiveConsole()->events.ResetRCnt(spec);
    }

    std::intptr_t VSyncCallback(void (*f)())
    {
        return psx::ActiveConsole()->events.VSyncCallback(f);
    }

    void* InterruptCallback(int irq, void (*cb)())
    {
        return psx::ActiveConsole()->events.InterruptCallback(irq, cb);
    }

    int ResetCallback(void)
    {
        return psx::ActiveConsole()->events.ResetCallback();
    }

    int StopCallback(void)
    {
        return psx::ActiveConsole()->events.StopCallback();
    }

    int RestartCallback(void)
    {
        return psx::ActiveConsole()->events.RestartCallback();
    }

    int CheckCallback(void)
    {
        return psx::ActiveConsole()->events.CheckCallback();
    }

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
        events.Poll();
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
