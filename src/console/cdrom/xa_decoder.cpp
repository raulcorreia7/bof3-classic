#include "console/cdrom/xa_decoder.h"

#include "base/bits.h"
#include "console/bus/console.h"
#include "console/cdrom/bcd.h"
#include "console/psyq/_backend.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace psx
{
namespace
{
constexpr std::size_t coding_info_offset = 19U;
constexpr std::size_t groups = 18U;
constexpr std::size_t group_bytes = 128U;
constexpr std::size_t xa_header_bytes = 16U;
constexpr std::size_t header_block_offset = 4U;
constexpr std::size_t blocks4_bit = 8U;
constexpr std::size_t blocks8_bit = 4U;
constexpr std::size_t samples_per_block = 28U;
constexpr std::size_t sample_stride = 4U;

constexpr std::uint8_t coding_stereo = 0x01U;
constexpr std::uint8_t coding_half_rate = 0x04U;
constexpr std::uint8_t coding_bits_mask = 0x30U;
constexpr std::uint8_t coding_eight_bit = 0x10U;

constexpr std::size_t ring_mask = XaDecoder::ring_capacity - 1U;
constexpr int volume_shift = 7;
constexpr std::size_t volume_ramp_samples = 32U;
constexpr std::size_t underrun_decay_samples = 64U;

constexpr int xa_nibble_mask = 0x0F;
constexpr unsigned nibble_shift = 4U;
constexpr int filter_mask = 3;
constexpr int max_range4_bit = 12;
constexpr int max_range8_bit = 8;
constexpr int clamped_range = 9;
constexpr unsigned adpcm_scale_shift4_bit = 12U;
constexpr unsigned adpcm_scale_shift8_bit = 8U;
constexpr int predictor_round = 32;
constexpr int predictor_shift = 6;

constexpr std::array<int, 4> filter_newer = {0, 60, 115, 98};
constexpr std::array<int, 4> filter_older = {0, 0, -52, -55};

constexpr std::size_t half_band_center = 6U;
constexpr int fir_shift = 15;
constexpr int fir_round = 1 << (fir_shift - 1);
constexpr std::array<std::int16_t, XaDecoder::half_band_taps> half_band_odd = {
    34, -169, 518, -1258, 2725, -5983, 20517, 20517, -5983, 2725, -1258, 518, -169, 34,
};

constexpr std::size_t poly_phases = 7U;
constexpr std::array<std::uint8_t, poly_phases> poly_advance = {1, 0, 1, 1, 1, 1, 1};
constexpr std::array<std::array<std::int16_t, XaDecoder::poly_taps>, poly_phases> poly_taps_table =
    {{
        {119, -432, 1004, -1735, 2368, 30130, 2368, -1735, 1004, -432, 119, -10},
        {-17, 157, -597, 1542, -3241, 7019, 29234, -1304, -285, 428, -240, 72},
        {-20, 172, -686, 1913, -4510, 12279, 26635, -3792, 890, -80, -64, 31},
        {-15, 147, -647, 1986, -5219, 17664, 22629, -5059, 1660, -448, 69, 1},
        {1, 69, -448, 1660, -5059, 22628, 17665, -5219, 1986, -647, 147, -15},
        {31, -64, -80, 890, -3792, 26636, 12278, -4510, 1913, -686, 172, -20},
        {72, -240, 428, -285, -1304, 29236, 7017, -3241, 1542, -597, 157, -17},
    }};

struct BlockParams
{
    int range = 0;
    int f0 = 0;
    int f1 = 0;
};

BlockParams DecodeBlockParams(const std::uint8_t* group, std::size_t block, bool eight_bit) noexcept
{
    const std::uint8_t header = group[header_block_offset + block];
    const int raw_range = header & xa_nibble_mask;
    const int range =
        raw_range > (eight_bit ? max_range8_bit : max_range4_bit) ? clamped_range : raw_range;
    const auto filter = static_cast<std::size_t>((header >> nibble_shift) & filter_mask);
    return {.range = range, .f0 = filter_newer[filter], .f1 = filter_older[filter]};
}

std::int16_t PredictSample(int scaled, int f0, int f1, int& newer, int& older) noexcept
{
    const int predicted = ((newer * f0) + (older * f1) + predictor_round) >> predictor_shift;
    const int value = core::Clamp16(scaled + predicted);
    older = newer;
    newer = value;
    return static_cast<std::int16_t>(value);
}

std::int16_t DecodeSampleWithParams(const std::uint8_t* group, std::size_t block, std::size_t index,
                                    bool eight_bit, const BlockParams& params, int& newer,
                                    int& older) noexcept
{
    const std::uint8_t byte =
        group[xa_header_bytes + (index * sample_stride) + (eight_bit ? block : (block >> 1U))];
    const int raw =
        eight_bit ? static_cast<int>(static_cast<std::uint16_t>(byte) << adpcm_scale_shift8_bit)
                  : (((block & 1U) != 0U ? byte >> nibble_shift : byte & xa_nibble_mask)
                     << adpcm_scale_shift4_bit);
    return PredictSample(static_cast<std::int16_t>(raw) >> params.range, params.f0, params.f1,
                         newer, older);
}

template <std::size_t N>
std::array<std::int16_t, 2>
ApplyFirLinear(const std::array<std::array<std::int16_t, 2>, N * 2U>& window, std::size_t pos,
               const std::array<std::int16_t, N>& taps) noexcept
{
    const auto* const src = &window[pos];
    int acc0 = fir_round;
    int acc1 = fir_round;
    for (std::size_t i = 0U; i < N; ++i)
    {
        const int t = taps[i];
        acc0 += src[i][0] * t;
        acc1 += src[i][1] * t;
    }
    return {core::Clamp16(acc0 >> fir_shift), core::Clamp16(acc1 >> fir_shift)};
}

std::array<std::int16_t, 2> ApplyFirSymmetric(
    const std::array<std::array<std::int16_t, 2>, XaDecoder::half_band_taps * 2U>& window,
    std::size_t pos, const std::array<std::int16_t, XaDecoder::half_band_taps>& taps) noexcept
{
    constexpr std::size_t xa_filter_half = XaDecoder::half_band_taps / 2U;
    const auto* const src = &window[pos];
    int acc0 = fir_round;
    int acc1 = fir_round;
    for (std::size_t i = 0U; i < xa_filter_half; ++i)
    {
        const std::size_t j = XaDecoder::half_band_taps - 1U - i;
        const int t = taps[i];
        acc0 += (src[i][0] + src[j][0]) * t;
        acc1 += (src[i][1] + src[j][1]) * t;
    }
    return {core::Clamp16(acc0 >> fir_shift), core::Clamp16(acc1 >> fir_shift)};
}

}

void XaDecoder::FlushStream()
{
    ring_read_ = 0U;
    ring_count_ = 0U;
    history_ = {};
    half_window_ = {};
    half_pos_ = 0U;
    poly_window_ = {};
    poly_pos_ = 0U;
    poly_phase_ = 0U;
    poly_primed_ = false;
    last_out_ = {};
    decay_anchor_ = {};
    decay_rem_ = 0U;
    had_audio_ = false;
}

void XaDecoder::Reset()
{
    FlushStream();
    target_vol_ = {};
    cur_vol_ = {
        static_cast<float>(xa_unity_volume),
        0.0F,
        static_cast<float>(xa_unity_volume),
        0.0F,
    };
    cur_vol_i_ = {
        xa_unity_volume,
        0,
        xa_unity_volume,
        0,
    };
    vol_step_ = {};
    vol_ramp_rem_ = 0U;
    muted_ = false;
}

void XaDecoder::PushFrame37k(Frame frame)
{
    if (ring_count_ == ring_capacity)
    {
        ring_[ring_read_] = frame;
        ring_read_ = (ring_read_ + 1U) & ring_mask;
        return;
    }
    const std::size_t write = (ring_read_ + ring_count_) & ring_mask;
    ring_[write] = frame;
    ++ring_count_;
}

XaDecoder::Frame XaDecoder::PopFrame37k()
{
    const Frame out = ring_[ring_read_];
    ring_read_ = (ring_read_ + 1U) & ring_mask;
    --ring_count_;
    return out;
}

XaDecoder::Frame XaDecoder::FilterHalfBandOdd() const
{
    return ApplyFirSymmetric(half_window_, half_pos_, half_band_odd);
}

void XaDecoder::PushFrame(Frame frame, bool half_rate)
{
    if (!half_rate)
    {
        PushFrame37k(frame);
        return;
    }
    half_window_[half_pos_] = frame;
    half_window_[half_pos_ + half_band_taps] = frame;
    if (++half_pos_ == half_band_taps)
    {
        half_pos_ = 0U;
    }
    PushFrame37k(half_window_[half_pos_ + half_band_center]);
    PushFrame37k(FilterHalfBandOdd());
}

void XaDecoder::DecodeStereo(const std::uint8_t* user, XaCoding coding)
{
    const std::size_t blocks = coding.eight_bit ? blocks8_bit : blocks4_bit;
    const std::size_t pairs = blocks / 2U;
    std::array<std::int16_t, (blocks4_bit / 2U) * samples_per_block> left{};
    std::array<std::int16_t, (blocks4_bit / 2U) * samples_per_block> right{};
    for (std::size_t g = 0U; g < groups; ++g)
    {
        const std::uint8_t* group = user + (g * group_bytes);
        for (std::size_t block = 0U; block < blocks; ++block)
        {
            auto& target = (block & 1U) != 0U ? right : left;
            const std::size_t base = (block >> 1U) * samples_per_block;
            History& hist = history_[block & 1U];
            const BlockParams bp = DecodeBlockParams(group, block, coding.eight_bit);
            int newer = hist.newer;
            int older = hist.older;
            for (std::size_t n = 0U; n < samples_per_block; ++n)
            {
                target[base + n] =
                    DecodeSampleWithParams(group, block, n, coding.eight_bit, bp, newer, older);
            }
            hist.newer = newer;
            hist.older = older;
        }
        const std::size_t count = pairs * samples_per_block;
        for (std::size_t i = 0U; i < count; ++i)
        {
            PushFrame({left[i], right[i]}, coding.half_rate);
        }
    }
}

void XaDecoder::DecodeMono(const std::uint8_t* user, XaCoding coding)
{
    const std::size_t blocks = coding.eight_bit ? blocks8_bit : blocks4_bit;
    for (std::size_t g = 0U; g < groups; ++g)
    {
        const std::uint8_t* group = user + (g * group_bytes);
        for (std::size_t block = 0U; block < blocks; ++block)
        {
            const BlockParams bp = DecodeBlockParams(group, block, coding.eight_bit);
            int newer = history_[0].newer;
            int older = history_[0].older;
            for (std::size_t n = 0U; n < samples_per_block; ++n)
            {
                const std::int16_t s =
                    DecodeSampleWithParams(group, block, n, coding.eight_bit, bp, newer, older);
                PushFrame({s, s}, coding.half_rate);
            }
            history_[0].newer = newer;
            history_[0].older = older;
        }
    }
}

void XaDecoder::DecodeSector(const std::uint8_t* raw_sector)
{
    const std::uint8_t coding_byte = raw_sector[coding_info_offset];
    const XaCoding coding{
        .eight_bit = (coding_byte & coding_bits_mask) == coding_eight_bit,
        .half_rate = (coding_byte & coding_half_rate) != 0U,
    };
    if ((coding_byte & coding_stereo) != 0U)
    {
        DecodeStereo(raw_sector + psx::xa_user_offset, coding);
    }
    else
    {
        DecodeMono(raw_sector + psx::xa_user_offset, coding);
    }
}

void XaDecoder::SetVolume(const XaVolume& volume)
{
    target_vol_ = volume;
    const std::array<float, 4> target = {
        static_cast<float>(volume.left_to_left),
        static_cast<float>(volume.left_to_right),
        static_cast<float>(volume.right_to_right),
        static_cast<float>(volume.right_to_left),
    };
    const float inv = 1.0F / static_cast<float>(volume_ramp_samples);
    for (std::size_t i = 0U; i < target.size(); ++i)
    {
        vol_step_[i] = (target[i] - cur_vol_[i]) * inv;
    }
    vol_ramp_rem_ = volume_ramp_samples;
}

void XaDecoder::SetMute(bool mute)
{
    muted_ = mute;
}

bool XaDecoder::AdvancePolyWindow()
{
    if (!poly_primed_)
    {
        if (ring_count_ < poly_taps)
        {
            return false;
        }
        for (std::size_t i = 0U; i < poly_taps; ++i)
        {
            const Frame f = PopFrame37k();
            poly_window_[i] = f;
            poly_window_[i + poly_taps] = f;
        }
        poly_pos_ = 0U;
        poly_primed_ = true;
        poly_phase_ = 0U;
        return true;
    }
    if (poly_advance[poly_phase_] == 0U)
    {
        return true;
    }
    if (ring_count_ == 0U)
    {
        return false;
    }
    const Frame f = PopFrame37k();
    poly_window_[poly_pos_] = f;
    poly_window_[poly_pos_ + poly_taps] = f;
    if (++poly_pos_ == poly_taps)
    {
        poly_pos_ = 0U;
    }
    return true;
}

XaDecoder::Frame XaDecoder::ApplyPolyphase() const
{
    return ApplyFirLinear(poly_window_, poly_pos_, poly_taps_table[poly_phase_]);
}

void XaDecoder::StepVolumeRamp()
{
    if (vol_ramp_rem_ == 0U)
    {
        return;
    }
    --vol_ramp_rem_;
    if (vol_ramp_rem_ == 0U)
    {
        cur_vol_i_ = {
            target_vol_.left_to_left,
            target_vol_.left_to_right,
            target_vol_.right_to_right,
            target_vol_.right_to_left,
        };
        cur_vol_ = {
            static_cast<float>(target_vol_.left_to_left),
            static_cast<float>(target_vol_.left_to_right),
            static_cast<float>(target_vol_.right_to_right),
            static_cast<float>(target_vol_.right_to_left),
        };
        return;
    }
    for (std::size_t i = 0U; i < cur_vol_.size(); ++i)
    {
        cur_vol_[i] += vol_step_[i];
        cur_vol_i_[i] = core::RoundAwayFromZero(cur_vol_[i]);
    }
}

XaDecoder::Frame XaDecoder::MixSample(Frame sample)
{
    StepVolumeRamp();
    if (muted_)
    {
        return {0, 0};
    }
    const int ll = cur_vol_i_[0];
    const int lr = cur_vol_i_[1];
    const int rr = cur_vol_i_[2];
    const int rl = cur_vol_i_[3];
    return {
        core::Clamp16(((sample[0] * ll) + (sample[1] * rl)) >> volume_shift),
        core::Clamp16(((sample[0] * lr) + (sample[1] * rr)) >> volume_shift),
    };
}

std::size_t XaDecoder::PullSamples(std::int16_t* out, std::size_t num_frames)
{
    std::size_t written = 0U;
    while (written < num_frames && AdvancePolyWindow())
    {
        const Frame sample = ApplyPolyphase();
        if (++poly_phase_ == poly_phases)
        {
            poly_phase_ = 0U;
        }
        const Frame mixed = MixSample(sample);
        out[written * 2U] = mixed[0];
        out[(written * 2U) + 1U] = mixed[1];
        last_out_ = mixed;
        had_audio_ = true;
        decay_rem_ = 0U;
        ++written;
    }
    if (written < num_frames && had_audio_ && (last_out_[0] != 0 || last_out_[1] != 0))
    {
        decay_anchor_ = last_out_;
        decay_rem_ = underrun_decay_samples;
        had_audio_ = false;
    }
    while (written < num_frames && decay_rem_ > 0U)
    {
        const int num = static_cast<int>(decay_rem_ - 1U);
        constexpr int den = static_cast<int>(underrun_decay_samples);
        const Frame decayed = {
            static_cast<std::int16_t>((static_cast<int>(decay_anchor_[0]) * num) / den),
            static_cast<std::int16_t>((static_cast<int>(decay_anchor_[1]) * num) / den),
        };
        out[written * 2U] = decayed[0];
        out[(written * 2U) + 1U] = decayed[1];
        last_out_ = decayed;
        --decay_rem_;
        ++written;
    }
    return written;
}

void XaReset()
{
    ActiveConsole()->xa.Reset();
}

void XaPlay(const std::uint8_t* raw_sector)
{
    ActiveConsole()->xa.DecodeSector(raw_sector);
}

void XaSetVolume(const XaVolume& volume)
{
    ActiveConsole()->xa.SetVolume(volume);
}

std::size_t XaPullSamples(std::int16_t* out, std::size_t num_frames)
{
    return ActiveConsole()->xa.PullSamples(out, num_frames);
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C" std::size_t PsxBackend_CdPullSamples(short* out, std::size_t num_frames)
{
    return psx::XaPullSamples(out, num_frames);
}

// NOLINTEND(readability-identifier-naming)
