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
constexpr std::uint32_t kRamMask = static_cast<std::uint32_t>(kSpuRamSize - 1U);
constexpr std::uint32_t kDmaBlockBytes = 64U;
static_assert(kSectorSize % kDmaBlockBytes == 0U);
constexpr std::size_t kAdpcmBlockBytes = 16U;
constexpr std::size_t kAdpcmBlockSamples = 28U;
constexpr std::uint32_t kBlockCounterLimit = static_cast<std::uint32_t>(kAdpcmBlockSamples) << 12U;
constexpr std::size_t kBlockMaxFrames = 256U;
constexpr std::size_t kVoiceRegStride = 8U;
constexpr std::uint32_t kAddrShift = 3U;
constexpr std::uint32_t kPitchMax = 0x4000U;
constexpr std::uint32_t kFractionBits = 15U;
constexpr std::int32_t kLevelMax = 0x7FFF;

constexpr std::size_t kRegMainVolL = 0x180U >> 1U;
constexpr std::size_t kRegMainVolR = 0x182U >> 1U;
constexpr std::size_t kRegRevVolL = 0x184U >> 1U;
constexpr std::size_t kRegRevVolR = 0x186U >> 1U;
constexpr std::size_t kRegKeyOnLo = 0x188U >> 1U;
constexpr std::size_t kRegKeyOnHi = 0x18AU >> 1U;
constexpr std::size_t kRegKeyOffLo = 0x18CU >> 1U;
constexpr std::size_t kRegKeyOffHi = 0x18EU >> 1U;
constexpr std::size_t kRegPmonLo = 0x190U >> 1U;
constexpr std::size_t kRegPmonHi = 0x192U >> 1U;
constexpr std::size_t kRegNonLo = 0x194U >> 1U;
constexpr std::size_t kRegNonHi = 0x196U >> 1U;
constexpr std::size_t kRegEonLo = 0x198U >> 1U;
constexpr std::size_t kRegEonHi = 0x19AU >> 1U;
constexpr std::size_t kRegEndxLo = 0x19CU >> 1U;
constexpr std::size_t kRegEndxHi = 0x19EU >> 1U;
constexpr std::size_t kRegRevBase = 0x1A2U >> 1U;
constexpr std::size_t kRegTransAddr = 0x1A6U >> 1U;
constexpr std::size_t kRegTransFifo = 0x1A8U >> 1U;
constexpr std::size_t kRegSpuCnt = 0x1AAU >> 1U;
constexpr std::size_t kRegSpuStat = 0x1AEU >> 1U;
constexpr std::size_t kRegCdVolL = 0x1B0U >> 1U;
constexpr std::size_t kRegCdVolR = 0x1B2U >> 1U;
constexpr std::size_t kRegMainVolCurL = 0x1B8U >> 1U;
constexpr std::size_t kRegMainVolCurR = 0x1BAU >> 1U;
constexpr std::size_t kRegRevBaseIdx = 0x1C0U >> 1U;

enum ReverbReg : std::uint8_t
{
    kRevDApf1 = 0U,
    kRevDApf2,
    kRevVIir,
    kRevVComb1,
    kRevVComb2,
    kRevVComb3,
    kRevVComb4,
    kRevVWall,
    kRevVApf1,
    kRevVApf2,
    kRevMLSame,
    kRevMRSame,
    kRevMLComb1,
    kRevMRComb1,
    kRevMLComb2,
    kRevMRComb2,
    kRevDLSame,
    kRevDRSame,
    kRevMLDiff,
    kRevMRDiff,
    kRevMLComb3,
    kRevMRComb3,
    kRevMLComb4,
    kRevMRComb4,
    kRevDLDiff,
    kRevDRDiff,
    kRevMLApf1,
    kRevMRApf1,
    kRevMLApf2,
    kRevMRApf2,
    kRevVLIn,
    kRevVRIn,
};

constexpr std::size_t kVoiceVolL = 0U;
constexpr std::size_t kVoiceVolR = 1U;
constexpr std::size_t kVoicePitch = 2U;
constexpr std::size_t kVoiceAddr = 3U;
constexpr std::size_t kVoiceAdsr1 = 4U;
constexpr std::size_t kVoiceAdsr2 = 5U;
constexpr std::size_t kVoiceEnvX = 6U;
constexpr std::size_t kVoiceLoopAddr = 7U;

constexpr std::uint16_t kCntCdEnable = 1U << 0U;
constexpr std::uint16_t kCntCdReverb = 1U << 2U;
constexpr std::uint16_t kCntRevMasterEnable = 1U << 7U;
constexpr std::uint16_t kCntMuteSpu = 1U << 14U;
constexpr std::uint16_t kCntSpuEnable = 1U << 15U;
constexpr std::uint16_t kStatCaptureHalf = 1U << 11U;
constexpr std::uint16_t kVolSweepBit = 0x8000U;
constexpr std::uint16_t kVolExpBit = 0x4000U;

constexpr std::array<int, 5> kAdpcmPos = {0, 60, 115, 98, 122};
constexpr std::array<int, 5> kAdpcmNeg = {0, 0, -52, -55, -60};
alignas(64) constexpr std::array<std::int16_t, 10> kReverbFirHalf = {
    -2, 4, -20, 70, -206, 532, -1232, 2664, -5920, 20492,
};

constexpr std::array<std::int16_t, 512> kGaussRaw = {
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
        table[frac] = {kGaussRaw[0xFFU - frac], kGaussRaw[0x1FFU - frac], kGaussRaw[0x100U + frac],
                       kGaussRaw[frac]};
    }
    return table;
}

alignas(64) constexpr auto kGauss = BuildGaussTable();

