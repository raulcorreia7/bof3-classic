#pragma once

#include <cstdint>
#include <vector>

namespace psx
{

struct AudioStats
{
    float ring_fill_ms = 0.0F;
    float target_fill_ms = 0.0F;
    float drc_ratio = 1.0F;
    std::uint32_t device_sample_rate = 0;
    std::uint32_t underruns = 0;
    std::uint32_t overflows = 0;
};

void InitSpu();
void ResetAudioClock() noexcept;
void PullSpuSamples(std::int16_t* dst, int frames);
void PumpAudioVBlank(std::vector<std::int16_t>& out);

}
