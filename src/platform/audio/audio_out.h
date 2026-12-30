#pragma once

#include <atomic>
#include <cstdint>
#include <span>

struct SDL_AudioStream;

namespace host
{

[[nodiscard]] float ComputeAudioRateRatio(float queued_ms, float target_ms) noexcept;

class AudioOut
{
public:
    AudioOut() = default;
    ~AudioOut();

    AudioOut(const AudioOut&) = delete;
    AudioOut& operator=(const AudioOut&) = delete;

    bool Open();
    void Close();
    void PushSamples(std::span<const std::int16_t> stereo_s16);
    void SetPaused(bool paused) noexcept;

    [[nodiscard]] float QueuedMs() const noexcept;
    [[nodiscard]] float DrcRatio() const noexcept;

private:
    void PrimeSilence() noexcept;

    SDL_AudioStream* m_stream = nullptr;
    bool m_owns_audio = false;
    std::atomic<float> m_ewma_queued_ms{40.0F};
    std::atomic<float> m_last_queued_ms{0.0F};
    std::atomic<float> m_last_drc_ratio{1.0F};
    std::atomic<std::uint32_t> m_fade_in_remaining{0U};
    std::atomic<std::int16_t> m_last_l{0};
    std::atomic<std::int16_t> m_last_r{0};
    std::atomic<bool> m_paused{false};
};

}