std::int16_t FixedVolume(std::uint16_t reg) noexcept
{
    return static_cast<std::int16_t>(static_cast<std::uint16_t>(reg & 0x7FFFU) << 1U);
}

std::int32_t Mul15(std::int32_t sample, std::uint16_t reg) noexcept
{
    return (sample * static_cast<std::int32_t>(static_cast<std::int16_t>(reg))) >> kFractionBits;
}

std::int32_t RegBytes(std::uint16_t reg_val) noexcept
{
    return static_cast<std::int32_t>(reg_val) << kAddrShift;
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
        acc += static_cast<std::int32_t>(kReverbFirHalf[static_cast<std::size_t>(i)]) *
               (static_cast<std::int32_t>(samples[i]) + static_cast<std::int32_t>(samples[19 - i]));
    }
    return acc;
}

template <bool Write>
void CopyRamWrap(auto* ram, std::uint32_t offset, auto* buf, std::uint32_t size) noexcept
{
    std::uint32_t pos = offset & kRamMask;
    while (size > 0U)
    {
        const std::uint32_t chunk = std::min(size, static_cast<std::uint32_t>(kSpuRamSize) - pos);
        if constexpr (Write)
        {
            std::memcpy(&ram[pos], buf, chunk);
        }
        else
        {
            std::memcpy(buf, &ram[pos], chunk);
        }
        buf += chunk;
        pos = (pos + chunk) & kRamMask;
        size -= chunk;
    }
}

void SetEndxBit(std::array<std::uint16_t, kSpuRegHalfwords>& regs, std::uint16_t* ext,
                std::size_t voice, bool on) noexcept
{
    const std::size_t idx = (voice < 16U) ? kRegEndxLo : kRegEndxHi;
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
        return {.exponential = (adsr1 & kVolSweepBit) != 0U,
                .decrease = false,
                .shift = (a1 >> 10) & 0x1F,
                .step = 7 - ((a1 >> 8) & 3)};
    case AdsrPhase::Decay:
        return {.exponential = true, .decrease = true, .shift = (a1 >> 4) & 0x0F, .step = -8};
    case AdsrPhase::Sustain:
    {
        const bool dec = (adsr2 & kVolExpBit) != 0U;
        const int bits = (a2 >> 6) & 3;
        return {.exponential = (adsr2 & kVolSweepBit) != 0U,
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
        step = (step * level) >> kFractionBits;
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
            .exponential = (reg & kVolExpBit) != 0U,
            .decrease = dec,
            .shift = (static_cast<int>(reg) >> 2) & 0x1F,
            .step = (dec != neg) ? (-8 + bits) : (7 - bits),
        };
        const auto [cycles, signed_step] =
            ComputeEnvelopeStep(rate, std::abs(static_cast<std::int32_t>(sweep.current)));
        const std::int32_t lo = neg ? std::numeric_limits<std::int16_t>::min() : 0;
        const std::int32_t hi = neg ? 0 : kLevelMax;
        sweep.current = static_cast<std::int16_t>(
            std::clamp<std::int32_t>(sweep.current + signed_step, lo, hi));
        sweep.wait = cycles;
    }
    return sweep.current;
}

inline std::int16_t InterpolateGaussPtr(const std::int16_t* h, std::uint32_t counter) noexcept
{
    const auto& g = kGauss[static_cast<std::size_t>((counter >> 4U) & 0xFFU)];
    std::int32_t acc = (static_cast<std::int32_t>(g[0]) * h[0]) >> kFractionBits;
    acc += (static_cast<std::int32_t>(g[1]) * h[1]) >> kFractionBits;
    acc += (static_cast<std::int32_t>(g[2]) * h[2]) >> kFractionBits;
    acc += (static_cast<std::int32_t>(g[3]) * h[3]) >> kFractionBits;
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
    const int f0 = kAdpcmPos[static_cast<std::size_t>(filter)];
    const int f1 = kAdpcmNeg[static_cast<std::size_t>(filter)];
    int p1 = prev1;
    int p2 = prev2;
    for (std::size_t i = 0U; i < kAdpcmBlockSamples; ++i)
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
    if (m_initialized)
    {
        return;
    }
    Reset(false);
    SetRegRaw(kRegSpuCnt, kCntSpuEnable | kCntMuteSpu | kCntCdEnable);
    SetRegRaw(kRegMainVolL, 0x3FFFU);
    SetRegRaw(kRegMainVolR, 0x3FFFU);
    SetRegRaw(kRegCdVolL, 0x7FFFU);
    SetRegRaw(kRegCdVolR, 0x7FFFU);
    m_main_vol_l.current = FixedVolume(0x3FFFU);
    m_main_vol_r.current = FixedVolume(0x3FFFU);
    SetRegRaw(kRegMainVolCurL, static_cast<std::uint16_t>(m_main_vol_l.current));
    SetRegRaw(kRegMainVolCurR, static_cast<std::uint16_t>(m_main_vol_r.current));
    m_initialized = true;
}

void Spu::Reset(bool hot)
{
    if (!hot)
    {
        m_ram.fill(0U);
    }
    m_voices = {};
    m_voice_window = {};
    m_regs.fill(0U);
    m_active_mask = 0U;
    m_transfer_addr = 0U;
    m_ticks = 0U;
    m_capture_pos = 0U;
    m_noise_level = 1;
    m_noise_timer = 0;
    m_main_vol_l = {};
    m_main_vol_r = {};
    m_reverb = {};
    m_initialized = true;
    SyncExternalRegs();
}

void Spu::BindExternalRegs(std::uint16_t* regs)
{
    m_external_regs = regs;
    SyncExternalRegs();
}

void Spu::SetRegRaw(std::size_t index, std::uint16_t value)
{
    m_regs[index] = value;
    if (m_external_regs != nullptr)
    {
        m_external_regs[index] = value;
    }
}

