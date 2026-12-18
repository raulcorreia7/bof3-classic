#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace psx
{

inline constexpr std::uint32_t kAudioSampleRate = 44100U;
inline constexpr std::size_t kAdpcmBlockBytes = 16U;
inline constexpr std::size_t kAdpcmBlockSamples = 28U;

struct AudioStats
{
    float ring_fill_ms = 0.0F;
    float ring_fill_pct = 0.0F;
    float hardware_period_ms = 0.0F;
    float total_latency_ms = 0.0F;
    float target_fill_ms = 0.0F;
    float drc_ratio = 1.0F;
    float spu_pull_us = 0.0F;
    std::uint32_t device_sample_rate = 0;
    std::uint32_t underruns = 0;
    std::uint32_t overflows = 0;
    std::uint32_t active_voices = 0;
};

using SpuWriteObserverFn = void (*)(std::uint32_t reg_offset, std::uint16_t value, void* user);

void InitSpu();
void ResetAudioClock() noexcept;
void PullSpuSamples(std::int16_t* dst, int frames);
void PumpAudioVBlank(std::vector<std::int16_t>& out);
void SetAudioMusicVolume(float volume);
void SetAudioSfxVolume(float volume);
[[nodiscard]] std::uint32_t ActiveSpuVoices() noexcept;
void SetSpuWriteObserver(SpuWriteObserverFn observer, void* user = nullptr);
void DecodeAdpcmBlock(const std::uint8_t* block, std::int16_t& prev1, std::int16_t& prev2,
                      std::array<std::int16_t, kAdpcmBlockSamples>& out) noexcept;

}
