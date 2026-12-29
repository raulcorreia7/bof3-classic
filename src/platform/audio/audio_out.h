#pragma once

#include "base/raii.h"
#include "console/spu/audio.h"

#include <atomic>
#include <cstdint>
#include <span>

struct SDL_AudioStream;

namespace host
{

struct AudioStreamDeleter
{
    void operator()(SDL_AudioStream* stream) const noexcept;
};

using UniqueAudioStream = core::UniqueHandle<SDL_AudioStream, AudioStreamDeleter>;

[[nodiscard]] float ComputeAudioRateRatio(float queued_ms, float target_ms) noexcept;

class IAudioOut
{
public:
    virtual ~IAudioOut() = default;

    virtual bool Open() = 0;
    virtual void Close() = 0;
    virtual void PushVBlank(std::span<const std::int16_t> stereo_samples, unsigned speed = 1U) = 0;
    virtual void SetPaused(bool paused) = 0;
    [[nodiscard]] virtual psx::AudioStats Stats() const = 0;
};

class AudioOut final : public IAudioOut
{
public:
    AudioOut() = default;
    ~AudioOut() override;

    AudioOut(const AudioOut&) = delete;
    AudioOut& operator=(const AudioOut&) = delete;

    bool Open() override;
    void Close() override;
    void PushVBlank(std::span<const std::int16_t> stereo_samples, unsigned speed = 1U) override;
    void SetPaused(bool paused) override;
    [[nodiscard]] psx::AudioStats Stats() const override;

    static bool OnAppEventWatch(void* userdata, void* event_ptr);

private:
    bool HandleAppEvent(std::uint32_t event_type);

    UniqueAudioStream m_stream;
    bool m_event_watch_installed = false;
    bool m_initialized = false;
    bool m_playback_started = false;
    bool m_speed_muted = false;

    float m_last_queued_ms = 0.0F;
    float m_last_drc_ratio = 1.0F;
    std::uint32_t m_underruns = 0U;
    std::uint32_t m_overflows = 0U;

    std::atomic<bool> m_paused{false};
    std::atomic<bool> m_in_background{false};
    std::atomic<bool> m_resume_after_background{false};
};

}