void Spu::SyncExternalRegs() const
{
    if (m_external_regs != nullptr)
    {
        std::memcpy(m_external_regs, m_regs.data(), kSpuRegBytes);
    }
}

void Spu::SetTransferAddr(std::uint32_t addr)
{
    m_transfer_addr = addr & kRamMask;
}

void Spu::FifoWrite(std::uint16_t word)
{
    m_ram[m_transfer_addr] = static_cast<std::uint8_t>(word & 0xFFU);
    m_ram[(m_transfer_addr + 1U) & kRamMask] = static_cast<std::uint8_t>(word >> 8U);
    m_transfer_addr = (m_transfer_addr + 2U) & kRamMask;
}

void Spu::MemRead(std::uint32_t offset, void* dst, std::uint32_t size) const
{
    CopyRamWrap<false>(m_ram.data(), offset, static_cast<std::uint8_t*>(dst), size);
}

void Spu::MemWrite(std::uint32_t offset, const void* src, std::uint32_t size)
{
    CopyRamWrap<true>(m_ram.data(), offset, static_cast<const std::uint8_t*>(src), size);
}

void Spu::KeyOnVoice(std::size_t voice)
{
    const std::size_t base = voice * kVoiceRegStride;
    SpuVoice& v = m_voices[voice];
    v.cur_addr = (static_cast<std::uint32_t>(m_regs[base + kVoiceAddr]) << kAddrShift) & kRamMask;
    v.repeat_addr =
        (static_cast<std::uint32_t>(m_regs[base + kVoiceLoopAddr]) << kAddrShift) & kRamMask;
    v.loop_addr_written = false;
    v.adpcm_prev1 = 0;
    v.adpcm_prev2 = 0;
    m_voice_window[voice][0] = m_voice_window[voice][1] = m_voice_window[voice][2] = 0;
    v.counter = 0U;
    v.ended = false;
    v.env_level = 0;
    v.env_phase = AdsrPhase::Attack;
    v.env_wait = ComputeEnvelopeStep(DecodeAdsrRate(AdsrPhase::Attack, m_regs[base + kVoiceAdsr1],
                                                    m_regs[base + kVoiceAdsr2]),
                                     0)
                     .first;
    SetRegRaw(base + kVoiceEnvX, 0U);
    SetEndxBit(m_regs, m_external_regs, voice, false);
    m_active_mask |= (1U << voice);
    DecodeBlock(voice);
}

void Spu::KeyOffVoice(std::size_t voice)
{
    SpuVoice& v = m_voices[voice];
    if (v.env_phase != AdsrPhase::Off && v.env_phase != AdsrPhase::Release)
    {
        v.env_phase = AdsrPhase::Release;
        const std::size_t base = voice * kVoiceRegStride;
        v.env_wait =
            ComputeEnvelopeStep(DecodeAdsrRate(AdsrPhase::Release, m_regs[base + kVoiceAdsr1],
                                               m_regs[base + kVoiceAdsr2]),
                                v.env_level)
                .first;
    }
}

void Spu::WriteVoiceReg(std::size_t voice, std::size_t field, std::size_t idx, std::uint16_t value)
{
    SpuVoice& v = m_voices[voice];
    if (field == kVoiceVolL && (value & kVolSweepBit) == 0U)
    {
        v.vol_l.current = FixedVolume(value);
    }
    else if (field == kVoiceVolR && (value & kVolSweepBit) == 0U)
    {
        v.vol_r.current = FixedVolume(value);
    }
    else if (field == kVoiceEnvX)
    {
        v.env_level = std::clamp<std::int32_t>(static_cast<std::int16_t>(value), 0, kLevelMax);
        SetRegRaw(idx, static_cast<std::uint16_t>(v.env_level));
    }
    else if (field == kVoiceLoopAddr)
    {
        v.repeat_addr = (static_cast<std::uint32_t>(value) << kAddrShift) & kRamMask;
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
    case kRegMainVolL:
        if ((value & kVolSweepBit) == 0U)
        {
            m_main_vol_l.current = FixedVolume(value);
            SetRegRaw(kRegMainVolCurL, static_cast<std::uint16_t>(m_main_vol_l.current));
        }
        break;
    case kRegMainVolR:
        if ((value & kVolSweepBit) == 0U)
        {
            m_main_vol_r.current = FixedVolume(value);
            SetRegRaw(kRegMainVolCurR, static_cast<std::uint16_t>(m_main_vol_r.current));
        }
        break;
    case kRegKeyOnLo:
        apply_mask(0U, 16U, true);
        break;
    case kRegKeyOnHi:
        apply_mask(16U, 8U, true);
        break;
    case kRegKeyOffLo:
        apply_mask(0U, 16U, false);
        break;
    case kRegKeyOffHi:
        apply_mask(16U, 8U, false);
        break;
    case kRegTransAddr:
        SetTransferAddr(static_cast<std::uint32_t>(value) << kAddrShift);
        break;
    case kRegRevBase:
        m_reverb.cursor = ReverbBase();
        break;
    case kRegTransFifo:
        FifoWrite(value);
        break;
    default:
        break;
    }
}

