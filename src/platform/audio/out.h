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

    SDL_AudioStream* stream_ = nullptr;
    bool owns_audio_ = false;
    std::atomic<float> ewma_queued_ms_{40.0F};
    std::atomic<float> last_queued_ms_{0.0F};
    std::atomic<float> last_drc_ratio_{1.0F};
    std::atomic<std::uint32_t> fade_in_remaining_{0U};
    std::atomic<std::int16_t> last_l_{0};
    std::atomic<std::int16_t> last_r_{0};
    std::atomic<bool> paused_{false};
};

}
