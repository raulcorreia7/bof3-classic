#pragma once

#include <cstdint>
#include <vector>

namespace psx
{

void InitSpu();
void ResetAudioClock() noexcept;
void PullSpuSamples(std::int16_t* dst, int frames);
void PumpAudioVBlank(std::vector<std::int16_t>& out);

}
