#include "console/spu/audio.h"

#include "console/backend.h"
#include "console/bus/console.h"
#include "console/cdrom/xa_decoder.h"
#include "console/kernel/vsync.h"
#include "console/spu/spu.h"

#include <cstddef>
#include <cstdint>
#include <libspu.h>
#include <vector>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    long GetVideoMode(void);
    void PsxBackend_SpuSetVoiceAttr(SpuVoiceAttr* arg);
    void PsxBackend_SpuSetCommonAttr(SpuCommonAttr* attr);
    long PsxBackend_SpuSetReverbModeParam(SpuReverbAttr* attr);
}

// NOLINTEND(readability-identifier-naming)

namespace
{
constexpr std::size_t channels = 2U;
constexpr std::uint64_t sample_rate = psx::spu_sample_rate;
using psx::ntsc_rate_den;
using psx::ntsc_rate_num;
using psx::pal_rate_den;
using psx::pal_rate_num;

struct AudioState
{
    std::uint64_t rate_remainder = 0;
};

AudioState audio;

int FramesForOneVBlank()
{
    const bool pal = GetVideoMode() != 0;
    const std::uint64_t rate_num = pal ? pal_rate_num : ntsc_rate_num;
    const std::uint64_t rate_den = pal ? pal_rate_den : ntsc_rate_den;
    const std::uint64_t total = (sample_rate * rate_den) + audio.rate_remainder;
    const std::uint64_t frames = total / rate_num;
    audio.rate_remainder = total % rate_num;
    return static_cast<int>(frames);
}

}

namespace psx
{

void InitSpu()
{
    ActiveConsole()->events.SetVideoModeSource(
        []() -> std::int32_t { return static_cast<std::int32_t>(GetVideoMode()); });
    GlobalSpu().Init();
}

void ResetAudioClock() noexcept
{
    audio.rate_remainder = 0;
}

void PullSpuSamples(std::int16_t* dst, int frames)
{
    GlobalSpu().PullSamples(dst, frames, XaPullSamples);
}

void PumpAudioVBlank(std::vector<std::int16_t>& out)
{
    const int frames = FramesForOneVBlank();
    out.resize(static_cast<std::size_t>(frames) * channels);
    PullSpuSamples(out.data(), frames);
}

}

namespace
{
struct PsyqSpuVoiceAttr
{
    std::uint32_t voice;
    std::uint32_t mask;
    SpuVolume volume;
    SpuVolume volmode;
    SpuVolume volumex;
    std::uint16_t pitch;
    std::uint16_t note;
    std::uint16_t sample_note;
    std::int16_t envx;
    std::uint32_t addr;
    std::uint32_t loop_addr;
    std::int32_t a_mode;
    std::int32_t s_mode;
    std::int32_t r_mode;
    std::uint16_t ar;
    std::uint16_t dr;
    std::uint16_t sr;
    std::uint16_t rr;
    std::uint16_t sl;
    std::uint16_t adsr1;
    std::uint16_t adsr2;
};

struct PsyqSpuCommonAttr
{
    std::uint32_t mask;
    SpuVolume mvol;
    SpuVolume mvolmode;
    SpuVolume mvolx;
    SpuExtAttr cd;
    SpuExtAttr ext;
};

struct PsyqSpuReverbAttr
{
    std::uint32_t mask;
    std::int32_t mode;
    SpuVolume depth;
    std::int32_t delay;
    std::int32_t feedback;
};

constexpr std::size_t psyq_spu_voice_attr_size = 64U;
constexpr std::size_t psyq_spu_common_attr_size = 40U;
constexpr std::size_t psyq_spu_reverb_attr_size = 20U;

static_assert(sizeof(PsyqSpuVoiceAttr) == psyq_spu_voice_attr_size);
static_assert(sizeof(PsyqSpuCommonAttr) == psyq_spu_common_attr_size);
static_assert(sizeof(PsyqSpuReverbAttr) == psyq_spu_reverb_attr_size);

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void SpuSetVoiceAttr(PsyqSpuVoiceAttr* arg)
    {
        if (arg == nullptr)
        {
            return;
        }
        SpuVoiceAttr native{
            .voice = arg->voice,
            .mask = arg->mask,
            .volume = arg->volume,
            .volmode = arg->volmode,
            .volumex = arg->volumex,
            .pitch = arg->pitch,
            .note = arg->note,
            .sample_note = arg->sample_note,
            .envx = arg->envx,
            .addr = arg->addr,
            .loop_addr = arg->loop_addr,
            .a_mode = arg->a_mode,
            .s_mode = arg->s_mode,
            .r_mode = arg->r_mode,
            .ar = arg->ar,
            .dr = arg->dr,
            .sr = arg->sr,
            .rr = arg->rr,
            .sl = arg->sl,
            .adsr1 = arg->adsr1,
            .adsr2 = arg->adsr2,
        };
        PsxBackend_SpuSetVoiceAttr(&native);
    }

    void SpuSetCommonAttr(PsyqSpuCommonAttr* attr)
    {
        if (attr == nullptr)
        {
            return;
        }
        SpuCommonAttr native{
            .mask = attr->mask,
            .mvol = attr->mvol,
            .mvolmode = attr->mvolmode,
            .mvolx = attr->mvolx,
            .cd = attr->cd,
            .ext = attr->ext,
        };
        PsxBackend_SpuSetCommonAttr(&native);
    }

    std::int32_t SpuSetReverbModeParam(PsyqSpuReverbAttr* attr)
    {
        if (attr == nullptr)
        {
            return -1;
        }
        SpuReverbAttr native{
            .mask = attr->mask,
            .mode = attr->mode,
            .depth = attr->depth,
            .delay = attr->delay,
            .feedback = attr->feedback,
        };
        return static_cast<std::int32_t>(PsxBackend_SpuSetReverbModeParam(&native));
    }
}
// NOLINTEND(readability-identifier-naming)
