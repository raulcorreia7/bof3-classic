#pragma once

#include "psx/resampler.h"

#include "core/raii.h"

#include <atomic>
#include <cstdint>
#include <span>

struct SDL_AudioStream;

namespace frontend
{

struct AudioStreamDeleter
{
    void operator()(SDL_AudioStream* stream) const noexcept;
};

using UniqueAudioStream = core::UniqueHandle<SDL_AudioStream, AudioStreamDeleter>;

class IHostAudio
{
public:
    virtual ~IHostAudio() = default;

    virtual bool Open() = 0;
    virtual void Close() = 0;
    virtual void PushVBlank(std::span<const std::int16_t> stereo_samples,
                            unsigned ff_substeps = 1U) = 0;
};

class AudioOut final : public IHostAudio
{
public:
    AudioOut() = default;
    ~AudioOut() override;

    AudioOut(const AudioOut&) = delete;
    AudioOut& operator=(const AudioOut&) = delete;

    bool Open() override;
    void Close() override;
    void PushVBlank(std::span<const std::int16_t> stereo_samples,
                    unsigned ff_substeps = 1U) override;

    [[nodiscard]] bool IsOutputMuted() const noexcept { return false; }

    [[nodiscard]] bool IsLowPassEnabled() const noexcept { return false; }

    static bool OnAppEventWatch(void* userdata, void* event_ptr);

private:
    bool OpenStream();
    void SetPaused(bool paused);
    void PullIntoStream(SDL_AudioStream* stream, int additional_amount);
    template <typename Sample, typename PullFn>
    void PullTypedIntoStream(SDL_AudioStream* stream, int additional_amount, int frame_bytes,
                             PullFn pull);
    bool HandleAppEvent(std::uint32_t event_type);
    static void OnPullCallback(void* userdata, SDL_AudioStream* stream, int additional_amount,
                               int total_amount);

    UniqueAudioStream m_stream;
    bool m_use_float = false;
    bool m_event_watch_installed = false;
    bool m_initialized = false;

    std::atomic<bool> m_paused{false};
    std::atomic<bool> m_in_background{false};
    std::atomic<bool> m_resume_after_background{false};

    psx::AudioRingResampler m_resampler;
};

} // namespace frontend
