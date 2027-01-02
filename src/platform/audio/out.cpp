#include "platform/audio/out.h"

#include "base/log.h"

#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

namespace host
{
namespace
{
constexpr std::uint32_t audio_sample_rate = 44100U;
constexpr std::size_t audio_channels = 2U;
constexpr std::size_t audio_bytes_per_frame = audio_channels * sizeof(std::int16_t);
constexpr float audio_bytes_per_ms =
    (static_cast<float>(audio_sample_rate) * static_cast<float>(audio_bytes_per_frame)) / 1000.0F;
constexpr float audio_target_queue_ms = 40.0F;
constexpr float audio_max_queue_ms = 120.0F;
constexpr float audio_drc_deadband_ms = 4.0F;
constexpr float audio_drc_max_shift = 0.005F;
constexpr float audio_drc_alpha = 0.08F;
constexpr std::size_t audio_prime_frames = 1764U;
constexpr std::size_t audio_fade_frames = 64U;
using AudioFadeBuffer = std::array<std::int16_t, audio_fade_frames * audio_channels>;

template <typename SampleAt>
void FillAudioFadeRamp(AudioFadeBuffer& out, std::size_t frame_count, std::size_t start_step,
                       bool ascending, SampleAt&& sample_at) noexcept
{
    for (std::size_t i = 0U; i < frame_count; ++i)
    {
        const std::size_t step = ascending ? (start_step + i) : (start_step - i);
        const float gain = static_cast<float>(step) / static_cast<float>(audio_fade_frames);
        const auto [l, r] = sample_at(i);
        const std::size_t idx = i * audio_channels;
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
    if (std::fabs(delta) <= audio_drc_deadband_ms)
    {
        return 1.0F;
    }
    const float excess =
        delta > 0.0F ? (delta - audio_drc_deadband_ms) : (delta + audio_drc_deadband_ms);
    return std::clamp(1.0F + ((excess / target_ms) * audio_drc_max_shift),
                      1.0F - audio_drc_max_shift, 1.0F + audio_drc_max_shift);
}

AudioOut::~AudioOut()
{
    Close();
}

void AudioOut::PrimeSilence() noexcept
{
    if (stream_ == nullptr)
    {
        return;
    }
    const std::array<std::int16_t, audio_prime_frames * audio_channels> silence{};
    (void)SDL_PutAudioStreamData(stream_, silence.data(),
                                 static_cast<int>(silence.size() * sizeof(std::int16_t)));
    ewma_queued_ms_.store(audio_target_queue_ms, std::memory_order_release);
    last_queued_ms_.store(audio_target_queue_ms, std::memory_order_release);
    last_drc_ratio_.store(1.0F, std::memory_order_release);
    (void)SDL_SetAudioStreamFrequencyRatio(stream_, 1.0F);
}

bool AudioOut::Open()
{
    if (stream_ != nullptr)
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
        .channels = static_cast<int>(audio_channels),
        .freq = static_cast<int>(audio_sample_rate),
    };
    stream_ =
        SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &src_spec, nullptr, nullptr);
    if (stream_ == nullptr)
    {
        core::Log::Error("audio", "failed to open SDL audio stream: {}", SDL_GetError());
        if (initialized_here)
        {
            SDL_QuitSubSystem(SDL_INIT_AUDIO);
        }
        return false;
    }
    owns_audio_ = initialized_here;
    PrimeSilence();
    fade_in_remaining_.store(static_cast<std::uint32_t>(audio_fade_frames),
                             std::memory_order_release);
    last_l_.store(0, std::memory_order_release);
    last_r_.store(0, std::memory_order_release);
    if (!paused_.load(std::memory_order_acquire) && !SDL_ResumeAudioStreamDevice(stream_))
    {
        core::Log::Warn("audio", "failed to resume SDL audio device: {}", SDL_GetError());
    }
    return true;
}

void AudioOut::Close()
{
    if (stream_ != nullptr)
    {
        SDL_DestroyAudioStream(stream_);
        stream_ = nullptr;
    }
    if (owns_audio_)
    {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        owns_audio_ = false;
    }
    ewma_queued_ms_.store(audio_target_queue_ms, std::memory_order_release);
    last_queued_ms_.store(0.0F, std::memory_order_release);
    last_drc_ratio_.store(1.0F, std::memory_order_release);
    fade_in_remaining_.store(0U, std::memory_order_release);
    last_l_.store(0, std::memory_order_release);
    last_r_.store(0, std::memory_order_release);
    paused_.store(false, std::memory_order_release);
}

void AudioOut::PushSamples(std::span<const std::int16_t> stereo_s16)
{
    if (stream_ == nullptr || paused_.load(std::memory_order_acquire) || stereo_s16.empty())
    {
        return;
    }
    const std::size_t frames = stereo_s16.size() / audio_channels;
    if (frames == 0U)
    {
        return;
    }

    const int queued_bytes = std::max(0, SDL_GetAudioStreamQueued(stream_));
    const float queued_ms = static_cast<float>(queued_bytes) / audio_bytes_per_ms;

    const float prev_ewma = ewma_queued_ms_.load(std::memory_order_acquire);
    const float next_ewma = prev_ewma + (audio_drc_alpha * (queued_ms - prev_ewma));
    ewma_queued_ms_.store(next_ewma, std::memory_order_release);

    const float ratio = ComputeAudioRateRatio(next_ewma, audio_target_queue_ms);
    last_drc_ratio_.store(ratio, std::memory_order_release);
    (void)SDL_SetAudioStreamFrequencyRatio(stream_, ratio);

    if (queued_ms > audio_max_queue_ms)
    {
        last_queued_ms_.store(queued_ms, std::memory_order_release);
        return;
    }

    const int byte_count = static_cast<int>(frames * audio_bytes_per_frame);
    const std::uint32_t fade_rem = fade_in_remaining_.load(std::memory_order_acquire);
    bool pushed = false;
    std::int16_t final_l = stereo_s16[(frames - 1U) * audio_channels];
    std::int16_t final_r = stereo_s16[((frames - 1U) * audio_channels) + 1U];

    if (fade_rem > 0U)
    {
        const std::size_t ramp_frames = std::min<std::size_t>(frames, fade_rem);
        AudioFadeBuffer ramped{};
        FillAudioFadeRamp(ramped, ramp_frames, audio_fade_frames - fade_rem, true,
                          [&](std::size_t i)
                          {
                              const std::size_t idx = i * audio_channels;
                              return std::pair{static_cast<float>(stereo_s16[idx]),
                                               static_cast<float>(stereo_s16[idx + 1U])};
                          });
        const int ramp_bytes = static_cast<int>(ramp_frames * audio_bytes_per_frame);
        pushed = SDL_PutAudioStreamData(stream_, ramped.data(), ramp_bytes);
        if (pushed)
        {
            fade_in_remaining_.store(fade_rem - static_cast<std::uint32_t>(ramp_frames),
                                     std::memory_order_release);
            if (ramp_frames < frames)
            {
                pushed = SDL_PutAudioStreamData(stream_,
                                                stereo_s16.data() + (ramp_frames * audio_channels),
                                                byte_count - ramp_bytes);
            }
            else
            {
                const std::size_t last_idx = (ramp_frames - 1U) * audio_channels;
                final_l = ramped[last_idx];
                final_r = ramped[last_idx + 1U];
            }
        }
    }
    else
    {
        pushed = SDL_PutAudioStreamData(stream_, stereo_s16.data(), byte_count);
    }

    if (pushed)
    {
        last_l_.store(final_l, std::memory_order_release);
        last_r_.store(final_r, std::memory_order_release);
        last_queued_ms_.store(queued_ms + (static_cast<float>(byte_count) / audio_bytes_per_ms),
                              std::memory_order_release);
    }
}

void AudioOut::SetPaused(bool paused) noexcept
{
    const bool prev = paused_.exchange(paused, std::memory_order_acq_rel);
    if (stream_ == nullptr)
    {
        return;
    }
    if (paused && !prev)
    {
        const auto start_l = static_cast<float>(last_l_.exchange(0, std::memory_order_acq_rel));
        const auto start_r = static_cast<float>(last_r_.exchange(0, std::memory_order_acq_rel));
        AudioFadeBuffer fade_out{};
        FillAudioFadeRamp(fade_out, audio_fade_frames, audio_fade_frames - 1U, false,
                          [start_l, start_r](std::size_t) { return std::pair{start_l, start_r}; });
        (void)SDL_PutAudioStreamData(stream_, fade_out.data(),
                                     static_cast<int>(fade_out.size() * sizeof(std::int16_t)));
        (void)SDL_PauseAudioStreamDevice(stream_);
    }
    else if (prev && !paused)
    {
        (void)SDL_ClearAudioStream(stream_);
        PrimeSilence();
        fade_in_remaining_.store(static_cast<std::uint32_t>(audio_fade_frames),
                                 std::memory_order_release);
        (void)SDL_ResumeAudioStreamDevice(stream_);
    }
}

float AudioOut::QueuedMs() const noexcept
{
    return last_queued_ms_.load(std::memory_order_acquire);
}

float AudioOut::DrcRatio() const noexcept
{
    return last_drc_ratio_.load(std::memory_order_acquire);
}

}
