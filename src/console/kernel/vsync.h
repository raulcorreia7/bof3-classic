#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace psx
{

class EventKernel
{
public:
    static constexpr std::size_t event_count = 16U;
    static constexpr std::size_t counter_count = 3U;
    static constexpr std::size_t dma_ch_count = 7U;
    static constexpr std::size_t pending_cap = 32U;
    static constexpr int irq_count = 11;
    static constexpr std::size_t pad_port_count = 2U;

    using EventHandlerFn = std::int32_t (*)();
    using CallbackFn = void (*)();
    using VideoModeFn = std::int32_t (*)();

    EventKernel() = default;

    void SetVideoModeSource(VideoModeFn video_mode) noexcept { video_mode_ = video_mode; }

    void Reset();
    void ResetVSyncState();

    [[nodiscard]] std::uint64_t VSyncCount() const noexcept { return vsync_count_; }

    [[nodiscard]] int PendingVBlanks() const noexcept { return pending_vblanks_; }

    void SetPendingVBlanks(int pending) noexcept { pending_vblanks_ = pending; }

    void ConsumeOneVBlank() noexcept;
    void NoteGpuCycles(std::uint32_t cycles) noexcept;
    [[nodiscard]] int SyntheticHBlank() noexcept;

    void SetPadBuffers(char* buf_a, int len_a, char* buf_b, int len_b) noexcept;

    [[nodiscard]] char* PadBuffer(std::size_t port) const noexcept
    {
        return port < pad_port_count ? pad_buffers_[port] : nullptr;
    }

    [[nodiscard]] int PadBufferLen(std::size_t port) const noexcept
    {
        return port < pad_port_count ? pad_lens_[port] : 0;
    }

    void DmaComplete(int channel);
    void* DmaCallback(int channel, CallbackFn callback);
    void Raise(std::uint32_t desc, std::uint32_t spec);
    void Poll();
    void VBlank();

    void EnterCriticalSection() noexcept { in_critical_section_ = true; }

    void ExitCriticalSection();

    std::int32_t OpenEvent(std::uint32_t desc, std::uint32_t spec, std::int32_t mode,
                           EventHandlerFn func);
    std::int32_t CloseEvent(std::int32_t event);
    std::int32_t EnableEvent(std::int32_t event);
    std::int32_t DisableEvent(std::int32_t event);
    std::int32_t TestEvent(std::int32_t event);
    std::int32_t WaitEvent(std::int32_t event);
    void DeliverEvent(std::uint32_t ev1, std::uint32_t ev2);

    std::int32_t SetRCnt(std::int32_t spec, std::uint16_t target, std::int32_t mode);
    std::int32_t ResetRCnt(std::int32_t spec);

    std::intptr_t VSyncCallback(CallbackFn f);
    void* InterruptCallback(int irq, CallbackFn cb);

    int ResetCallback();
    int StopCallback();
    int RestartCallback();

    void SetRandSeed(std::uint32_t seed) noexcept { rand_seed_ = seed; }

    int NextRand() noexcept;

    [[nodiscard]] int CheckCallback() const noexcept { return in_interrupt_ ? 1 : 0; }

    [[nodiscard]] bool IsPal() const noexcept;

private:
    struct EventSlot
    {
        std::int32_t status = 0;
        std::uint32_t desc = 0;
        std::uint32_t spec = 0;
        std::int32_t mode = 0;
        EventHandlerFn handler = nullptr;
    };

    struct RootCounter
    {
        std::uint32_t next_us = 0;
        std::uint32_t period_us = 0;
        std::uint32_t period_frac = 0;
        std::uint32_t frac_acc = 0;
        std::uint32_t clock_hz = 0;
        bool irq = false;
    };

    struct PendingEvent
    {
        std::uint32_t desc = 0;
        std::uint32_t spec = 0;
    };

    [[nodiscard]] std::uint32_t NowUs() const;
    [[nodiscard]] std::uint32_t CounterClock(std::size_t index, std::int32_t mode) const;
    EventSlot* EventAt(std::int32_t event);
    std::int32_t SetEventStatus(std::int32_t event, std::int32_t status);
    void DeliverNow(std::uint32_t desc, std::uint32_t spec);
    void DispatchDmaCallbacks();
    void ServiceLine(int line);
    void ServicePending();
    void ServiceSingleTimer(std::size_t idx, std::uint32_t now);
    void ServiceTimers();

    std::array<EventSlot, event_count> events_{};
    std::array<RootCounter, counter_count> counters_{};
    std::array<PendingEvent, pending_cap> pending_{};
    std::size_t pending_len_ = 0;
    CallbackFn vsync_callback_ = nullptr;
    std::array<CallbackFn, irq_count> irq_callbacks_{};
    std::array<CallbackFn, dma_ch_count> dma_callbacks_{};
    bool default_vsync_dispatch_ = true;
    unsigned irq_mask_ = 1U;
    unsigned irq_latched_ = 0;
    unsigned irq_saved_mask_ = 0;
    unsigned dma_pending_ = 0;
    bool callbacks_running_ = true;
    bool in_critical_section_ = false;
    bool in_interrupt_ = false;
    bool any_timer_active_ = false;

    std::uint64_t vsync_count_ = 0;
    std::uint64_t gpu_cycles_in_vblank_ = 0;
    int pending_vblanks_ = 0;
    int hblank_queries_ = 0;
    std::array<char*, pad_port_count> pad_buffers_{};
    std::array<int, pad_port_count> pad_lens_{};
    std::uint32_t rand_seed_ = 0U;

    VideoModeFn video_mode_ = nullptr;
};

void ResetVSyncState();

[[nodiscard]] std::uint64_t VSyncCount();

[[nodiscard]] int PendingVBlanks();

void ConsumeOneVBlank();
void NoteGpuCycles(std::uint32_t cycles) noexcept;

void RefreshPadBuffers();

void RunKernelVBlank();

inline constexpr std::size_t pad_buffer_size = 34;

inline constexpr std::uint64_t ntsc_rate_num = 53'693'175ULL;
inline constexpr std::uint64_t ntsc_rate_den = 263ULL * 3413ULL;
inline constexpr std::uint64_t pal_rate_num = 53'203'425ULL;
inline constexpr std::uint64_t pal_rate_den = 314ULL * 3406ULL;
inline constexpr std::int64_t ntsc_period_ns = static_cast<std::int64_t>(
    ((1'000'000'000ULL * ntsc_rate_den) + (ntsc_rate_num / 2ULL)) / ntsc_rate_num);
inline constexpr std::int64_t pal_period_ns = static_cast<std::int64_t>(
    ((1'000'000'000ULL * pal_rate_den) + (pal_rate_num / 2ULL)) / pal_rate_num);

[[nodiscard]] bool IsPalVideoMode();
void SetPadBuffer(int port, std::span<const char> buffer);

}
