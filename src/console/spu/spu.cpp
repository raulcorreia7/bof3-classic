#include "console/spu/spu.h"

#include "base/bits.h"
#include "base/endian.h"
#include "console/bus/arena.h"
#include "console/bus/console.h"
#include "console/cdrom/disc.h"
#include "console/psyq/_backend.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <utility>

namespace psx
{
namespace
{
constexpr std::uint32_t ram_mask = static_cast<std::uint32_t>(spu_ram_size - 1U);
constexpr std::uint32_t dma_block_bytes = 64U;
static_assert(sector_size % dma_block_bytes == 0U);
constexpr std::size_t adpcm_block_bytes = 16U;
constexpr std::size_t adpcm_block_samples = 28U;
constexpr std::uint32_t block_counter_limit = static_cast<std::uint32_t>(adpcm_block_samples)
                                              << 12U;
constexpr std::size_t block_max_frames = 256U;
constexpr std::size_t voice_reg_stride = 8U;
constexpr std::uint32_t addr_shift = 3U;
constexpr std::uint32_t pitch_max = 0x4000U;
constexpr std::uint32_t fraction_bits = 15U;
constexpr std::int32_t level_max = 0x7FFF;

constexpr std::size_t reg_main_vol_l = 0x180U >> 1U;
constexpr std::size_t reg_main_vol_r = 0x182U >> 1U;
constexpr std::size_t reg_rev_vol_l = 0x184U >> 1U;
constexpr std::size_t reg_rev_vol_r = 0x186U >> 1U;
constexpr std::size_t reg_key_on_lo = 0x188U >> 1U;
constexpr std::size_t reg_key_on_hi = 0x18AU >> 1U;
constexpr std::size_t reg_key_off_lo = 0x18CU >> 1U;
constexpr std::size_t reg_key_off_hi = 0x18EU >> 1U;
constexpr std::size_t reg_pmon_lo = 0x190U >> 1U;
constexpr std::size_t reg_pmon_hi = 0x192U >> 1U;
constexpr std::size_t reg_non_lo = 0x194U >> 1U;
constexpr std::size_t reg_non_hi = 0x196U >> 1U;
constexpr std::size_t reg_eon_lo = 0x198U >> 1U;
constexpr std::size_t reg_eon_hi = 0x19AU >> 1U;
constexpr std::size_t reg_endx_lo = 0x19CU >> 1U;
constexpr std::size_t reg_endx_hi = 0x19EU >> 1U;
constexpr std::size_t reg_rev_base = 0x1A2U >> 1U;
constexpr std::size_t reg_trans_addr = 0x1A6U >> 1U;
constexpr std::size_t reg_trans_fifo = 0x1A8U >> 1U;
constexpr std::size_t reg_spu_cnt = 0x1AAU >> 1U;
constexpr std::size_t reg_spu_stat = 0x1AEU >> 1U;
constexpr std::size_t reg_cd_vol_l = 0x1B0U >> 1U;
constexpr std::size_t reg_cd_vol_r = 0x1B2U >> 1U;
constexpr std::size_t reg_main_vol_cur_l = 0x1B8U >> 1U;
constexpr std::size_t reg_main_vol_cur_r = 0x1BAU >> 1U;
constexpr std::size_t reg_rev_base_idx = 0x1C0U >> 1U;

enum ReverbReg : std::uint8_t
{
    rev_d_apf1 = 0U,
    rev_d_apf2,
    rev_v_iir,
    rev_v_comb1,
    rev_v_comb2,
    rev_v_comb3,
    rev_v_comb4,
    rev_v_wall,
    rev_v_apf1,
    rev_v_apf2,
    rev_ml_same,
    rev_mr_same,
    rev_ml_comb1,
    rev_mr_comb1,
    rev_ml_comb2,
    rev_mr_comb2,
    rev_dl_same,
    rev_dr_same,
    rev_ml_diff,
    rev_mr_diff,
    rev_ml_comb3,
    rev_mr_comb3,
    rev_ml_comb4,
    rev_mr_comb4,
    rev_dl_diff,
    rev_dr_diff,
    rev_ml_apf1,
    rev_mr_apf1,
    rev_ml_apf2,
    rev_mr_apf2,
    rev_vl_in,
    rev_vr_in,
};

constexpr std::size_t voice_vol_l = 0U;
constexpr std::size_t voice_vol_r = 1U;
constexpr std::size_t voice_pitch = 2U;
constexpr std::size_t voice_addr = 3U;
constexpr std::size_t voice_adsr1 = 4U;
constexpr std::size_t voice_adsr2 = 5U;
constexpr std::size_t voice_env_x = 6U;
constexpr std::size_t voice_loop_addr = 7U;

constexpr std::uint16_t cnt_cd_enable = 1U << 0U;
constexpr std::uint16_t cnt_cd_reverb = 1U << 2U;
constexpr std::uint16_t cnt_rev_master_enable = 1U << 7U;
constexpr std::uint16_t cnt_mute_spu = 1U << 14U;
constexpr std::uint16_t cnt_spu_enable = 1U << 15U;
constexpr std::uint16_t stat_capture_half = 1U << 11U;
constexpr std::uint16_t vol_sweep_bit = 0x8000U;
constexpr std::uint16_t vol_exp_bit = 0x4000U;

constexpr std::array<int, 5> adpcm_pos = {0, 60, 115, 98, 122};
constexpr std::array<int, 5> adpcm_neg = {0, 0, -52, -55, -60};
alignas(64) constexpr std::array<std::int16_t, 10> reverb_fir_half = {
    -2, 4, -20, 70, -206, 532, -1232, 2664, -5920, 20492,
};

constexpr std::array<std::int16_t, 512> gauss_raw = {
    -1,    -1,    -1,    -1,    -1,    -1,    -1,    -1,    -1,    -1,    -1,    -1,    -1,
    -1,    -1,    -1,    0,     0,     0,     0,     0,     0,     0,     1,     1,     1,
    1,     2,     2,     2,     3,     3,     3,     4,     4,     5,     5,     6,     7,
    7,     8,     9,     9,     10,    11,    12,    13,    14,    15,    16,    17,    18,
    19,    21,    22,    24,    25,    27,    28,    30,    32,    33,    35,    37,    39,
    41,    44,    46,    48,    51,    53,    56,    58,    61,    64,    67,    70,    73,
    77,    80,    84,    87,    91,    95,    99,    103,   107,   111,   116,   120,   125,
    130,   135,   140,   145,   150,   156,   161,   167,   173,   179,   186,   192,   199,
    205,   212,   219,   227,   234,   242,   250,   257,   266,   274,   283,   291,   300,
    309,   319,   328,   338,   348,   358,   369,   379,   390,   401,   412,   424,   436,
    448,   460,   473,   485,   498,   512,   525,   539,   553,   567,   582,   597,   612,
    627,   643,   659,   675,   692,   708,   726,   743,   761,   779,   797,   816,   835,
    854,   874,   894,   914,   935,   956,   977,   999,   1020,  1043,  1066,  1089,  1112,
    1136,  1160,  1184,  1209,  1234,  1260,  1286,  1312,  1339,  1366,  1394,  1422,  1450,
    1479,  1508,  1537,  1567,  1598,  1628,  1660,  1691,  1723,  1756,  1789,  1822,  1856,
    1890,  1924,  1959,  1995,  2031,  2067,  2104,  2141,  2179,  2217,  2256,  2295,  2334,
    2374,  2415,  2456,  2497,  2539,  2582,  2624,  2668,  2712,  2756,  2801,  2846,  2892,
    2938,  2985,  3032,  3079,  3128,  3176,  3225,  3275,  3325,  3376,  3427,  3479,  3531,
    3584,  3637,  3691,  3745,  3799,  3855,  3910,  3967,  4023,  4081,  4138,  4197,  4255,
    4315,  4374,  4435,  4495,  4557,  4619,  4681,  4744,  4807,  4871,  4935,  5000,  5065,
    5131,  5197,  5264,  5332,  5399,  5468,  5536,  5606,  5676,  5746,  5817,  5888,  5959,
    6032,  6104,  6177,  6251,  6325,  6400,  6475,  6550,  6626,  6702,  6779,  6856,  6934,
    7012,  7091,  7170,  7249,  7329,  7409,  7490,  7571,  7653,  7735,  7817,  7900,  7983,
    8066,  8150,  8234,  8319,  8404,  8489,  8575,  8661,  8748,  8834,  8922,  9009,  9097,
    9185,  9273,  9362,  9451,  9541,  9630,  9720,  9811,  9901,  9992,  10083, 10174, 10266,
    10358, 10450, 10542, 10635, 10727, 10820, 10913, 11007, 11100, 11194, 11288, 11382, 11476,
    11571, 11665, 11760, 11855, 11950, 12045, 12140, 12236, 12331, 12427, 12522, 12618, 12714,
    12809, 12905, 13001, 13097, 13193, 13289, 13385, 13481, 13577, 13673, 13769, 13865, 13961,
    14056, 14152, 14248, 14343, 14439, 14534, 14630, 14725, 14820, 14915, 15010, 15104, 15199,
    15293, 15387, 15481, 15575, 15669, 15762, 15855, 15948, 16041, 16133, 16226, 16317, 16409,
    16500, 16592, 16682, 16773, 16863, 16953, 17042, 17131, 17220, 17308, 17396, 17484, 17571,
    17658, 17744, 17830, 17916, 18001, 18086, 18170, 18254, 18337, 18420, 18502, 18584, 18665,
    18746, 18826, 18905, 18985, 19063, 19141, 19219, 19295, 19372, 19447, 19522, 19597, 19671,
    19744, 19816, 19888, 19959, 20030, 20100, 20169, 20238, 20306, 20373, 20439, 20505, 20570,
    20634, 20698, 20760, 20822, 20884, 20944, 21004, 21063, 21121, 21178, 21235, 21290, 21345,
    21399, 21452, 21505, 21556, 21607, 21657, 21706, 21754, 21801, 21848, 21893, 21938, 21982,
    22025, 22066, 22107, 22148, 22187, 22225, 22262, 22299, 22334, 22369, 22402, 22435, 22467,
    22498, 22527, 22556, 22584, 22611, 22637, 22662, 22686, 22709, 22731, 22752, 22772, 22791,
    22809, 22826, 22842, 22857, 22872, 22885, 22897, 22908, 22918, 22927, 22935, 22942, 22948,
    22953, 22957, 22960, 22962, 22963,
};

consteval std::array<std::array<std::int16_t, 4>, 256> BuildGaussTable()
{
    std::array<std::array<std::int16_t, 4>, 256> table{};
    for (std::size_t frac = 0U; frac < 256U; ++frac)
    {
        table[frac] = {gauss_raw[0xFFU - frac], gauss_raw[0x1FFU - frac], gauss_raw[0x100U + frac],
                       gauss_raw[frac]};
    }
    return table;
}

alignas(64) constexpr auto gauss = BuildGaussTable();

std::int16_t FixedVolume(std::uint16_t reg) noexcept
{
    return static_cast<std::int16_t>(static_cast<std::uint16_t>(reg & 0x7FFFU) << 1U);
}

std::int32_t Mul15(std::int32_t sample, std::uint16_t reg) noexcept
{
    return (sample * static_cast<std::int32_t>(static_cast<std::int16_t>(reg))) >> fraction_bits;
}

std::int32_t RegBytes(std::uint16_t reg_val) noexcept
{
    return static_cast<std::int32_t>(reg_val) << addr_shift;
}

std::int32_t NormReverbOffset(std::int32_t off, std::int32_t span) noexcept
{
    off %= span;
    return off < 0 ? (off + span) : off;
}

std::int32_t EvalReverbFir(const std::int16_t* samples) noexcept
{
    std::int32_t acc = 0;
    for (int i = 0; i < 10; ++i)
    {
        acc += static_cast<std::int32_t>(reverb_fir_half[static_cast<std::size_t>(i)]) *
               (static_cast<std::int32_t>(samples[i]) + static_cast<std::int32_t>(samples[19 - i]));
    }
    return acc;
}

template <bool Write>
void CopyRamWrap(auto* ram, std::uint32_t offset, auto* buf, std::uint32_t size) noexcept
{
    std::uint32_t pos = offset & ram_mask;
    while (size > 0U)
    {
        const std::uint32_t chunk = std::min(size, static_cast<std::uint32_t>(spu_ram_size) - pos);
        if constexpr (Write)
        {
            std::memcpy(&ram[pos], buf, chunk);
        }
        else
        {
            std::memcpy(buf, &ram[pos], chunk);
        }
        buf += chunk;
        pos = (pos + chunk) & ram_mask;
        size -= chunk;
    }
}

void SetEndxBit(std::array<std::uint16_t, spu_reg_halfwords>& regs, std::uint16_t* ext,
                std::size_t voice, bool on) noexcept
{
    const std::size_t idx = (voice < 16U) ? reg_endx_lo : reg_endx_hi;
    const auto bit = static_cast<std::uint16_t>(1U << (voice & 15U));
    regs[idx] = static_cast<std::uint16_t>(on ? (regs[idx] | bit) : (regs[idx] & ~bit));
    if (ext != nullptr)
    {
        ext[idx] = regs[idx];
    }
}

struct RateParams
{
    bool exponential = false;
    bool decrease = false;
    std::int32_t shift = 0;
    std::int32_t step = 0;
};

RateParams DecodeAdsrRate(AdsrPhase phase, std::uint16_t adsr1, std::uint16_t adsr2) noexcept
{
    const int a1 = static_cast<int>(adsr1);
    const int a2 = static_cast<int>(adsr2);
    switch (phase)
    {
    case AdsrPhase::Attack:
        return {.exponential = (adsr1 & vol_sweep_bit) != 0U,
                .decrease = false,
                .shift = (a1 >> 10) & 0x1F,
                .step = 7 - ((a1 >> 8) & 3)};
    case AdsrPhase::Decay:
        return {.exponential = true, .decrease = true, .shift = (a1 >> 4) & 0x0F, .step = -8};
    case AdsrPhase::Sustain:
    {
        const bool dec = (adsr2 & vol_exp_bit) != 0U;
        const int bits = (a2 >> 6) & 3;
        return {.exponential = (adsr2 & vol_sweep_bit) != 0U,
                .decrease = dec,
                .shift = (a2 >> 8) & 0x1F,
                .step = dec ? (-8 + bits) : (7 - bits)};
    }
    case AdsrPhase::Release:
    case AdsrPhase::Off:
        return {.exponential = (a2 & 0x20) != 0, .decrease = true, .shift = a2 & 0x1F, .step = -8};
    }
    return {};
}

std::pair<std::int64_t, std::int32_t> ComputeEnvelopeStep(const RateParams& rate,
                                                          std::int32_t level) noexcept
{
    std::int64_t cycles = std::int64_t{1} << std::clamp(rate.shift - 11, 0, 40);
    std::int32_t step = rate.step * (1 << std::max(11 - rate.shift, 0));
    if (rate.exponential && !rate.decrease && level > 0x6000)
    {
        cycles *= 4;
    }
    if (rate.exponential && rate.decrease)
    {
        step = (step * level) >> fraction_bits;
        if (level > 0 && step == 0)
        {
            step = rate.step < 0 ? -1 : 1;
        }
    }
    return {cycles, step};
}

std::int32_t StepSweepAndCurrent(VolumeSweep& sweep, std::uint16_t reg, bool fixed,
                                 std::int16_t fixed_val) noexcept
{
    if (fixed)
    {
        sweep.current = fixed_val;
        return fixed_val;
    }
    if (--sweep.wait <= 0)
    {
        const bool dec = (reg & 0x2000U) != 0U;
        const bool neg = (reg & 0x1000U) != 0U;
        const int bits = static_cast<int>(reg) & 3;
        const RateParams rate{
            .exponential = (reg & vol_exp_bit) != 0U,
            .decrease = dec,
            .shift = (static_cast<int>(reg) >> 2) & 0x1F,
            .step = (dec != neg) ? (-8 + bits) : (7 - bits),
        };
        const auto [cycles, signed_step] =
            ComputeEnvelopeStep(rate, std::abs(static_cast<std::int32_t>(sweep.current)));
        const std::int32_t lo = neg ? std::numeric_limits<std::int16_t>::min() : 0;
        const std::int32_t hi = neg ? 0 : level_max;
        sweep.current = static_cast<std::int16_t>(
            std::clamp<std::int32_t>(sweep.current + signed_step, lo, hi));
        sweep.wait = cycles;
    }
    return sweep.current;
}

inline std::int16_t InterpolateGaussPtr(const std::int16_t* h, std::uint32_t counter) noexcept
{
    const auto& g = gauss[static_cast<std::size_t>((counter >> 4U) & 0xFFU)];
    std::int32_t acc = (static_cast<std::int32_t>(g[0]) * h[0]) >> fraction_bits;
    acc += (static_cast<std::int32_t>(g[1]) * h[1]) >> fraction_bits;
    acc += (static_cast<std::int32_t>(g[2]) * h[2]) >> fraction_bits;
    acc += (static_cast<std::int32_t>(g[3]) * h[3]) >> fraction_bits;
    return core::Clamp16(acc);
}

void DecodeAdpcmBlockImpl(const std::uint8_t* block, std::int16_t& prev1, std::int16_t& prev2,
                          std::int16_t* out) noexcept
{
    int shift = block[0] & 0x0F;
    if (shift > 12)
    {
        shift = 9;
    }
    int filter = (block[0] >> 4) & 0x0F;
    if (filter > 4)
    {
        filter = 0;
    }
    const int f0 = adpcm_pos[static_cast<std::size_t>(filter)];
    const int f1 = adpcm_neg[static_cast<std::size_t>(filter)];
    int p1 = prev1;
    int p2 = prev2;
    for (std::size_t i = 0U; i < adpcm_block_samples; ++i)
    {
        const std::uint8_t byte = block[2U + (i >> 1U)];
        const auto nib = static_cast<std::uint16_t>((i & 1U) == 0U ? (byte & 0x0FU) : (byte >> 4U));
        const int scaled = static_cast<int>(static_cast<std::int16_t>(nib << 12U)) >> shift;
        const int pred = ((p1 * f0) >> 6) + ((p2 * f1) >> 6);
        const std::int16_t s = core::Clamp16(scaled + pred);
        out[i] = s;
        p2 = p1;
        p1 = s;
    }
    prev1 = static_cast<std::int16_t>(p1);
    prev2 = static_cast<std::int16_t>(p2);
}

}

void Spu::Init()
{
    if (initialized_)
    {
        return;
    }
    Reset(false);
    SetRegRaw(reg_spu_cnt, cnt_spu_enable | cnt_mute_spu | cnt_cd_enable);
    SetRegRaw(reg_main_vol_l, 0x3FFFU);
    SetRegRaw(reg_main_vol_r, 0x3FFFU);
    SetRegRaw(reg_cd_vol_l, 0x7FFFU);
    SetRegRaw(reg_cd_vol_r, 0x7FFFU);
    main_vol_l_.current = FixedVolume(0x3FFFU);
    main_vol_r_.current = FixedVolume(0x3FFFU);
    SetRegRaw(reg_main_vol_cur_l, static_cast<std::uint16_t>(main_vol_l_.current));
    SetRegRaw(reg_main_vol_cur_r, static_cast<std::uint16_t>(main_vol_r_.current));
    initialized_ = true;
}

void Spu::Reset(bool hot)
{
    if (!hot)
    {
        ram_.fill(0U);
    }
    voices_ = {};
    voice_window_ = {};
    regs_.fill(0U);
    active_mask_ = 0U;
    transfer_addr_ = 0U;
    ticks_ = 0U;
    capture_pos_ = 0U;
    noise_level_ = 1;
    noise_timer_ = 0;
    main_vol_l_ = {};
    main_vol_r_ = {};
    reverb_ = {};
    initialized_ = true;
    SyncExternalRegs();
}

void Spu::BindExternalRegs(std::uint16_t* regs)
{
    external_regs_ = regs;
    SyncExternalRegs();
}

void Spu::SetRegRaw(std::size_t index, std::uint16_t value)
{
    regs_[index] = value;
    if (external_regs_ != nullptr)
    {
        external_regs_[index] = value;
    }
}

void Spu::SyncExternalRegs() const
{
    if (external_regs_ != nullptr)
    {
        std::memcpy(external_regs_, regs_.data(), spu_reg_bytes);
    }
}

void Spu::SetTransferAddr(std::uint32_t addr)
{
    transfer_addr_ = addr & ram_mask;
}

void Spu::FifoWrite(std::uint16_t word)
{
    ram_[transfer_addr_] = static_cast<std::uint8_t>(word & 0xFFU);
    ram_[(transfer_addr_ + 1U) & ram_mask] = static_cast<std::uint8_t>(word >> 8U);
    transfer_addr_ = (transfer_addr_ + 2U) & ram_mask;
}

void Spu::MemRead(std::uint32_t offset, void* dst, std::uint32_t size) const
{
    CopyRamWrap<false>(ram_.data(), offset, static_cast<std::uint8_t*>(dst), size);
}

void Spu::MemWrite(std::uint32_t offset, const void* src, std::uint32_t size)
{
    CopyRamWrap<true>(ram_.data(), offset, static_cast<const std::uint8_t*>(src), size);
}

void Spu::KeyOnVoice(std::size_t voice)
{
    const std::size_t base = voice * voice_reg_stride;
    SpuVoice& v = voices_[voice];
    v.cur_addr = (static_cast<std::uint32_t>(regs_[base + voice_addr]) << addr_shift) & ram_mask;
    v.repeat_addr =
        (static_cast<std::uint32_t>(regs_[base + voice_loop_addr]) << addr_shift) & ram_mask;
    v.loop_addr_written = false;
    v.adpcm_prev1 = 0;
    v.adpcm_prev2 = 0;
    voice_window_[voice][0] = voice_window_[voice][1] = voice_window_[voice][2] = 0;
    v.counter = 0U;
    v.ended = false;
    v.env_level = 0;
    v.env_phase = AdsrPhase::Attack;
    v.env_wait = ComputeEnvelopeStep(DecodeAdsrRate(AdsrPhase::Attack, regs_[base + voice_adsr1],
                                                    regs_[base + voice_adsr2]),
                                     0)
                     .first;
    SetRegRaw(base + voice_env_x, 0U);
    SetEndxBit(regs_, external_regs_, voice, false);
    active_mask_ |= (1U << voice);
    DecodeBlock(voice);
}

void Spu::KeyOffVoice(std::size_t voice)
{
    SpuVoice& v = voices_[voice];
    if (v.env_phase != AdsrPhase::Off && v.env_phase != AdsrPhase::Release)
    {
        v.env_phase = AdsrPhase::Release;
        const std::size_t base = voice * voice_reg_stride;
        v.env_wait =
            ComputeEnvelopeStep(DecodeAdsrRate(AdsrPhase::Release, regs_[base + voice_adsr1],
                                               regs_[base + voice_adsr2]),
                                v.env_level)
                .first;
    }
}

void Spu::WriteVoiceReg(std::size_t voice, std::size_t field, std::size_t idx, std::uint16_t value)
{
    SpuVoice& v = voices_[voice];
    if (field == voice_vol_l && (value & vol_sweep_bit) == 0U)
    {
        v.vol_l.current = FixedVolume(value);
    }
    else if (field == voice_vol_r && (value & vol_sweep_bit) == 0U)
    {
        v.vol_r.current = FixedVolume(value);
    }
    else if (field == voice_env_x)
    {
        v.env_level = std::clamp<std::int32_t>(static_cast<std::int16_t>(value), 0, level_max);
        SetRegRaw(idx, static_cast<std::uint16_t>(v.env_level));
    }
    else if (field == voice_loop_addr)
    {
        v.repeat_addr = (static_cast<std::uint32_t>(value) << addr_shift) & ram_mask;
        v.loop_addr_written = true;
    }
}

void Spu::WriteControlReg(std::size_t idx, std::uint16_t value)
{
    const auto apply_mask = [&](std::size_t base_v, std::size_t count, bool key_on)
    {
        for (std::size_t i = 0U; i < count; ++i)
        {
            if ((value & (1U << i)) != 0U)
            {
                key_on ? KeyOnVoice(base_v + i) : KeyOffVoice(base_v + i);
            }
        }
    };
    switch (idx)
    {
    case reg_main_vol_l:
        if ((value & vol_sweep_bit) == 0U)
        {
            main_vol_l_.current = FixedVolume(value);
            SetRegRaw(reg_main_vol_cur_l, static_cast<std::uint16_t>(main_vol_l_.current));
        }
        break;
    case reg_main_vol_r:
        if ((value & vol_sweep_bit) == 0U)
        {
            main_vol_r_.current = FixedVolume(value);
            SetRegRaw(reg_main_vol_cur_r, static_cast<std::uint16_t>(main_vol_r_.current));
        }
        break;
    case reg_key_on_lo:
        apply_mask(0U, 16U, true);
        break;
    case reg_key_on_hi:
        apply_mask(16U, 8U, true);
        break;
    case reg_key_off_lo:
        apply_mask(0U, 16U, false);
        break;
    case reg_key_off_hi:
        apply_mask(16U, 8U, false);
        break;
    case reg_trans_addr:
        SetTransferAddr(static_cast<std::uint32_t>(value) << addr_shift);
        break;
    case reg_rev_base:
        reverb_.cursor = ReverbBase();
        break;
    case reg_trans_fifo:
        FifoWrite(value);
        break;
    default:
        break;
    }
}

void Spu::WriteReg(std::uint32_t reg_offset, std::uint16_t value)
{
    if (reg_offset >= spu_reg_bytes || (reg_offset & 1U) != 0U)
    {
        return;
    }
    const std::size_t idx = reg_offset >> 1U;
    if (idx == reg_spu_stat || idx == reg_endx_lo || idx == reg_endx_hi)
    {
        return;
    }
    SetRegRaw(idx, value);
    if (reg_offset < spu_num_voices * 16U)
    {
        WriteVoiceReg(reg_offset / 16U, idx % voice_reg_stride, idx, value);
        return;
    }
    WriteControlReg(idx, value);
}

std::uint16_t Spu::ReadReg(std::uint32_t reg_offset) const
{
    if ((reg_offset & 1U) != 0U)
    {
        return 0U;
    }
    if (reg_offset >= 0x200U && reg_offset < 0x200U + (spu_num_voices * 4U))
    {
        const std::size_t voice = (reg_offset - 0x200U) >> 2U;
        return static_cast<std::uint16_t>((reg_offset & 2U) == 0U ? voices_[voice].vol_l.current
                                                                  : voices_[voice].vol_r.current);
    }
    if (reg_offset >= spu_reg_bytes)
    {
        return 0U;
    }
    const std::size_t idx = reg_offset >> 1U;
    if (idx == reg_trans_addr)
    {
        return static_cast<std::uint16_t>((transfer_addr_ >> addr_shift) & 0xFFFFU);
    }
    if (idx == reg_spu_stat)
    {
        return static_cast<std::uint16_t>((regs_[reg_spu_cnt] & 0x003FU) |
                                          (regs_[reg_spu_stat] & stat_capture_half));
    }
    return regs_[idx];
}

void Spu::DecodeBlock(std::size_t voice)
{
    SpuVoice& v = voices_[voice];
    std::array<std::uint8_t, adpcm_block_bytes> wrap_raw{};
    const std::uint8_t* raw = nullptr;
    if (v.cur_addr <= spu_ram_size - adpcm_block_bytes) [[likely]]
    {
        raw = &ram_[v.cur_addr];
    }
    else
    {
        for (std::size_t i = 0U; i < adpcm_block_bytes; ++i)
        {
            wrap_raw[i] = ram_[(v.cur_addr + i) & ram_mask];
        }
        raw = wrap_raw.data();
    }
    v.block_flags = raw[1];
    if ((v.block_flags & 0x04U) != 0U && !v.loop_addr_written)
    {
        v.repeat_addr = v.cur_addr;
    }
    DecodeAdpcmBlockImpl(raw, v.adpcm_prev1, v.adpcm_prev2, voice_window_[voice].data() + 3U);
}

void Spu::NextBlock(std::size_t voice)
{
    SpuVoice& v = voices_[voice];
    if ((v.block_flags & 0x01U) != 0U)
    {
        SetEndxBit(regs_, external_regs_, voice, true);
        if ((v.block_flags & 0x02U) != 0U)
        {
            v.cur_addr = v.repeat_addr;
        }
        else
        {
            v.env_level = 0;
            v.env_phase = AdsrPhase::Off;
            v.ended = true;
            active_mask_ &= ~(1U << voice);
            SetRegRaw((voice * voice_reg_stride) + voice_env_x, 0U);
            return;
        }
    }
    else
    {
        v.cur_addr = (v.cur_addr + static_cast<std::uint32_t>(adpcm_block_bytes)) & ram_mask;
    }
    auto& w = voice_window_[voice];
    w[0] = w[adpcm_block_samples];
    w[1] = w[adpcm_block_samples + 1U];
    w[2] = w[adpcm_block_samples + 2U];
    DecodeBlock(voice);
}

void Spu::StepEnvelopeSlow(std::size_t voice)
{
    SpuVoice& v = voices_[voice];
    const std::size_t base = voice * voice_reg_stride;
    const std::uint16_t adsr1 = regs_[base + voice_adsr1];
    const std::uint16_t adsr2 = regs_[base + voice_adsr2];
    const AdsrPhase old_phase = v.env_phase;
    const std::int32_t old_level = v.env_level;
    const RateParams rate = DecodeAdsrRate(old_phase, adsr1, adsr2);
    v.env_level = std::clamp<std::int32_t>(old_level + ComputeEnvelopeStep(rate, old_level).second,
                                           0, level_max);

    if (old_phase == AdsrPhase::Attack && v.env_level >= level_max)
    {
        v.env_phase = AdsrPhase::Decay;
    }
    else if (old_phase == AdsrPhase::Decay &&
             v.env_level <= std::min<std::int32_t>(((adsr1 & 0x0F) + 1) * 0x800, level_max))
    {
        v.env_phase = AdsrPhase::Sustain;
    }
    else if (old_phase == AdsrPhase::Release && v.env_level == 0)
    {
        v.env_phase = AdsrPhase::Off;
        active_mask_ &= ~(1U << voice);
    }

    if (v.env_phase != AdsrPhase::Off)
    {
        const RateParams next_rate =
            (v.env_phase == old_phase) ? rate : DecodeAdsrRate(v.env_phase, adsr1, adsr2);
        v.env_wait = ComputeEnvelopeStep(next_rate, v.env_level).first;
    }
    if (v.env_level != old_level)
    {
        SetRegRaw(base + voice_env_x, static_cast<std::uint16_t>(v.env_level));
    }
}

void Spu::AdvanceNoiseSilent(int block)
{
    const auto step = static_cast<std::int32_t>(4U + ((regs_[reg_spu_cnt] >> 8U) & 3U));
    const std::int32_t total = step * block;
    if (noise_timer_ >= total) [[likely]]
    {
        noise_timer_ -= total;
        return;
    }
    for (int i = 0; i < block; ++i)
    {
        (void)StepNoise();
    }
}

std::int16_t Spu::StepNoise()
{
    const std::uint16_t cnt = regs_[reg_spu_cnt];
    noise_timer_ -= static_cast<std::int32_t>(4U + ((cnt >> 8U) & 3U));
    if (noise_timer_ < 0)
    {
        const auto u = static_cast<std::uint16_t>(noise_level_);
        const auto parity = static_cast<std::uint16_t>(
            ((u >> 15U) ^ (u >> 12U) ^ (u >> 11U) ^ (u >> 10U) ^ 1U) & 1U);
        noise_level_ = static_cast<std::int16_t>((u << 1U) | parity);
        const auto period = static_cast<std::int32_t>(0x20000U >> ((cnt >> 10U) & 15U));
        noise_timer_ += period;
        if (noise_timer_ < 0)
        {
            noise_timer_ += period;
        }
    }
    return noise_level_;
}

std::uint32_t Spu::ReverbBase() const
{
    const std::uint32_t raw =
        (static_cast<std::uint32_t>(regs_[reg_rev_base]) << addr_shift) & ram_mask;
    return std::min(raw, static_cast<std::uint32_t>(spu_ram_size - 2U)) & ~1U;
}

struct Spu::ReverbBlockParams
{
    std::uint32_t base = 0U;
    std::int32_t span = 0;
    bool write_enabled = false;
    std::array<std::int32_t, 2> mem_same{}, mem_same_prev{}, d_same{}, mem_diff{}, mem_diff_prev{},
        d_diff_other{}, mem_apf1{}, d_apf1{}, mem_apf2{}, d_apf2{};
    std::array<std::array<std::int32_t, 4>, 2> mem_comb{};
};

std::int16_t Spu::ReverbNetwork(int ch, std::int32_t input, const ReverbBlockParams& rp)
{
    const auto c = static_cast<std::size_t>(ch);
    const std::uint16_t* const r = &regs_[reg_rev_base_idx];
    std::uint8_t* const ram = ram_.data();
    const std::uint32_t base = rp.base;
    const std::int32_t rel =
        static_cast<std::int32_t>(reverb_.cursor) - static_cast<std::int32_t>(base);
    const std::int32_t span = rp.span;
    const bool we = rp.write_enabled;

    const auto wrap = [base, rel, span](std::int32_t off) noexcept -> std::uint32_t
    {
        const std::int32_t w = rel + off;
        return base + static_cast<std::uint32_t>(w >= span ? (w - span) : w);
    };
    const auto rd = [ram, wrap](std::int32_t off) noexcept -> std::int32_t
    { return static_cast<std::int16_t>(core::ReadLe16(&ram[wrap(off)])); };
    const auto wr = [ram, wrap, we](std::int32_t off, std::int32_t val) noexcept
    {
        if (we)
        {
            core::WriteLe16(&ram[wrap(off)], static_cast<std::uint16_t>(core::Clamp16(val)));
        }
    };

    const std::int32_t v_in = Mul15(input, r[rev_vl_in + c]);
    const std::uint16_t v_wall = r[rev_v_wall];
    const std::uint16_t v_iir = r[rev_v_iir];
    {
        const std::int32_t prev = rd(rp.mem_same_prev[c]);
        wr(rp.mem_same[c], Mul15(v_in + Mul15(rd(rp.d_same[c]), v_wall) - prev, v_iir) + prev);
    }
    {
        const std::int32_t prev = rd(rp.mem_diff_prev[c]);
        wr(rp.mem_diff[c],
           Mul15(v_in + Mul15(rd(rp.d_diff_other[c]), v_wall) - prev, v_iir) + prev);
    }
    std::int32_t comb = 0;
    for (std::size_t k = 0U; k < 4U; ++k)
    {
        comb += Mul15(rd(rp.mem_comb[c][k]), r[rev_v_comb1 + k]);
    }
    const std::int32_t delayed1 = rd(rp.d_apf1[c]);
    const std::int32_t next1 = comb - Mul15(delayed1, r[rev_v_apf1]);
    wr(rp.mem_apf1[c], next1);
    const std::int32_t apf1 = Mul15(next1, r[rev_v_apf1]) + delayed1;

    const std::int32_t delayed2 = rd(rp.d_apf2[c]);
    const std::int32_t next2 = apf1 - Mul15(delayed2, r[rev_v_apf2]);
    wr(rp.mem_apf2[c], next2);
    return core::Clamp16(Mul15(next2, r[rev_v_apf2]) + delayed2);
}

std::int32_t Spu::ReverbDownsample(int ch, std::uint32_t centre) const
{
    const auto c_idx = static_cast<std::size_t>(ch);
    const std::uint32_t first_slot = (centre - 19U) & 63U;
    const std::uint32_t tap_parity = first_slot & 1U;
    const std::int32_t fir_acc =
        EvalReverbFir(&reverb_.input_half[c_idx][tap_parity][first_slot >> 1U]);
    const std::int64_t acc =
        (static_cast<std::int64_t>(reverb_.input_half[c_idx][tap_parity ^ 1U][(centre & 63U) >> 1U])
         << fraction_bits) +
        static_cast<std::int64_t>(fir_acc);
    return core::Clamp16(static_cast<std::int32_t>(acc >> (fraction_bits + 1U)));
}

std::int32_t Spu::ReverbUpsample(int ch, bool on_output_frame) const
{
    const auto c_idx = static_cast<std::size_t>(ch);
    const std::uint32_t t = reverb_.output_ticks[c_idx];
    if (on_output_frame)
    {
        return reverb_.output_ring[c_idx][(t - 10U) & 31U];
    }
    return core::Clamp16(EvalReverbFir(&reverb_.output_ring[c_idx][(t - 20U) & 31U]) >>
                         fraction_bits);
}

std::pair<std::int32_t, std::int32_t> Spu::ReverbTick(std::int32_t in_left, std::int32_t in_right,
                                                      const ReverbBlockParams& rp)
{
    const std::uint32_t n = ticks_;
    const int ch = static_cast<int>(n & 1U);
    const std::uint32_t parity = n & 1U;
    const std::uint32_t half_idx = (n >> 1U) & 31U;
    reverb_.input_half[0][parity][half_idx] = reverb_.input_half[0][parity][half_idx + 32U] =
        static_cast<std::int16_t>(in_left);
    reverb_.input_half[1][parity][half_idx] = reverb_.input_half[1][parity][half_idx + 32U] =
        static_cast<std::int16_t>(in_right);
    const std::uint32_t out_idx = reverb_.output_ticks[static_cast<std::size_t>(ch)]++ & 31U;
    const std::int16_t rev_out = ReverbNetwork(ch, ReverbDownsample(ch, n - 19U), rp);
    reverb_.output_ring[static_cast<std::size_t>(ch)][out_idx] =
        reverb_.output_ring[static_cast<std::size_t>(ch)][out_idx + 32U] = rev_out;
    if (ch == 1)
    {
        reverb_.cursor += 2U;
        if (reverb_.cursor >= spu_ram_size || reverb_.cursor < rp.base)
        {
            reverb_.cursor = rp.base;
        }
    }
    return {ReverbUpsample(0, ch == 1), ReverbUpsample(1, ch == 0)};
}

struct Spu::VoiceBlockCtx
{
    bool reverb_send = false;
    std::int32_t* dry_l = nullptr;
    std::int32_t* dry_r = nullptr;
    std::int32_t* rev_l = nullptr;
    std::int32_t* rev_r = nullptr;
};

struct Spu::VoiceBlockParams
{
    std::int16_t fixed_vl_val = 0;
    std::int16_t fixed_vr_val = 0;
    std::uint32_t clamped_pitch = 0U;
};

template <bool ReverbSend>
void Spu::RenderSimpleVoiceChunk(std::size_t voice, int start, int count, const VoiceBlockCtx& ctx,
                                 std::int32_t vl_cur, std::int32_t vr_cur, std::uint32_t step)
{
    SpuVoice& v = voices_[voice];
    const std::int16_t* const win = voice_window_[voice].data();
    const std::int32_t env = v.env_level;
    std::uint32_t counter = v.counter;
    std::int32_t* const dl = ctx.dry_l + start;
    std::int32_t* const dr = ctx.dry_r + start;
    std::int32_t* const rl = ctx.rev_l + start;
    std::int32_t* const rr = ctx.rev_r + start;
    for (int k = 0; k < count; ++k)
    {
        const std::int16_t raw =
            InterpolateGaussPtr(win + static_cast<std::size_t>(counter >> 12U), counter);
        const auto s = static_cast<std::int32_t>(
            static_cast<std::int16_t>((static_cast<std::int32_t>(raw) * env) >> fraction_bits));
        const std::int32_t vl = (s * vl_cur) >> fraction_bits;
        const std::int32_t vr = (s * vr_cur) >> fraction_bits;
        dl[k] += vl;
        dr[k] += vr;
        if constexpr (ReverbSend)
        {
            rl[k] += vl;
            rr[k] += vr;
        }
        counter += step;
    }
    v.counter = counter;
}

bool Spu::AdvanceToReadyBlock(std::size_t voice)
{
    SpuVoice& v = voices_[voice];
    while (v.counter >= block_counter_limit)
    {
        v.counter -= block_counter_limit;
        NextBlock(voice);
        if (v.ended)
        {
            return false;
        }
    }
    return true;
}

std::int64_t Spu::StationarySustainCycles(std::size_t voice) const noexcept
{
    const SpuVoice& v = voices_[voice];
    if (v.env_phase != AdsrPhase::Sustain)
    {
        return 0;
    }
    const std::size_t base = voice * voice_reg_stride;
    const RateParams sr =
        DecodeAdsrRate(AdsrPhase::Sustain, regs_[base + voice_adsr1], regs_[base + voice_adsr2]);
    const bool at_bound =
        (sr.decrease && v.env_level == 0) || (!sr.decrease && v.env_level == level_max);
    return at_bound ? ComputeEnvelopeStep(sr, v.env_level).first : 0;
}

struct Spu::BlockBuffers
{
    std::array<std::int32_t, block_max_frames> dry_l{};
    std::array<std::int32_t, block_max_frames> dry_r{};
    std::array<std::int32_t, block_max_frames> rev_l{};
    std::array<std::int32_t, block_max_frames> rev_r{};
    std::array<std::int16_t, block_max_frames> cap_v1{};
    std::array<std::int16_t, block_max_frames> cap_v3{};
    std::array<std::int16_t, block_max_frames> prev_voice{};
    std::array<std::int16_t, block_max_frames> noise_buf{};
    std::array<std::int16_t, block_max_frames * 2U> cd_pcm{};
};

struct Spu::ComplexVoiceParams
{
    std::uint16_t reg_vl = 0U;
    std::uint16_t reg_vr = 0U;
    std::uint32_t pitch = 0U;
    std::uint32_t clamped_pitch = 0U;
    std::int16_t fixed_vl_val = 0;
    std::int16_t fixed_vr_val = 0;
    bool fixed_vl = false;
    bool fixed_vr = false;
    bool use_noise = false;
    bool use_pmon = false;
    bool record_prev = false;
    bool reverb_send = false;
};

bool Spu::StepSimpleVoiceEnvelope(std::size_t voice, std::int64_t& stuck_cycles, int& stuck_samples,
                                  int run)
{
    SpuVoice& v = voices_[voice];
    if (stuck_cycles > 0)
    {
        stuck_samples += run;
        return true;
    }
    v.env_wait -= run;
    if (v.env_wait > 0)
    {
        return true;
    }
    StepEnvelopeSlow(voice);
    if (v.env_phase == AdsrPhase::Off)
    {
        return false;
    }
    stuck_cycles = StationarySustainCycles(voice);
    return true;
}

void Spu::RenderSimpleVoiceBlock(std::size_t voice, int block, const VoiceBlockCtx& ctx,
                                 const VoiceBlockParams& p)
{
    SpuVoice& v = voices_[voice];
    v.vol_l.current = p.fixed_vl_val;
    v.vol_r.current = p.fixed_vr_val;
    const std::uint32_t step = p.clamped_pitch;
    std::int64_t stuck_cycles = StationarySustainCycles(voice);
    int stuck_samples = 0;

    int i = 0;
    while (i < block && AdvanceToReadyBlock(voice))
    {
        const int rem = block - i;
        const int until_block =
            (step == 0U) ? rem
                         : (static_cast<int>((block_counter_limit - 1U - v.counter) / step) + 1);
        const int env_limit =
            stuck_cycles > 0
                ? rem
                : (v.env_wait <= 1 ? 1 : static_cast<int>(std::min<std::int64_t>(v.env_wait, rem)));
        const int run = std::min({rem, until_block, env_limit});
        if (v.env_level == 0 || (p.fixed_vl_val == 0 && p.fixed_vr_val == 0))
        {
            v.counter += step * static_cast<std::uint32_t>(run);
        }
        else if (ctx.reverb_send)
        {
            RenderSimpleVoiceChunk<true>(voice, i, run, ctx, p.fixed_vl_val, p.fixed_vr_val, step);
        }
        else
        {
            RenderSimpleVoiceChunk<false>(voice, i, run, ctx, p.fixed_vl_val, p.fixed_vr_val, step);
        }
        if (!StepSimpleVoiceEnvelope(voice, stuck_cycles, stuck_samples, run))
        {
            return;
        }
        i += run;
    }

    if (stuck_cycles <= 0 || stuck_samples <= 0)
    {
        return;
    }
    if (v.env_wait > stuck_samples)
    {
        v.env_wait -= stuck_samples;
        return;
    }
    const std::int64_t left =
        (static_cast<std::int64_t>(stuck_samples) - v.env_wait) % stuck_cycles;
    v.env_wait = left == 0 ? stuck_cycles : (stuck_cycles - left);
}

void Spu::MixBlockOutput(std::int16_t* out, int block, const BlockBuffers& bufs)
{
    const std::uint16_t spucnt = regs_[reg_spu_cnt];
    const std::uint16_t reg_rev_l = regs_[reg_rev_vol_l];
    const std::uint16_t reg_rev_r = regs_[reg_rev_vol_r];
    const std::uint16_t reg_main_l = regs_[reg_main_vol_l];
    const std::uint16_t reg_main_r = regs_[reg_main_vol_r];
    const std::uint16_t reg_cd_l = regs_[reg_cd_vol_l];
    const std::uint16_t reg_cd_r = regs_[reg_cd_vol_r];
    const bool cd_enable = (spucnt & cnt_cd_enable) != 0U;
    const bool cd_reverb = (spucnt & cnt_cd_reverb) != 0U;
    const bool fixed_ml = (reg_main_l & vol_sweep_bit) == 0U;
    const bool fixed_mr = (reg_main_r & vol_sweep_bit) == 0U;
    const std::int16_t fixed_ml_val = fixed_ml ? FixedVolume(reg_main_l) : std::int16_t{0};
    const std::int16_t fixed_mr_val = fixed_mr ? FixedVolume(reg_main_r) : std::int16_t{0};
    const bool reverb_active =
        (spucnt & cnt_rev_master_enable) != 0U || reg_rev_l != 0U || reg_rev_r != 0U;

    ReverbBlockParams rp{};
    if (reverb_active)
    {
        const std::uint16_t* const r = &regs_[reg_rev_base_idx];
        rp.base = ReverbBase();
        rp.span = static_cast<std::int32_t>(spu_ram_size - rp.base);
        rp.write_enabled = (spucnt & cnt_rev_master_enable) != 0U;
        const auto d_apf1 = static_cast<std::int32_t>(r[rev_d_apf1]);
        const auto d_apf2 = static_cast<std::int32_t>(r[rev_d_apf2]);
        for (std::size_t c = 0U; c < 2U; ++c)
        {
            const std::int32_t ms = RegBytes(r[rev_ml_same + c]);
            const std::int32_t md = RegBytes(r[rev_ml_diff + c]);
            rp.mem_same[c] = NormReverbOffset(ms, rp.span);
            rp.mem_same_prev[c] = NormReverbOffset(ms - 2, rp.span);
            rp.d_same[c] = NormReverbOffset(RegBytes(r[rev_dl_same + c]), rp.span);
            rp.mem_diff[c] = NormReverbOffset(md, rp.span);
            rp.mem_diff_prev[c] = NormReverbOffset(md - 2, rp.span);
            rp.d_diff_other[c] = NormReverbOffset(RegBytes(r[rev_dl_diff + (c ^ 1U)]), rp.span);
            rp.mem_comb[c] = {NormReverbOffset(RegBytes(r[rev_ml_comb1 + c]), rp.span),
                              NormReverbOffset(RegBytes(r[rev_ml_comb2 + c]), rp.span),
                              NormReverbOffset(RegBytes(r[rev_ml_comb3 + c]), rp.span),
                              NormReverbOffset(RegBytes(r[rev_ml_comb4 + c]), rp.span)};
            rp.mem_apf1[c] = NormReverbOffset(RegBytes(r[rev_ml_apf1 + c]), rp.span);
            rp.d_apf1[c] = NormReverbOffset(
                (static_cast<std::int32_t>(r[rev_ml_apf1 + c]) - d_apf1) << addr_shift, rp.span);
            rp.mem_apf2[c] = NormReverbOffset(RegBytes(r[rev_ml_apf2 + c]), rp.span);
            rp.d_apf2[c] = NormReverbOffset(
                (static_cast<std::int32_t>(r[rev_ml_apf2 + c]) - d_apf2) << addr_shift, rp.span);
        }
    }

    const std::int32_t mute_mask = (spucnt & cnt_mute_spu) != 0U ? -1 : 0;
    for (int i = 0; i < block; ++i)
    {
        const auto idx = static_cast<std::size_t>(i);
        std::int32_t dl = bufs.dry_l[idx] & mute_mask;
        std::int32_t dr = bufs.dry_r[idx] & mute_mask;
        std::int32_t rl = bufs.rev_l[idx] & mute_mask;
        std::int32_t rr = bufs.rev_r[idx] & mute_mask;
        const std::int16_t cd_l = bufs.cd_pcm[idx * 2U];
        const std::int16_t cd_r = bufs.cd_pcm[(idx * 2U) + 1U];
        if (cd_enable)
        {
            const std::int32_t cm_l = Mul15(cd_l, reg_cd_l);
            const std::int32_t cm_r = Mul15(cd_r, reg_cd_r);
            dl += cm_l;
            dr += cm_r;
            if (cd_reverb)
            {
                rl += cm_l;
                rr += cm_r;
            }
        }
        const auto [ro_l, ro_r] =
            reverb_active ? ReverbTick(core::Clamp16(rl), core::Clamp16(rr), rp) : std::pair{0, 0};
        const std::int32_t ml_cur =
            StepSweepAndCurrent(main_vol_l_, reg_main_l, fixed_ml, fixed_ml_val);
        const std::int32_t mr_cur =
            StepSweepAndCurrent(main_vol_r_, reg_main_r, fixed_mr, fixed_mr_val);
        out[idx * 2U] =
            core::Clamp16(((core::Clamp16(dl) * ml_cur) >> fraction_bits) + Mul15(ro_l, reg_rev_l));
        out[(idx * 2U) + 1U] =
            core::Clamp16(((core::Clamp16(dr) * mr_cur) >> fraction_bits) + Mul15(ro_r, reg_rev_r));
        const std::array<std::int16_t, 4> cap = {cd_l, cd_r, bufs.cap_v1[idx], bufs.cap_v3[idx]};
        for (std::uint32_t slot = 0U; slot < 4U; ++slot)
        {
            core::WriteLe16(&ram_[(slot * 0x400U) | capture_pos_],
                            static_cast<std::uint16_t>(cap[slot]));
        }
        capture_pos_ = static_cast<std::uint16_t>((capture_pos_ + 2U) & 0x3FFU);
        ++ticks_;
    }
    const std::uint16_t half = (capture_pos_ & 0x200U) != 0U ? stat_capture_half : 0U;
    SetRegRaw(reg_spu_stat,
              static_cast<std::uint16_t>((regs_[reg_spu_stat] & ~stat_capture_half) | half));
    SetRegRaw(reg_main_vol_cur_l, static_cast<std::uint16_t>(main_vol_l_.current));
    SetRegRaw(reg_main_vol_cur_r, static_cast<std::uint16_t>(main_vol_r_.current));
}

void Spu::PrepareNoiseBlock(int block, std::uint32_t noise_mask, BlockBuffers& bufs)
{
    if ((noise_mask & active_mask_) == 0U)
    {
        AdvanceNoiseSilent(block);
        return;
    }
    for (int i = 0; i < block; ++i)
    {
        bufs.noise_buf[static_cast<std::size_t>(i)] = StepNoise();
    }
}

namespace
{
std::uint32_t ComputePitchStep(std::uint32_t pitch, std::uint32_t clamped_pitch, bool use_pmon,
                               std::int16_t mod_sample) noexcept
{
    if (!use_pmon)
    {
        return clamped_pitch;
    }
    const std::int32_t factor = static_cast<std::int32_t>(mod_sample) + 0x8000;
    const auto wrapped =
        static_cast<std::uint32_t>(
            (static_cast<std::int32_t>(static_cast<std::int16_t>(pitch)) * factor) >>
            fraction_bits) &
        0xFFFFU;
    return std::min(wrapped, pitch_max);
}
}

inline void Spu::MixComplexVoiceSample(std::size_t voice, std::size_t idx, ComplexVoiceParams cp,
                                       BlockBuffers& bufs)
{
    SpuVoice& v = voices_[voice];
    const std::int16_t raw =
        cp.use_noise ? bufs.noise_buf[idx]
                     : InterpolateGaussPtr(voice_window_[voice].data() +
                                               static_cast<std::size_t>(v.counter >> 12U),
                                           v.counter);
    const auto s =
        static_cast<std::int16_t>((static_cast<std::int32_t>(raw) * v.env_level) >> fraction_bits);
    const std::int16_t prev_sample = bufs.prev_voice[idx];
    if (cp.record_prev)
    {
        bufs.prev_voice[idx] = s;
    }
    if (voice == 1U || voice == 3U)
    {
        (voice == 1U ? bufs.cap_v1 : bufs.cap_v3)[idx] = s;
    }
    if (--v.env_wait <= 0)
    {
        StepEnvelopeSlow(voice);
    }
    v.counter += ComputePitchStep(cp.pitch, cp.clamped_pitch, cp.use_pmon, prev_sample);
    const std::int32_t vl =
        (static_cast<std::int32_t>(s) *
         StepSweepAndCurrent(v.vol_l, cp.reg_vl, cp.fixed_vl, cp.fixed_vl_val)) >>
        fraction_bits;
    const std::int32_t vr =
        (static_cast<std::int32_t>(s) *
         StepSweepAndCurrent(v.vol_r, cp.reg_vr, cp.fixed_vr, cp.fixed_vr_val)) >>
        fraction_bits;
    bufs.dry_l[idx] += vl;
    bufs.dry_r[idx] += vr;
    if (cp.reverb_send)
    {
        bufs.rev_l[idx] += vl;
        bufs.rev_r[idx] += vr;
    }
}

inline void Spu::RenderComplexVoiceBlock(std::size_t voice, int block, ComplexVoiceParams cp,
                                         BlockBuffers& bufs)
{
    const auto clear_tail = [&](int from)
    {
        if (cp.record_prev && from < block)
        {
            std::fill(bufs.prev_voice.data() + from, bufs.prev_voice.data() + block,
                      std::int16_t{0});
        }
    };
    for (int i = 0; i < block; ++i)
    {
        if (!AdvanceToReadyBlock(voice))
        {
            clear_tail(i);
            return;
        }
        MixComplexVoiceSample(voice, static_cast<std::size_t>(i), cp, bufs);
        if (voices_[voice].env_phase == AdsrPhase::Off)
        {
            clear_tail(i + 1);
            return;
        }
    }
}

void Spu::RenderActiveVoices(int block, BlockBuffers& bufs)
{
    const auto mask32 = [&](std::size_t lo, std::size_t hi)
    {
        return static_cast<std::uint32_t>(regs_[lo]) |
               (static_cast<std::uint32_t>(regs_[hi]) << 16U);
    };
    const std::uint32_t pmon_mask = mask32(reg_pmon_lo, reg_pmon_hi);
    const std::uint32_t noise_mask = mask32(reg_non_lo, reg_non_hi);
    const std::uint32_t rev_mask = mask32(reg_eon_lo, reg_eon_hi);
    PrepareNoiseBlock(block, noise_mask, bufs);

    std::uint32_t active = active_mask_;
    std::size_t last_recorded = spu_num_voices;
    while (active != 0U)
    {
        const auto voice = static_cast<std::size_t>(std::countr_zero(active));
        active &= (active - 1U);
        const bool use_pmon = (voice > 0U) && ((pmon_mask & (1U << voice)) != 0U);
        if (use_pmon && last_recorded != voice - 1U)
        {
            bufs.prev_voice.fill(0);
        }
        const bool record_prev =
            (voice + 1U < spu_num_voices) && ((pmon_mask & (1U << (voice + 1U))) != 0U);
        const SpuVoice& v = voices_[voice];
        if (v.env_phase == AdsrPhase::Off || v.ended)
        {
            if (record_prev)
            {
                std::fill_n(bufs.prev_voice.data(), block, std::int16_t{0});
                last_recorded = voice;
            }
            continue;
        }
        const std::size_t base = voice * voice_reg_stride;
        const std::uint16_t reg_vl = regs_[base + voice_vol_l];
        const std::uint16_t reg_vr = regs_[base + voice_vol_r];
        const std::uint32_t pitch = regs_[base + voice_pitch];
        const bool fixed_vl = (reg_vl & vol_sweep_bit) == 0U;
        const bool fixed_vr = (reg_vr & vol_sweep_bit) == 0U;
        const ComplexVoiceParams cp{
            .reg_vl = reg_vl,
            .reg_vr = reg_vr,
            .pitch = pitch,
            .clamped_pitch = std::min(pitch, pitch_max),
            .fixed_vl_val = fixed_vl ? FixedVolume(reg_vl) : std::int16_t{0},
            .fixed_vr_val = fixed_vr ? FixedVolume(reg_vr) : std::int16_t{0},
            .fixed_vl = fixed_vl,
            .fixed_vr = fixed_vr,
            .use_noise = (noise_mask & (1U << voice)) != 0U,
            .use_pmon = use_pmon,
            .record_prev = record_prev,
            .reverb_send = (rev_mask & (1U << voice)) != 0U,
        };
        const bool is_simple = !cp.use_noise && !cp.use_pmon && !cp.record_prev && voice != 1U &&
                               voice != 3U && cp.fixed_vl && cp.fixed_vr;
        if (is_simple)
        {
            RenderSimpleVoiceBlock(voice, block,
                                   {cp.reverb_send, bufs.dry_l.data(), bufs.dry_r.data(),
                                    bufs.rev_l.data(), bufs.rev_r.data()},
                                   {cp.fixed_vl_val, cp.fixed_vr_val, cp.clamped_pitch});
        }
        else
        {
            RenderComplexVoiceBlock(voice, block, cp, bufs);
        }
        if (record_prev)
        {
            last_recorded = voice;
        }
    }
}

void Spu::RenderBlock(std::int16_t* out, int block, SpuCdPullFn cd_pull)
{
    BlockBuffers bufs{};
    if (cd_pull != nullptr)
    {
        (void)cd_pull(bufs.cd_pcm.data(), static_cast<std::size_t>(block));
    }
    RenderActiveVoices(block, bufs);
    MixBlockOutput(out, block, bufs);
}

void Spu::PullSamples(std::int16_t* out, int frames, SpuCdPullFn cd_pull)
{
    if (frames <= 0)
    {
        return;
    }
    if (!initialized_)
    {
        std::memset(out, 0, static_cast<std::size_t>(frames) * 2U * sizeof(std::int16_t));
        return;
    }
    for (int done = 0; done < frames;)
    {
        const int block = std::min(frames - done, static_cast<int>(block_max_frames));
        RenderBlock(out + (static_cast<std::size_t>(done) * 2U), block, cd_pull);
        done += block;
    }
}

Spu& GlobalSpu()
{
    return ActiveConsole()->spu;
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void PsxBackend_SpuBindExternalRegs(unsigned short* regs)
    {
        psx::GlobalSpu().BindExternalRegs(regs);
    }

    void PsxBackend_SpuWrite(unsigned int reg_offset, unsigned short value)
    {
        psx::GlobalSpu().WriteReg(reg_offset, value);
    }

    unsigned short PsxBackend_SpuRead(unsigned int reg_offset)
    {
        return psx::GlobalSpu().ReadReg(reg_offset);
    }

    void PsxBackend_SpuMemRead(unsigned int offset, void* dst, unsigned int size)
    {
        psx::GlobalSpu().MemRead(offset, dst, size);
    }

    void PsxBackend_SpuMemWrite(unsigned int offset, const void* src, unsigned int size)
    {
        psx::GlobalSpu().MemWrite(offset, src, size);
    }

    void PsxBackend_SpuDmaWrite(unsigned int offset, const void* src, unsigned int size)
    {
        if (size <= psx::sector_size && size % psx::dma_block_bytes != 0U &&
            psx::ActiveArenas() != nullptr)
        {
            constexpr auto area_work =
                psx::arena_table[static_cast<std::size_t>(psx::ArenaId::AreaWork)];
            const auto slot_offset = psx::ActiveArenas()->GuestAddress(src) - area_work.ps1_base;
            if (slot_offset >= psx::sector_size &&
                slot_offset <= area_work.size - psx::sector_size &&
                slot_offset % psx::sector_size == 0U)
            {
                size = (size + psx::dma_block_bytes - 1U) & ~(psx::dma_block_bytes - 1U);
            }
        }
        psx::GlobalSpu().MemWrite(offset, src, size);
    }
}
// NOLINTEND(readability-identifier-naming)
