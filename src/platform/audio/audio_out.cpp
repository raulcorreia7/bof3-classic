#include "platform/audio/audio_out.h"

#include "base/log.h"
#include "base/trace.h"
#include "console/spu/audio.h"

#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

namespace host
{
namespace
{
constexpr std::uint32_t kHostAudioRate = 44100U;
constexpr int kChannels = 2;
constexpr int kBytesPerFrame = kChannels * static_cast<int>(sizeof(std::int16_t));
constexpr float kBytesPerMs = (static_cast<float>(kHostAudioRate) * kBytesPerFrame) / 1000.0F;
constexpr float kTargetQueueMs = 40.0F;
constexpr float kMaxQueueMs = 120.0F;
constexpr float kDrcMaxShift = 0.005F;

bool SDLCALL OnAudioAppEvent(void* userdata, SDL_Event* event)
{
    if (userdata != nullptr && event != nullptr)
    {
        static_cast<AudioOut*>(userdata)->HandleAppEvent(event->type);
    }
    return true;
}
}

float ComputeAudioRateRatio(float queued_ms, float target_ms) noexcept
{
    if (target_ms <= 0.0F)
    {
        return 1.0F;
    }
    const float error = (queued_ms - target_ms) / target_ms;
    return std::clamp(1.0F + (error * kDrcMaxShift), 1.0F - kDrcMaxShift, 1.0F + kDrcMaxShift);
}

AudioOut::~AudioOut()
{
    Close();
}

void AudioOut::HandleAppEvent(std::uint32_t event_type)
{
    if (event_type == SDL_EVENT_TERMINATING)
    {
        SetPaused(true);
    }
    else if (event_type == SDL_EVENT_WILL_ENTER_BACKGROUND ||
             event_type == SDL_EVENT_DID_ENTER_BACKGROUND)
    {
        if (!m_in_background.exchange(true, std::memory_order_acq_rel))
        {
            m_resume_after_background.store(!m_paused.load(std::memory_order_acquire),
                                            std::memory_order_release);
        }
        SetPaused(true);
    }
    else if (event_type == SDL_EVENT_DID_ENTER_FOREGROUND)
    {
        m_in_background.store(false, std::memory_order_release);
        if (m_resume_after_background.exchange(false, std::memory_order_acq_rel))
        {
            SetPaused(false);
        }
    }
}

bool AudioOut::Open()
{
    if (m_stream != nullptr)
    {
        return true;
    }
    const bool initialized_here =
        SDL_WasInit(SDL_INIT_AUDIO) == 0U && SDL_InitSubSystem(SDL_INIT_AUDIO);
    if (SDL_WasInit(SDL_INIT_AUDIO) == 0U)
    {
        core::Log::Error("audio", "failed to init SDL audio: {}", SDL_GetError());
        return false;
    }
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "512");
    const SDL_AudioSpec src_spec{
        .format = SDL_AUDIO_S16,
        .channels = kChannels,
        .freq = static_cast<int>(kHostAudioRate),
    };
    m_stream =
        SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &src_spec, nullptr, nullptr);
    if (m_stream == nullptr)
    {
        core::Log::Error("audio", "failed to open SDL audio stream: {}", SDL_GetError());
        if (initialized_here)
        {
            SDL_QuitSubSystem(SDL_INIT_AUDIO);
        }
        return false;
    }
    if (!m_paused.load(std::memory_order_acquire) && !SDL_ResumeAudioStreamDevice(m_stream))
    {
        core::Log::Warn("audio", "failed to resume SDL audio device: {}", SDL_GetError());
    }
    m_event_watch_installed = SDL_AddEventWatch(OnAudioAppEvent, this);
    return true;
}

void AudioOut::Close()
{
    if (m_event_watch_installed)
    {
        SDL_RemoveEventWatch(OnAudioAppEvent, this);
        m_event_watch_installed = false;
    }
    if (m_stream != nullptr)
    {
        SDL_DestroyAudioStream(m_stream);
        m_stream = nullptr;
    }
    m_playback_started = false;
    m_speed_muted = false;
    m_last_queued_ms = 0.0F;
    m_last_drc_ratio = 1.0F;
    m_paused.store(false, std::memory_order_release);
    m_in_background.store(false, std::memory_order_release);
    m_resume_after_background.store(false, std::memory_order_release);
}

void AudioOut::PushVBlank(std::span<const std::int16_t> stereo_samples, unsigned speed)
{
    if (m_stream == nullptr || m_paused.load(std::memory_order_acquire) || stereo_samples.empty())
    {
        return;
    }
    const std::size_t frames = stereo_samples.size() / static_cast<std::size_t>(kChannels);
    if (frames == 0U)
    {
        return;
    }
    if (speed != 1U)
    {
        if (!m_speed_muted)
        {
            m_speed_muted = true;
            m_playback_started = false;
            BOF3_TRACE_EVENT("audio_silence", "speed={}", speed);
        }
        return;
    }
    if (m_speed_muted)
    {
        m_speed_muted = false;
        (void)SDL_ClearAudioStream(m_stream);
        BOF3_TRACE_EVENT("audio_resume", "speed={}", speed);
    }

    const int queued_bytes = std::max(0, SDL_GetAudioStreamQueued(m_stream));
    float queued_ms = static_cast<float>(queued_bytes) / kBytesPerMs;
    if (queued_bytes == 0 && m_playback_started)
    {
        ++m_underruns;
    }
    if (queued_ms > kMaxQueueMs)
    {
        (void)SDL_ClearAudioStream(m_stream);
        ++m_overflows;
        queued_ms = 0.0F;
    }

    m_last_drc_ratio = ComputeAudioRateRatio(queued_ms, kTargetQueueMs);
    (void)SDL_SetAudioStreamFrequencyRatio(m_stream, m_last_drc_ratio);
    const int byte_count = static_cast<int>(frames * static_cast<std::size_t>(kBytesPerFrame));
    if (SDL_PutAudioStreamData(m_stream, stereo_samples.data(), byte_count))
    {
        m_playback_started = true;
        m_last_queued_ms = queued_ms + (static_cast<float>(byte_count) / kBytesPerMs);
    }
}

void AudioOut::SetPaused(bool paused)
{
    const bool prev = m_paused.exchange(paused, std::memory_order_acq_rel);
    if (m_stream == nullptr)
    {
        return;
    }
    if (paused && !prev)
    {
        (void)SDL_PauseAudioStreamDevice(m_stream);
    }
    else if (prev && !paused)
    {
        m_playback_started = false;
        (void)SDL_ResumeAudioStreamDevice(m_stream);
    }
}

psx::AudioStats AudioOut::Stats() const
{
    return psx::AudioStats{
        .ring_fill_ms = m_last_queued_ms,
        .target_fill_ms = kTargetQueueMs,
        .drc_ratio = m_last_drc_ratio,
        .device_sample_rate = kHostAudioRate,
        .underruns = m_underruns,
        .overflows = m_overflows,
    };
}

}