void Spu::WriteReg(std::uint32_t reg_offset, std::uint16_t value)
{
    if (reg_offset >= kSpuRegBytes || (reg_offset & 1U) != 0U)
    {
        return;
    }
    const std::size_t idx = reg_offset >> 1U;
    if (idx == kRegSpuStat || idx == kRegEndxLo || idx == kRegEndxHi)
    {
        return;
    }
    SetRegRaw(idx, value);
    if (reg_offset < kSpuNumVoices * 16U)
    {
        WriteVoiceReg(reg_offset / 16U, idx % kVoiceRegStride, idx, value);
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
    if (reg_offset >= 0x200U && reg_offset < 0x200U + (kSpuNumVoices * 4U))
    {
        const std::size_t voice = (reg_offset - 0x200U) >> 2U;
        return static_cast<std::uint16_t>((reg_offset & 2U) == 0U ? m_voices[voice].vol_l.current
                                                                  : m_voices[voice].vol_r.current);
    }
    if (reg_offset >= kSpuRegBytes)
    {
        return 0U;
    }
    const std::size_t idx = reg_offset >> 1U;
    if (idx == kRegTransAddr)
    {
        return static_cast<std::uint16_t>((m_transfer_addr >> kAddrShift) & 0xFFFFU);
    }
    if (idx == kRegSpuStat)
    {
        return static_cast<std::uint16_t>((m_regs[kRegSpuCnt] & 0x003FU) |
                                          (m_regs[kRegSpuStat] & kStatCaptureHalf));
    }
    return m_regs[idx];
}

void Spu::DecodeBlock(std::size_t voice)
{
    SpuVoice& v = m_voices[voice];
    std::array<std::uint8_t, kAdpcmBlockBytes> wrap_raw{};
    const std::uint8_t* raw = nullptr;
    if (v.cur_addr <= kSpuRamSize - kAdpcmBlockBytes) [[likely]]
    {
        raw = &m_ram[v.cur_addr];
    }
    else
    {
        for (std::size_t i = 0U; i < kAdpcmBlockBytes; ++i)
        {
            wrap_raw[i] = m_ram[(v.cur_addr + i) & kRamMask];
        }
        raw = wrap_raw.data();
    }
    v.block_flags = raw[1];
    if ((v.block_flags & 0x04U) != 0U && !v.loop_addr_written)
    {
        v.repeat_addr = v.cur_addr;
    }
    DecodeAdpcmBlockImpl(raw, v.adpcm_prev1, v.adpcm_prev2, m_voice_window[voice].data() + 3U);
}

void Spu::NextBlock(std::size_t voice)
{
    SpuVoice& v = m_voices[voice];
    if ((v.block_flags & 0x01U) != 0U)
    {
        SetEndxBit(m_regs, m_external_regs, voice, true);
        if ((v.block_flags & 0x02U) != 0U)
        {
            v.cur_addr = v.repeat_addr;
        }
        else
        {
            v.env_level = 0;
            v.env_phase = AdsrPhase::Off;
            v.ended = true;
            m_active_mask &= ~(1U << voice);
            SetRegRaw((voice * kVoiceRegStride) + kVoiceEnvX, 0U);
            return;
        }
    }
    else
    {
        v.cur_addr = (v.cur_addr + static_cast<std::uint32_t>(kAdpcmBlockBytes)) & kRamMask;
    }
    auto& w = m_voice_window[voice];
    w[0] = w[kAdpcmBlockSamples];
    w[1] = w[kAdpcmBlockSamples + 1U];
    w[2] = w[kAdpcmBlockSamples + 2U];
    DecodeBlock(voice);
}

void Spu::StepEnvelopeSlow(std::size_t voice)
{
    SpuVoice& v = m_voices[voice];
    const std::size_t base = voice * kVoiceRegStride;
    const std::uint16_t adsr1 = m_regs[base + kVoiceAdsr1];
    const std::uint16_t adsr2 = m_regs[base + kVoiceAdsr2];
    const AdsrPhase old_phase = v.env_phase;
    const std::int32_t old_level = v.env_level;
    const RateParams rate = DecodeAdsrRate(old_phase, adsr1, adsr2);
    v.env_level = std::clamp<std::int32_t>(old_level + ComputeEnvelopeStep(rate, old_level).second,
                                           0, kLevelMax);

    if (old_phase == AdsrPhase::Attack && v.env_level >= kLevelMax)
    {
        v.env_phase = AdsrPhase::Decay;
    }
    else if (old_phase == AdsrPhase::Decay &&
             v.env_level <= std::min<std::int32_t>(((adsr1 & 0x0F) + 1) * 0x800, kLevelMax))
    {
        v.env_phase = AdsrPhase::Sustain;
    }
    else if (old_phase == AdsrPhase::Release && v.env_level == 0)
    {
        v.env_phase = AdsrPhase::Off;
        m_active_mask &= ~(1U << voice);
    }

    if (v.env_phase != AdsrPhase::Off)
    {
        const RateParams next_rate =
            (v.env_phase == old_phase) ? rate : DecodeAdsrRate(v.env_phase, adsr1, adsr2);
        v.env_wait = ComputeEnvelopeStep(next_rate, v.env_level).first;
    }
    if (v.env_level != old_level)
    {
        SetRegRaw(base + kVoiceEnvX, static_cast<std::uint16_t>(v.env_level));
    }
}

void Spu::AdvanceNoiseSilent(int block)
{
    const auto step = static_cast<std::int32_t>(4U + ((m_regs[kRegSpuCnt] >> 8U) & 3U));
    const std::int32_t total = step * block;
    if (m_noise_timer >= total) [[likely]]
    {
        m_noise_timer -= total;
        return;
    }
    for (int i = 0; i < block; ++i)
    {
        (void)StepNoise();
    }
}

std::int16_t Spu::StepNoise()
{
    const std::uint16_t cnt = m_regs[kRegSpuCnt];
    m_noise_timer -= static_cast<std::int32_t>(4U + ((cnt >> 8U) & 3U));
    if (m_noise_timer < 0)
    {
        const auto u = static_cast<std::uint16_t>(m_noise_level);
        const auto parity = static_cast<std::uint16_t>(
            ((u >> 15U) ^ (u >> 12U) ^ (u >> 11U) ^ (u >> 10U) ^ 1U) & 1U);
        m_noise_level = static_cast<std::int16_t>((u << 1U) | parity);
        const auto period = static_cast<std::int32_t>(0x20000U >> ((cnt >> 10U) & 15U));
        m_noise_timer += period;
        if (m_noise_timer < 0)
        {
            m_noise_timer += period;
        }
    }
    return m_noise_level;
}

std::uint32_t Spu::ReverbBase() const
{
    const std::uint32_t raw =
        (static_cast<std::uint32_t>(m_regs[kRegRevBase]) << kAddrShift) & kRamMask;
    return std::min(raw, static_cast<std::uint32_t>(kSpuRamSize - 2U)) & ~1U;
}

struct Spu::ReverbBlockParams
{
    std::uint32_t base = 0U;
    std::int32_t span = 0;
    bool write_enabled = false;
    std::array<std::int32_t, 2> m_same{}, m_same_prev{}, d_same{}, m_diff{}, m_diff_prev{},
        d_diff_other{}, m_apf1{}, d_apf1{}, m_apf2{}, d_apf2{};
    std::array<std::array<std::int32_t, 4>, 2> m_comb{};
};

std::int16_t Spu::ReverbNetwork(int ch, std::int32_t input, const ReverbBlockParams& rp)
{
    const auto c = static_cast<std::size_t>(ch);
    const std::uint16_t* const r = &m_regs[kRegRevBaseIdx];
    std::uint8_t* const ram = m_ram.data();
    const std::uint32_t base = rp.base;
    const std::int32_t rel =
        static_cast<std::int32_t>(m_reverb.cursor) - static_cast<std::int32_t>(base);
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

    const std::int32_t v_in = Mul15(input, r[kRevVLIn + c]);
    const std::uint16_t v_wall = r[kRevVWall];
    const std::uint16_t v_iir = r[kRevVIir];
    {
        const std::int32_t prev = rd(rp.m_same_prev[c]);
        wr(rp.m_same[c], Mul15(v_in + Mul15(rd(rp.d_same[c]), v_wall) - prev, v_iir) + prev);
    }
    {
        const std::int32_t prev = rd(rp.m_diff_prev[c]);
        wr(rp.m_diff[c], Mul15(v_in + Mul15(rd(rp.d_diff_other[c]), v_wall) - prev, v_iir) + prev);
    }
    std::int32_t comb = 0;
    for (std::size_t k = 0U; k < 4U; ++k)
    {
        comb += Mul15(rd(rp.m_comb[c][k]), r[kRevVComb1 + k]);
    }
    const std::int32_t delayed1 = rd(rp.d_apf1[c]);
    const std::int32_t next1 = comb - Mul15(delayed1, r[kRevVApf1]);
    wr(rp.m_apf1[c], next1);
    const std::int32_t apf1 = Mul15(next1, r[kRevVApf1]) + delayed1;

    const std::int32_t delayed2 = rd(rp.d_apf2[c]);
    const std::int32_t next2 = apf1 - Mul15(delayed2, r[kRevVApf2]);
    wr(rp.m_apf2[c], next2);
    return core::Clamp16(Mul15(next2, r[kRevVApf2]) + delayed2);
}

std::int32_t Spu::ReverbDownsample(int ch, std::uint32_t centre) const
{
    const auto c_idx = static_cast<std::size_t>(ch);
    const std::uint32_t first_slot = (centre - 19U) & 63U;
    const std::uint32_t tap_parity = first_slot & 1U;
    const std::int32_t fir_acc =
        EvalReverbFir(&m_reverb.input_half[c_idx][tap_parity][first_slot >> 1U]);
    const std::int64_t acc = (static_cast<std::int64_t>(
                                  m_reverb.input_half[c_idx][tap_parity ^ 1U][(centre & 63U) >> 1U])
                              << kFractionBits) +
                             static_cast<std::int64_t>(fir_acc);
    return core::Clamp16(static_cast<std::int32_t>(acc >> (kFractionBits + 1U)));
}

std::int32_t Spu::ReverbUpsample(int ch, bool on_output_frame) const
{
    const auto c_idx = static_cast<std::size_t>(ch);
    const std::uint32_t t = m_reverb.output_ticks[c_idx];
    if (on_output_frame)
    {
        return m_reverb.output_ring[c_idx][(t - 10U) & 31U];
    }
    return core::Clamp16(EvalReverbFir(&m_reverb.output_ring[c_idx][(t - 20U) & 31U]) >>
                         kFractionBits);
}

std::pair<std::int32_t, std::int32_t> Spu::ReverbTick(std::int32_t in_left, std::int32_t in_right,
                                                      const ReverbBlockParams& rp)
{
    const std::uint32_t n = m_ticks;
    const int ch = static_cast<int>(n & 1U);
    const std::uint32_t parity = n & 1U;
    const std::uint32_t half_idx = (n >> 1U) & 31U;
    m_reverb.input_half[0][parity][half_idx] = m_reverb.input_half[0][parity][half_idx + 32U] =
        static_cast<std::int16_t>(in_left);
    m_reverb.input_half[1][parity][half_idx] = m_reverb.input_half[1][parity][half_idx + 32U] =
        static_cast<std::int16_t>(in_right);
    const std::uint32_t out_idx = m_reverb.output_ticks[static_cast<std::size_t>(ch)]++ & 31U;
    const std::int16_t rev_out = ReverbNetwork(ch, ReverbDownsample(ch, n - 19U), rp);
    m_reverb.output_ring[static_cast<std::size_t>(ch)][out_idx] =
        m_reverb.output_ring[static_cast<std::size_t>(ch)][out_idx + 32U] = rev_out;
    if (ch == 1)
    {
        m_reverb.cursor += 2U;
        if (m_reverb.cursor >= kSpuRamSize || m_reverb.cursor < rp.base)
        {
            m_reverb.cursor = rp.base;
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
    SpuVoice& v = m_voices[voice];
    const std::int16_t* const win = m_voice_window[voice].data();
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
            static_cast<std::int16_t>((static_cast<std::int32_t>(raw) * env) >> kFractionBits));
        const std::int32_t vl = (s * vl_cur) >> kFractionBits;
        const std::int32_t vr = (s * vr_cur) >> kFractionBits;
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
    SpuVoice& v = m_voices[voice];
    while (v.counter >= kBlockCounterLimit)
    {
        v.counter -= kBlockCounterLimit;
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
    const SpuVoice& v = m_voices[voice];
    if (v.env_phase != AdsrPhase::Sustain)
    {
        return 0;
    }
    const std::size_t base = voice * kVoiceRegStride;
    const RateParams sr =
        DecodeAdsrRate(AdsrPhase::Sustain, m_regs[base + kVoiceAdsr1], m_regs[base + kVoiceAdsr2]);
    const bool at_bound =
        (sr.decrease && v.env_level == 0) || (!sr.decrease && v.env_level == kLevelMax);
    return at_bound ? ComputeEnvelopeStep(sr, v.env_level).first : 0;
}

void Spu::RenderSimpleVoiceBlock(std::size_t voice, int block, const VoiceBlockCtx& ctx,
                                 const VoiceBlockParams& p)
{
    SpuVoice& v = m_voices[voice];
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
                         : (static_cast<int>((kBlockCounterLimit - 1U - v.counter) / step) + 1);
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
        if (stuck_cycles <= 0)
        {
            v.env_wait -= run;
            if (v.env_wait <= 0)
            {
                StepEnvelopeSlow(voice);
                if (v.env_phase == AdsrPhase::Off)
                {
                    return;
                }
                stuck_cycles = StationarySustainCycles(voice);
            }
        }
        else
        {
            stuck_samples += run;
        }
        i += run;
    }

    if (stuck_cycles > 0 && stuck_samples > 0)
    {
        if (v.env_wait > stuck_samples)
        {
            v.env_wait -= stuck_samples;
        }
        else
        {
            const std::int64_t left =
                (static_cast<std::int64_t>(stuck_samples) - v.env_wait) % stuck_cycles;
            v.env_wait = left == 0 ? stuck_cycles : (stuck_cycles - left);
        }
    }
}

void Spu::MixBlockOutput(std::int16_t* out, int block, const std::int32_t* dry_l,
                         const std::int32_t* dry_r, const std::int32_t* rev_l,
                         const std::int32_t* rev_r, const std::int16_t* cd_pcm,
                         const std::int16_t* cap_v1, const std::int16_t* cap_v3)
{
    const std::uint16_t spucnt = m_regs[kRegSpuCnt];
    const std::uint16_t reg_rev_l = m_regs[kRegRevVolL];
    const std::uint16_t reg_rev_r = m_regs[kRegRevVolR];
    const std::uint16_t reg_main_l = m_regs[kRegMainVolL];
    const std::uint16_t reg_main_r = m_regs[kRegMainVolR];
    const std::uint16_t reg_cd_l = m_regs[kRegCdVolL];
    const std::uint16_t reg_cd_r = m_regs[kRegCdVolR];
    const bool cd_enable = (spucnt & kCntCdEnable) != 0U;
    const bool cd_reverb = (spucnt & kCntCdReverb) != 0U;
    const bool fixed_ml = (reg_main_l & kVolSweepBit) == 0U;
    const bool fixed_mr = (reg_main_r & kVolSweepBit) == 0U;
    const std::int16_t fixed_ml_val = fixed_ml ? FixedVolume(reg_main_l) : std::int16_t{0};
    const std::int16_t fixed_mr_val = fixed_mr ? FixedVolume(reg_main_r) : std::int16_t{0};
    const bool reverb_active =
        (spucnt & kCntRevMasterEnable) != 0U || reg_rev_l != 0U || reg_rev_r != 0U;

    ReverbBlockParams rp{};
    if (reverb_active)
    {
        const std::uint16_t* const r = &m_regs[kRegRevBaseIdx];
        rp.base = ReverbBase();
        rp.span = static_cast<std::int32_t>(kSpuRamSize - rp.base);
        rp.write_enabled = (spucnt & kCntRevMasterEnable) != 0U;
        const auto d_apf1 = static_cast<std::int32_t>(r[kRevDApf1]);
        const auto d_apf2 = static_cast<std::int32_t>(r[kRevDApf2]);
        for (std::size_t c = 0U; c < 2U; ++c)
        {
            const std::int32_t ms = RegBytes(r[kRevMLSame + c]);
            const std::int32_t md = RegBytes(r[kRevMLDiff + c]);
            rp.m_same[c] = NormReverbOffset(ms, rp.span);
            rp.m_same_prev[c] = NormReverbOffset(ms - 2, rp.span);
            rp.d_same[c] = NormReverbOffset(RegBytes(r[kRevDLSame + c]), rp.span);
            rp.m_diff[c] = NormReverbOffset(md, rp.span);
            rp.m_diff_prev[c] = NormReverbOffset(md - 2, rp.span);
            rp.d_diff_other[c] = NormReverbOffset(RegBytes(r[kRevDLDiff + (c ^ 1U)]), rp.span);
            rp.m_comb[c] = {NormReverbOffset(RegBytes(r[kRevMLComb1 + c]), rp.span),
                            NormReverbOffset(RegBytes(r[kRevMLComb2 + c]), rp.span),
                            NormReverbOffset(RegBytes(r[kRevMLComb3 + c]), rp.span),
                            NormReverbOffset(RegBytes(r[kRevMLComb4 + c]), rp.span)};
            rp.m_apf1[c] = NormReverbOffset(RegBytes(r[kRevMLApf1 + c]), rp.span);
            rp.d_apf1[c] = NormReverbOffset(
                (static_cast<std::int32_t>(r[kRevMLApf1 + c]) - d_apf1) << kAddrShift, rp.span);
            rp.m_apf2[c] = NormReverbOffset(RegBytes(r[kRevMLApf2 + c]), rp.span);
            rp.d_apf2[c] = NormReverbOffset(
                (static_cast<std::int32_t>(r[kRevMLApf2 + c]) - d_apf2) << kAddrShift, rp.span);
        }
    }

    const std::int32_t mute_mask = (spucnt & kCntMuteSpu) != 0U ? -1 : 0;
    for (int i = 0; i < block; ++i)
    {
        const auto idx = static_cast<std::size_t>(i);
        std::int32_t dl = dry_l[idx] & mute_mask;
        std::int32_t dr = dry_r[idx] & mute_mask;
        std::int32_t rl = rev_l[idx] & mute_mask;
        std::int32_t rr = rev_r[idx] & mute_mask;
        const std::int16_t cd_l = cd_pcm[idx * 2U];
        const std::int16_t cd_r = cd_pcm[(idx * 2U) + 1U];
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
            StepSweepAndCurrent(m_main_vol_l, reg_main_l, fixed_ml, fixed_ml_val);
        const std::int32_t mr_cur =
            StepSweepAndCurrent(m_main_vol_r, reg_main_r, fixed_mr, fixed_mr_val);
        out[idx * 2U] =
            core::Clamp16(((core::Clamp16(dl) * ml_cur) >> kFractionBits) + Mul15(ro_l, reg_rev_l));
        out[(idx * 2U) + 1U] =
            core::Clamp16(((core::Clamp16(dr) * mr_cur) >> kFractionBits) + Mul15(ro_r, reg_rev_r));
        const std::array<std::int16_t, 4> cap = {cd_l, cd_r, cap_v1[idx], cap_v3[idx]};
        for (std::uint32_t slot = 0U; slot < 4U; ++slot)
        {
            core::WriteLe16(&m_ram[(slot * 0x400U) | m_capture_pos],
                            static_cast<std::uint16_t>(cap[slot]));
        }
        m_capture_pos = static_cast<std::uint16_t>((m_capture_pos + 2U) & 0x3FFU);
        ++m_ticks;
    }
    const std::uint16_t half = (m_capture_pos & 0x200U) != 0U ? kStatCaptureHalf : 0U;
    SetRegRaw(kRegSpuStat,
              static_cast<std::uint16_t>((m_regs[kRegSpuStat] & ~kStatCaptureHalf) | half));
    SetRegRaw(kRegMainVolCurL, static_cast<std::uint16_t>(m_main_vol_l.current));
    SetRegRaw(kRegMainVolCurR, static_cast<std::uint16_t>(m_main_vol_r.current));
}

void Spu::RenderActiveVoices(int block, std::int32_t* dry_l, std::int32_t* dry_r,
                             std::int32_t* rev_l, std::int32_t* rev_r, std::int16_t* cap_v1,
                             std::int16_t* cap_v3)
{
    std::array<std::int16_t, kBlockMaxFrames> prev_voice{};
    std::array<std::int16_t, kBlockMaxFrames> noise_buf{};
    const auto mask32 = [&](std::size_t lo, std::size_t hi)
    {
        return static_cast<std::uint32_t>(m_regs[lo]) |
               (static_cast<std::uint32_t>(m_regs[hi]) << 16U);
    };
    const std::uint32_t pmon_mask = mask32(kRegPmonLo, kRegPmonHi);
    const std::uint32_t noise_mask = mask32(kRegNonLo, kRegNonHi);
    const std::uint32_t rev_mask = mask32(kRegEonLo, kRegEonHi);
    if ((noise_mask & m_active_mask) == 0U)
    {
        AdvanceNoiseSilent(block);
    }
    else
    {
        for (int i = 0; i < block; ++i)
        {
            noise_buf[static_cast<std::size_t>(i)] = StepNoise();
        }
    }
    std::uint32_t active = m_active_mask;
    std::size_t last_recorded = kSpuNumVoices;
    while (active != 0U)
    {
        const auto voice = static_cast<std::size_t>(std::countr_zero(active));
        active &= (active - 1U);
        const bool use_pmon = (voice > 0U) && ((pmon_mask & (1U << voice)) != 0U);
        if (use_pmon && last_recorded != voice - 1U)
        {
            prev_voice.fill(0);
        }
        const bool record_prev =
            (voice + 1U < kSpuNumVoices) && ((pmon_mask & (1U << (voice + 1U))) != 0U);
        const bool use_noise = (noise_mask & (1U << voice)) != 0U;
        const bool reverb_send = (rev_mask & (1U << voice)) != 0U;

        SpuVoice& v = m_voices[voice];
        if (v.env_phase == AdsrPhase::Off || v.ended)
        {
            if (record_prev)
            {
                std::fill_n(prev_voice.data(), block, std::int16_t{0});
            }
            last_recorded = record_prev ? voice : last_recorded;
            continue;
        }
        const std::size_t base = voice * kVoiceRegStride;
        const std::uint16_t reg_vl = m_regs[base + kVoiceVolL];
        const std::uint16_t reg_vr = m_regs[base + kVoiceVolR];
        const std::uint32_t pitch = m_regs[base + kVoicePitch];
        const std::uint32_t clamped_pitch = std::min(pitch, kPitchMax);
        const bool fixed_vl = (reg_vl & kVolSweepBit) == 0U;
        const bool fixed_vr = (reg_vr & kVolSweepBit) == 0U;
        const std::int16_t fixed_vl_val = fixed_vl ? FixedVolume(reg_vl) : std::int16_t{0};
        const std::int16_t fixed_vr_val = fixed_vr ? FixedVolume(reg_vr) : std::int16_t{0};

        if (!use_noise && !use_pmon && !record_prev && voice != 1U && voice != 3U && fixed_vl &&
            fixed_vr)
        {
            RenderSimpleVoiceBlock(voice, block, {reverb_send, dry_l, dry_r, rev_l, rev_r},
                                   {fixed_vl_val, fixed_vr_val, clamped_pitch});
        }
        else
        {
            for (int i = 0; i < block; ++i)
            {
                if (!AdvanceToReadyBlock(voice))
                {
                    if (record_prev)
                    {
                        std::fill(prev_voice.data() + i, prev_voice.data() + block,
                                  std::int16_t{0});
                    }
                    break;
                }
                const std::int16_t raw =
                    use_noise ? noise_buf[static_cast<std::size_t>(i)]
                              : InterpolateGaussPtr(m_voice_window[voice].data() +
                                                        static_cast<std::size_t>(v.counter >> 12U),
                                                    v.counter);
                const auto s = static_cast<std::int16_t>(
                    (static_cast<std::int32_t>(raw) * v.env_level) >> kFractionBits);
                if (record_prev)
                {
                    prev_voice[static_cast<std::size_t>(i)] = s;
                }
                if (voice == 1U)
                {
                    cap_v1[i] = s;
                }
                else if (voice == 3U)
                {
                    cap_v3[i] = s;
                }
                if (--v.env_wait <= 0)
                {
                    StepEnvelopeSlow(voice);
                }
                std::uint32_t step = clamped_pitch;
                if (use_pmon)
                {
                    const std::int32_t factor =
                        static_cast<std::int32_t>(prev_voice[static_cast<std::size_t>(i)]) + 0x8000;
                    const auto wrapped =
                        static_cast<std::uint32_t>(
                            (static_cast<std::int32_t>(static_cast<std::int16_t>(pitch)) *
                             factor) >>
                            kFractionBits) &
                        0xFFFFU;
                    step = std::min(wrapped, kPitchMax);
                }
                v.counter += step;
                const std::int32_t vl =
                    (static_cast<std::int32_t>(s) *
                     StepSweepAndCurrent(v.vol_l, reg_vl, fixed_vl, fixed_vl_val)) >>
                    kFractionBits;
                const std::int32_t vr =
                    (static_cast<std::int32_t>(s) *
                     StepSweepAndCurrent(v.vol_r, reg_vr, fixed_vr, fixed_vr_val)) >>
                    kFractionBits;
                dry_l[i] += vl;
                dry_r[i] += vr;
                if (reverb_send)
                {
                    rev_l[i] += vl;
                    rev_r[i] += vr;
                }
                if (v.env_phase == AdsrPhase::Off)
                {
                    if (record_prev && i + 1 < block)
                    {
                        std::fill(prev_voice.data() + i + 1, prev_voice.data() + block,
                                  std::int16_t{0});
                    }
                    break;
                }
            }
        }
        last_recorded = record_prev ? voice : last_recorded;
    }
}

void Spu::RenderBlock(std::int16_t* out, int block, SpuCdPullFn cd_pull)
{
    std::array<std::int32_t, kBlockMaxFrames> dry_l{};
    std::array<std::int32_t, kBlockMaxFrames> dry_r{};
    std::array<std::int32_t, kBlockMaxFrames> rev_l{};
    std::array<std::int32_t, kBlockMaxFrames> rev_r{};
    std::array<std::int16_t, kBlockMaxFrames> cap_v1{};
    std::array<std::int16_t, kBlockMaxFrames> cap_v3{};
    std::array<std::int16_t, kBlockMaxFrames * 2U> cd_pcm{};

    if (cd_pull != nullptr)
    {
        (void)cd_pull(cd_pcm.data(), static_cast<std::size_t>(block));
    }
    RenderActiveVoices(block, dry_l.data(), dry_r.data(), rev_l.data(), rev_r.data(), cap_v1.data(),
                       cap_v3.data());
    MixBlockOutput(out, block, dry_l.data(), dry_r.data(), rev_l.data(), rev_r.data(),
                   cd_pcm.data(), cap_v1.data(), cap_v3.data());
}

void Spu::PullSamples(std::int16_t* out, int frames, SpuCdPullFn cd_pull)
{
    if (frames <= 0)
    {
        return;
    }
    if (!m_initialized)
    {
        std::memset(out, 0, static_cast<std::size_t>(frames) * 2U * sizeof(std::int16_t));
        return;
    }
    for (int done = 0; done < frames;)
    {
        const int block = std::min(frames - done, static_cast<int>(kBlockMaxFrames));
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
        if (size <= psx::kSectorSize && size % psx::kDmaBlockBytes != 0U &&
            psx::ActiveArenas() != nullptr)
        {
            constexpr auto kAreaWork =
                psx::kArenaTable[static_cast<std::size_t>(psx::ArenaId::AreaWork)];
            const auto slot_offset = psx::ActiveArenas()->GuestAddress(src) - kAreaWork.ps1_base;
            if (slot_offset >= psx::kSectorSize &&
                slot_offset <= kAreaWork.size - psx::kSectorSize &&
                slot_offset % psx::kSectorSize == 0U)
            {
                size = (size + psx::kDmaBlockBytes - 1U) & ~(psx::kDmaBlockBytes - 1U);
            }
        }
        psx::GlobalSpu().MemWrite(offset, src, size);
    }
}
// NOLINTEND(readability-identifier-naming)
