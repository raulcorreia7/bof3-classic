#include "platform/audio/audio_out.h"

#include "base/log.h"

#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

namespace host
{
namespace
{
constexpr std::uint32_t kAudioSampleRate = 44100U;
constexpr std::size_t kAudioChannels = 2U;
constexpr std::size_t kAudioBytesPerFrame = kAudioChannels * sizeof(std::int16_t);
constexpr float kAudioBytesPerMs =
    (static_cast<float>(kAudioSampleRate) * static_cast<float>(kAudioBytesPerFrame)) / 1000.0F;
constexpr float kAudioTargetQueueMs = 40.0F;
constexpr float kAudioMaxQueueMs = 120.0F;
constexpr float kAudioDrcDeadbandMs = 4.0F;
constexpr float kAudioDrcMaxShift = 0.005F;
constexpr float kAudioDrcAlpha = 0.08F;
constexpr std::size_t kAudioPrimeFrames = 1764U;
constexpr std::size_t kAudioFadeFrames = 64U;
using AudioFadeBuffer = std::array<std::int16_t, kAudioFadeFrames * kAudioChannels>;

template <typename SampleAt>
void FillAudioFadeRamp(AudioFadeBuffer& out, std::size_t frame_count, std::size_t start_step,
                       bool ascending, SampleAt&& sample_at) noexcept
{
    for (std::size_t i = 0U; i < frame_count; ++i)
    {
        const std::size_t step = ascending ? (start_step + i) : (start_step - i);
        const float gain = static_cast<float>(step) / static_cast<float>(kAudioFadeFrames);
        const auto [l, r] = sample_at(i);
        const std::size_t idx = i * kAudioChannels;
        out[idx] = static_cast<std::int16_t>(std::lround(l * gain));
        out[idx + 1U] = static_cast<std::int16_t>(std::lround(r * gain));
    }
}
}

float ComputeAudioRateRatio(float queued_ms, float target_ms) noexcept
{
    if (target_ms <= 0.0F)
    {
        return 1.0F;
    }
    const float delta = queued_ms - target_ms;
    if (std::fabs(delta) <= kAudioDrcDeadbandMs)
    {
        return 1.0F;
    }
    const float excess =
        delta > 0.0F ? (delta - kAudioDrcDeadbandMs) : (delta + kAudioDrcDeadbandMs);
    return std::clamp(1.0F + ((excess / target_ms) * kAudioDrcMaxShift), 1.0F - kAudioDrcMaxShift,
                      1.0F + kAudioDrcMaxShift);
}

AudioOut::~AudioOut()
{
    Close();
}

void AudioOut::PrimeSilence() noexcept
{
    if (m_stream == nullptr)
    {
        return;
    }
    const std::array<std::int16_t, kAudioPrimeFrames * kAudioChannels> silence{};
    (void)SDL_PutAudioStreamData(m_stream, silence.data(),
                                 static_cast<int>(silence.size() * sizeof(std::int16_t)));
    m_ewma_queued_ms.store(kAudioTargetQueueMs, std::memory_order_release);
    m_last_queued_ms.store(kAudioTargetQueueMs, std::memory_order_release);
    m_last_drc_ratio.store(1.0F, std::memory_order_release);
    (void)SDL_SetAudioStreamFrequencyRatio(m_stream, 1.0F);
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
        .channels = static_cast<int>(kAudioChannels),
        .freq = static_cast<int>(kAudioSampleRate),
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
    m_owns_audio = initialized_here;
    PrimeSilence();
    m_fade_in_remaining.store(static_cast<std::uint32_t>(kAudioFadeFrames),
                              std::memory_order_release);
    m_last_l.store(0, std::memory_order_release);
    m_last_r.store(0, std::memory_order_release);
    if (!m_paused.load(std::memory_order_acquire) && !SDL_ResumeAudioStreamDevice(m_stream))
    {
        core::Log::Warn("audio", "failed to resume SDL audio device: {}", SDL_GetError());
    }
    return true;
}

void AudioOut::Close()
{
    if (m_stream != nullptr)
    {
        SDL_DestroyAudioStream(m_stream);
        m_stream = nullptr;
    }
    if (m_owns_audio)
    {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        m_owns_audio = false;
    }
    m_ewma_queued_ms.store(kAudioTargetQueueMs, std::memory_order_release);
    m_last_queued_ms.store(0.0F, std::memory_order_release);
    m_last_drc_ratio.store(1.0F, std::memory_order_release);
    m_fade_in_remaining.store(0U, std::memory_order_release);
    m_last_l.store(0, std::memory_order_release);
    m_last_r.store(0, std::memory_order_release);
    m_paused.store(false, std::memory_order_release);
}

void AudioOut::PushSamples(std::span<const std::int16_t> stereo_s16)
{
    if (m_stream == nullptr || m_paused.load(std::memory_order_acquire) || stereo_s16.empty())
    {
        return;
    }
    const std::size_t frames = stereo_s16.size() / kAudioChannels;
    if (frames == 0U)
    {
        return;
    }

    const int queued_bytes = std::max(0, SDL_GetAudioStreamQueued(m_stream));
    const float queued_ms = static_cast<float>(queued_bytes) / kAudioBytesPerMs;

    const float prev_ewma = m_ewma_queued_ms.load(std::memory_order_acquire);
    const float next_ewma = prev_ewma + (kAudioDrcAlpha * (queued_ms - prev_ewma));
    m_ewma_queued_ms.store(next_ewma, std::memory_order_release);

    const float ratio = ComputeAudioRateRatio(next_ewma, kAudioTargetQueueMs);
    m_last_drc_ratio.store(ratio, std::memory_order_release);
    (void)SDL_SetAudioStreamFrequencyRatio(m_stream, ratio);

    if (queued_ms > kAudioMaxQueueMs)
    {
        m_last_queued_ms.store(queued_ms, std::memory_order_release);
        return;
    }

    const int byte_count = static_cast<int>(frames * kAudioBytesPerFrame);
    const std::uint32_t fade_rem = m_fade_in_remaining.load(std::memory_order_acquire);
    bool pushed = false;
    std::int16_t final_l = stereo_s16[(frames - 1U) * kAudioChannels];
    std::int16_t final_r = stereo_s16[((frames - 1U) * kAudioChannels) + 1U];

    if (fade_rem > 0U)
    {
        const std::size_t ramp_frames = std::min<std::size_t>(frames, fade_rem);
        AudioFadeBuffer ramped{};
        FillAudioFadeRamp(ramped, ramp_frames, kAudioFadeFrames - fade_rem, true,
                          [&](std::size_t i)
                          {
                              const std::size_t idx = i * kAudioChannels;
                              return std::pair{static_cast<float>(stereo_s16[idx]),
                                               static_cast<float>(stereo_s16[idx + 1U])};
                          });
        const int ramp_bytes = static_cast<int>(ramp_frames * kAudioBytesPerFrame);
        pushed = SDL_PutAudioStreamData(m_stream, ramped.data(), ramp_bytes);
        if (pushed)
        {
            m_fade_in_remaining.store(fade_rem - static_cast<std::uint32_t>(ramp_frames),
                                      std::memory_order_release);
            if (ramp_frames < frames)
            {
                pushed = SDL_PutAudioStreamData(m_stream,
                                                stereo_s16.data() + (ramp_frames * kAudioChannels),
                                                byte_count - ramp_bytes);
            }
            else
            {
                const std::size_t last_idx = (ramp_frames - 1U) * kAudioChannels;
                final_l = ramped[last_idx];
                final_r = ramped[last_idx + 1U];
            }
        }
    }
    else
    {
        pushed = SDL_PutAudioStreamData(m_stream, stereo_s16.data(), byte_count);
    }

    if (pushed)
    {
        m_last_l.store(final_l, std::memory_order_release);
        m_last_r.store(final_r, std::memory_order_release);
        m_last_queued_ms.store(queued_ms + (static_cast<float>(byte_count) / kAudioBytesPerMs),
                               std::memory_order_release);
    }
}

void AudioOut::SetPaused(bool paused) noexcept
{
    const bool prev = m_paused.exchange(paused, std::memory_order_acq_rel);
    if (m_stream == nullptr)
    {
        return;
    }
    if (paused && !prev)
    {
        const auto start_l = static_cast<float>(m_last_l.exchange(0, std::memory_order_acq_rel));
        const auto start_r = static_cast<float>(m_last_r.exchange(0, std::memory_order_acq_rel));
        AudioFadeBuffer fade_out{};
        FillAudioFadeRamp(fade_out, kAudioFadeFrames, kAudioFadeFrames - 1U, false,
                          [start_l, start_r](std::size_t) { return std::pair{start_l, start_r}; });
        (void)SDL_PutAudioStreamData(m_stream, fade_out.data(),
                                     static_cast<int>(fade_out.size() * sizeof(std::int16_t)));
        (void)SDL_PauseAudioStreamDevice(m_stream);
    }
    else if (prev && !paused)
    {
        (void)SDL_ClearAudioStream(m_stream);
        PrimeSilence();
        m_fade_in_remaining.store(static_cast<std::uint32_t>(kAudioFadeFrames),
                                  std::memory_order_release);
        (void)SDL_ResumeAudioStreamDevice(m_stream);
    }
}

float AudioOut::QueuedMs() const noexcept
{
    return m_last_queued_ms.load(std::memory_order_acquire);
}

float AudioOut::DrcRatio() const noexcept
{
    return m_last_drc_ratio.load(std::memory_order_acquire);
}

}
