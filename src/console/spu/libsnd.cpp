#include "../../base/memory.h"
#define _Static_assert static_assert
#include "libsnd_private.h"
#undef _Static_assert
#include <psyz.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <libsnd.h>
#include <libspu.h>
#include <span>

// NOLINTBEGIN(readability-identifier-naming, bugprone-reserved-identifier)
extern "C"
{
    void Psyz_SpuBindExternalRegs(unsigned short* regs);
    void Psx_SpuSetMusicVoiceMask(unsigned int mask);
    void Psx_SpuMarkNextKeyOnMusic(int voice);

    extern short _snd_seq_s_max;
    extern short _snd_seq_t_max;
    extern int _snd_ev_flag;
    extern SndSsMarkCallbackProc _SsMarkCallback[32][16];
    extern unsigned int VBLANK_MINUS;
    extern int _snd_openflag;
    extern SPU_RXX* _svm_sreg;
    extern unsigned int _svm_envx_ptr;
    extern char _ss_spu_vm_rec[0x110];
    extern s32 _spu_isCalled;
    extern char _svm_auto_kof_mode;
}
// NOLINTEND(readability-identifier-naming, bugprone-reserved-identifier)

namespace
{

constexpr int kMaxSeqAccess = 32;
constexpr int kMaxSeqPerSep = 16;
constexpr int kMaxMidiChannels = 16;
constexpr int kMaxTonesPerProgram = 16;
constexpr int kMaxMidiValue = 127;
constexpr int kMidiPanCenter = 64;
constexpr int kMidiPanScale = 63;
constexpr int kMidiDamperThreshold = 64;
constexpr unsigned int kDefaultVblankRate = 60U;
constexpr int kMicrosPerMinute = 60'000'000;
constexpr unsigned int kTempoScaleFactor = 10U;
constexpr unsigned int kSpuMaxVolume = 0x3FFFU;
constexpr unsigned int kVolumeNormDenom = 0x3F01U;
constexpr unsigned int kSpuMaxPitch = 0x3FFFU;
constexpr unsigned int kSpuVoiceStrideBytes = 0x10U;
constexpr unsigned int kSpuCommonBaseOffset = 0x180U;
constexpr uint8_t kSregDirtyVolumeMask = 3U;
constexpr uint8_t kSregDirtyPitchMask = 4U;
constexpr int kSemitonesPerOctave = 12;
constexpr int kPitchStepsPerSemitone = 16;
constexpr int kPitchShiftDivisor = 8;
constexpr int kMidiMiddleC = 60;
constexpr int kReferenceOctave = 5;
constexpr int kMaxPitchShift = 16;
constexpr short kSelfSep = 0x21;
constexpr int kNoiseVagIndex = 0xFF;
constexpr int kBendCenter = 0x2000;
constexpr int kBendFinePerSemitone = 128;
constexpr int kInfiniteLoopMarker = 127;
constexpr unsigned int kSndByteMask = 0xFFU;
constexpr int kSndByteShift = 8;
constexpr int kMidiStatusBit = 0x80;
constexpr int kMidiStatusMask = 0xF0;
constexpr int kMidiChannelMask = 0x0F;
constexpr int kMidiNoteOff = 0x80;
constexpr int kMidiNoteOn = 0x90;
constexpr int kMidiControl = 0xB0;
constexpr int kMidiProgram = 0xC0;
constexpr int kMidiPressure = 0xD0;
constexpr int kMidiBend = 0xE0;
constexpr int kMidiMeta = 0xFF;
constexpr uint8_t kMetaTempo = 0x51U;
constexpr uint8_t kMetaEnd = 0x2FU;
constexpr int kMetaTempoLength = 3;
constexpr uint8_t kMidiCcDataEntry = 6U;
constexpr uint8_t kMidiCcMainVolume = 7U;
constexpr uint8_t kMidiCcPan = 10U;
constexpr uint8_t kMidiCcDamper = 64U;
constexpr uint8_t kMidiCcNrpnLsb = 98U;
constexpr uint8_t kMidiCcNrpnMsb = 99U;
constexpr uint8_t kMidiCcRpnLsb = 100U;
constexpr uint8_t kMidiCcRpnMsb = 101U;
constexpr uint8_t kNrpnLoopStart = 20U;
constexpr uint8_t kNrpnLoopEnd = 30U;
constexpr uint8_t kNrpnMarkCallback = 40U;
constexpr unsigned int kSeqFlagDecrescendo = SEQ_FLAG_20;
constexpr unsigned int kSeqFlagAccel = 0x40U;
constexpr unsigned int kSeqFlagRitard = 0x80U;
constexpr uint8_t kDefaultVoiceFlags = 1U;
constexpr uint8_t kNoiseVoiceFlags = 2U;
constexpr int16_t kDamperActiveValue = 2;

constexpr int8_t kRetailCcDataEntry = 2;
constexpr int8_t kRetailCcMainVol = 3;
constexpr int8_t kRetailCcPanpot = 4;
constexpr int8_t kRetailCcDamper = 5;
constexpr int8_t kRetailCcNrpn1 = 6;
constexpr int8_t kRetailCcNrpn2 = 7;
constexpr int8_t kRetailCcRpn1 = 8;
constexpr int8_t kRetailCcRpn2 = 9;

struct SeqNrpnState
{
    uint8_t msb = 0;
    uint8_t lsb = 0;
    bool has_msb = false;
    bool has_lsb = false;
    uint8_t loop_count = 0;
    bool has_loop_count = false;
};

struct ControlSlotMapping
{
    uint8_t cc;
    int8_t slot;
};

std::array<std::array<SeqNrpnState, kMaxSeqPerSep>, kMaxSeqAccess> s_nrpn{};
std::array<std::array<uint16_t, kMaxSeqPerSep>, kMaxSeqAccess> s_damper_mask{};
std::array<uint8_t, NUM_VOICES> s_voice_damper_deferred{};

constexpr std::array<uint16_t, 196> kPitchTable = {
    0x1000, 0x100E, 0x101D, 0x102C, 0x103B, 0x104A, 0x1059, 0x1068, 0x1078, 0x1087, 0x1096, 0x10A5,
    0x10B5, 0x10C4, 0x10D4, 0x10E3, 0x10F3, 0x1103, 0x1113, 0x1122, 0x1132, 0x1142, 0x1152, 0x1162,
    0x1172, 0x1182, 0x1193, 0x11A3, 0x11B3, 0x11C4, 0x11D4, 0x11E5, 0x11F5, 0x1206, 0x1216, 0x1227,
    0x1238, 0x1249, 0x125A, 0x126B, 0x127C, 0x128D, 0x129E, 0x12AF, 0x12C1, 0x12D2, 0x12E3, 0x12F5,
    0x1306, 0x1318, 0x132A, 0x133C, 0x134D, 0x135F, 0x1371, 0x1383, 0x1395, 0x13A7, 0x13BA, 0x13CC,
    0x13DE, 0x13F1, 0x1403, 0x1416, 0x1428, 0x143B, 0x144E, 0x1460, 0x1473, 0x1486, 0x1499, 0x14AC,
    0x14BF, 0x14D3, 0x14E6, 0x14F9, 0x150D, 0x1520, 0x1534, 0x1547, 0x155B, 0x156F, 0x1583, 0x1597,
    0x15AB, 0x15BF, 0x15D3, 0x15E7, 0x15FB, 0x1610, 0x1624, 0x1638, 0x164D, 0x1662, 0x1676, 0x168B,
    0x16A0, 0x16B5, 0x16CA, 0x16DF, 0x16F4, 0x170A, 0x171F, 0x1734, 0x174A, 0x175F, 0x1775, 0x178B,
    0x17A1, 0x17B6, 0x17CC, 0x17E2, 0x17F9, 0x180F, 0x1825, 0x183B, 0x1852, 0x1868, 0x187F, 0x1896,
    0x18AC, 0x18C3, 0x18DA, 0x18F1, 0x1908, 0x191F, 0x1937, 0x194E, 0x1965, 0x197D, 0x1995, 0x19AC,
    0x19C4, 0x19DC, 0x19F4, 0x1A0C, 0x1A24, 0x1A3C, 0x1A55, 0x1A6D, 0x1A85, 0x1A9E, 0x1AB7, 0x1ACF,
    0x1AE8, 0x1B01, 0x1B1A, 0x1B33, 0x1B4C, 0x1B66, 0x1B7F, 0x1B98, 0x1BB2, 0x1BCC, 0x1BE5, 0x1BFF,
    0x1C19, 0x1C33, 0x1C4D, 0x1C67, 0x1C82, 0x1C9C, 0x1CB7, 0x1CD1, 0x1CEC, 0x1D07, 0x1D22, 0x1D3D,
    0x1D58, 0x1D73, 0x1D8E, 0x1DA9, 0x1DC5, 0x1DE0, 0x1DFC, 0x1E18, 0x1E34, 0x1E50, 0x1E6C, 0x1E88,
    0x1EA4, 0x1EC1, 0x1EDD, 0x1EFA, 0x1F16, 0x1F33, 0x1F50, 0x1F6D, 0x1F8A, 0x1FA7, 0x1FC5, 0x1FE2,
    0x2000, 0x0000, 0x0000, 0x0000,
};

constexpr std::array<uint16_t, 8> kDefaultVoiceRegs = {0x0000, 0x0000, 0x1000, 0x3000,
                                                       0x00BF, 0x0000, 0x0000, 0x0000};
constexpr std::array<uint16_t, 16> kDefaultStateRegs = {
    0x3FFF, 0x3FFF, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
    0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
};

constexpr std::array<ControlSlotMapping, 8> kControlSlots = {{
    {kMidiCcDataEntry, kRetailCcDataEntry},
    {kMidiCcMainVolume, kRetailCcMainVol},
    {kMidiCcPan, kRetailCcPanpot},
    {kMidiCcDamper, kRetailCcDamper},
    {kMidiCcNrpnLsb, kRetailCcNrpn1},
    {kMidiCcNrpnMsb, kRetailCcNrpn2},
    {kMidiCcRpnLsb, kRetailCcRpn1},
    {kMidiCcRpnMsb, kRetailCcRpn2},
}};

[[nodiscard]] constexpr int16_t MakeSeqSep(int16_t access, int16_t seq) noexcept
{
    return static_cast<int16_t>(access | (seq << kSndByteShift));
}

[[nodiscard]] constexpr bool ValidScoreIndex(int16_t access, int16_t seq) noexcept
{
    return access >= 0 && access < kMaxSeqAccess && seq >= 0 && seq < kMaxSeqPerSep;
}

[[nodiscard]] constexpr bool ValidVoiceIndex(int voice) noexcept
{
    return voice >= 0 && voice < NUM_VOICES;
}

[[nodiscard]] uint16_t PitchFromSemitones(int semitones, int step) noexcept
{
    int octave = semitones / kSemitonesPerOctave;
    int semitone = semitones % kSemitonesPerOctave;
    if (semitone < 0)
    {
        semitone += kSemitonesPerOctave;
        octave -= 1;
    }
    const int clamped_step = std::clamp(step, 0, kPitchStepsPerSemitone - 1);
    const size_t table_index =
        static_cast<size_t>(semitone) * static_cast<size_t>(kPitchStepsPerSemitone) +
        static_cast<size_t>(clamped_step);
    unsigned int pitch = kPitchTable[table_index];
    const int shift = octave - kReferenceOctave;
    if (shift > 0)
    {
        pitch = shift >= kMaxPitchShift ? kSpuMaxPitch : (pitch << shift);
    }
    else if (shift < 0)
    {
        pitch = -shift >= kMaxPitchShift ? 0U : (pitch >> -shift);
    }
    return static_cast<uint16_t>(pitch);
}

void WriteSpuWords(unsigned int base, std::span<const uint16_t> words)
{
    for (size_t i = 0; i < words.size(); ++i)
    {
        Psyz_SpuWrite(base + static_cast<unsigned int>(i * 2U), words[i]);
    }
}

[[nodiscard]] SeqStruct* Score(int16_t access, int16_t seq) noexcept
{
    return &_ss_score[access][seq];
}

[[nodiscard]] int ReadByte(SeqStruct* score) noexcept
{
    return *score->seq_ptr++;
}

void ApplyPan(uint8_t pan, unsigned int& left, unsigned int& right) noexcept
{
    if (pan < kMidiPanCenter)
    {
        right = right * pan / kMidiPanScale;
    }
    else
    {
        left = left * static_cast<unsigned int>(kMaxMidiValue - pan) / kMidiPanScale;
    }
}

void VoiceKeyOff(int voice)
{
    if (!ValidVoiceIndex(voice))
    {
        return;
    }
    s_voice_damper_deferred[static_cast<size_t>(voice)] = 0;
    if (_svm_voice[voice].vag_idx == kNoiseVagIndex)
    {
        vmNoiseOff(static_cast<char>(voice));
    }
    else
    {
        _svm_cur.voice = static_cast<short>(voice);
        _SsVmKeyOffNow(0);
    }
}

void ApplyLevels(int voice, int volume, int pan)
{
    if (!ValidVoiceIndex(voice))
    {
        return;
    }
    SpuVoice* v = &_svm_voice[voice];
    if (_SsVmVSetUp(v->vabId, v->prog) != 0)
    {
        return;
    }
    const int tone = v->fake_program * kMaxTonesPerProgram + v->tone;
    unsigned int scale =
        _svm_vh->mvol * static_cast<unsigned int>(volume) * kSpuMaxVolume / kVolumeNormDenom;
    scale = scale * _svm_pg[v->prog].mvol * _svm_tn[tone].vol / kVolumeNormDenom;
    unsigned int left = scale;
    unsigned int right = scale;
    if (v->seq_sep_no != kSelfSep)
    {
        const auto access =
            static_cast<int16_t>(static_cast<unsigned int>(v->seq_sep_no) & kSndByteMask);
        const auto seq = static_cast<int16_t>(v->seq_sep_no >> kSndByteShift);
        const SeqStruct* score = Score(access, seq);
        left = scale * score->voll / kMaxMidiValue;
        right = scale * score->volr / kMaxMidiValue;
    }
    ApplyPan(_svm_tn[tone].pan, left, right);
    ApplyPan(_svm_pg[v->prog].mpan, left, right);
    ApplyPan(static_cast<uint8_t>(pan), left, right);
    if (_svm_stereo_mono == 1)
    {
        const unsigned int mono = std::max(left, right);
        left = mono;
        right = mono;
    }
    _svm_sreg_buf[voice].volume.left = static_cast<int16_t>(left * left / kSpuMaxVolume);
    _svm_sreg_buf[voice].volume.right = static_cast<int16_t>(right * right / kSpuMaxVolume);
    _svm_sreg_dirty[voice] =
        static_cast<char>(static_cast<uint8_t>(_svm_sreg_dirty[voice]) | kSregDirtyVolumeMask);
}

[[nodiscard]] bool IsChannelVoice(int voice, int16_t sep, int channel) noexcept
{
    return _svm_voice[voice].seq_sep_no == sep && _svm_voice[voice].pad4[0] == channel;
}

void RefreshChannel(int16_t access, int16_t seq)
{
    const SeqStruct* score = Score(access, seq);
    const int channel = score->channel_idx;
    const int16_t sep = MakeSeqSep(access, seq);
    for (int i = 0; i < _SsVmMaxVoice; ++i)
    {
        if (IsChannelVoice(i, sep, channel))
        {
            ApplyLevels(i, _svm_voice[i].voll1 * score->vol[channel] / kMaxMidiValue,
                        score->panpot[channel]);
        }
    }
}

bool Rewind(SeqStruct* score) noexcept
{
    if (score->l_count != 0 && ++score->unk21 >= score->l_count)
    {
        return false;
    }
    score->seq_ptr = score->loop_pos;
    return true;
}

void Stop(int16_t access, int16_t seq)
{
    SeqStruct* score = Score(access, seq);
    score->play_mode = SSPLAY_PAUSE;
    score->flags &= ~SEQ_FLAG_1;
    score->unkAC = 0;
    _SsVmSeqKeyOff(MakeSeqSep(access, seq));
}

[[nodiscard]] constexpr int ControlSlot(int cc) noexcept
{
    for (const auto& entry : kControlSlots)
    {
        if (entry.cc == cc)
        {
            return entry.slot;
        }
    }
    return -1;
}

void SetTempoRate(SeqStruct* score) noexcept
{
    const unsigned int ticks = static_cast<unsigned int>(score->resolution * score->tempo);
    const unsigned int frame = kDefaultVblankRate * VBLANK_MINUS;
    if (ticks == 0U)
    {
        score->unk52 = 1;
        score->unk54 = 1;
        return;
    }
    const unsigned int scaled_ticks = ticks * kTempoScaleFactor;
    if (scaled_ticks < frame)
    {
        const auto rate = static_cast<s16>(kTempoScaleFactor * frame / ticks);
        score->unk52 = rate;
        score->unk54 = rate;
    }
    else
    {
        score->unk52 = -1;
        score->unk54 = static_cast<s16>(scaled_ticks / frame);
        if (frame / 2U < scaled_ticks % frame)
        {
            score->unk54++;
        }
    }
}

using NoteOnFn = void (*)(short, short, unsigned char, unsigned char);
using ByteEventFn = void (*)(short, short, unsigned char);
using PitchBendFn = void (*)(short, short);
using CcEntryFn = void (*)(short, short, short, VagAtr, short, unsigned char);

void RunEvent(int16_t access, int16_t seq)
{
    SeqStruct* score = Score(access, seq);
    int status = *score->seq_ptr;

    if ((status & kMidiStatusBit) != 0)
    {
        score->seq_ptr++;
        if (status != kMidiMeta)
        {
            score->running_status = static_cast<u8>(status);
        }
    }
    else
    {
        status = score->running_status;
    }
    if (status == kMidiMeta)
    {
        reinterpret_cast<ByteEventFn>(SsFCALL.metaevent)(access, seq,
                                                         static_cast<uint8_t>(ReadByte(score)));
        return;
    }
    score->channel_idx = static_cast<u8>(status & kMidiChannelMask);
    switch (status & kMidiStatusMask)
    {
    case kMidiNoteOff:
    {
        const int note = ReadByte(score);
        (void)ReadByte(score);
        reinterpret_cast<NoteOnFn>(SsFCALL.noteon)(access, seq, static_cast<uint8_t>(note), 0);
        break;
    }
    case kMidiNoteOn:
    {
        const int note = ReadByte(score);
        const int vel = ReadByte(score);
        reinterpret_cast<NoteOnFn>(SsFCALL.noteon)(access, seq, static_cast<uint8_t>(note),
                                                   static_cast<uint8_t>(vel));
        break;
    }
    case kMidiControl:
        reinterpret_cast<ByteEventFn>(SsFCALL.control[CC_NUMBER])(
            access, seq, static_cast<uint8_t>(ReadByte(score)));
        break;
    case kMidiProgram:
        reinterpret_cast<ByteEventFn>(SsFCALL.programchange)(access, seq,
                                                             static_cast<uint8_t>(ReadByte(score)));
        break;
    case kMidiPressure:
        (void)ReadByte(score);
        break;
    case kMidiBend:
        reinterpret_cast<PitchBendFn>(SsFCALL.pitchbend)(access, seq);
        break;
    default:
        score->seq_ptr += 2;
        break;
    }
}

void SetSeqVol(int16_t access, int16_t seq, int left, int right)
{
    _SsVmSetSeqVol(MakeSeqSep(access, seq), static_cast<u16>(left), static_cast<u16>(right), 1);
}

void SetDecrescendo(int16_t access, int16_t seq, short vol, long v_time)
{
    _SsSndSetVolData(access, seq, vol, static_cast<int>(v_time));
    SeqStruct* score = Score(access, seq);
    score->flags |= kSeqFlagDecrescendo;
    score->flags &= ~SEQ_FLAG_10;
}

void StartRamp(short start, short end, short time, short& current, short& target, short& step,
               short& period, short& count, short& active) noexcept
{
    const int divisor = time > 0 ? time : 1;
    const int delta = (end - start) / divisor;
    current = start;
    target = end;
    step = static_cast<short>(delta != 0 ? delta : (end > start ? 1 : -1));
    period = 0;
    count = 0;
    active = 1;
}

} // namespace

// NOLINTBEGIN(readability-identifier-naming, bugprone-reserved-identifier)
extern "C"
{
    unsigned short note2pitch(void)
    {
        const int semitones =
            static_cast<short>(_svm_cur.note + (kMidiMiddleC - _svm_cur.tone_center));
        const int step = _svm_cur.tone_shift / kPitchShiftDivisor;
        return PitchFromSemitones(semitones, step);
    }

    unsigned short note2pitch2(unsigned short note, unsigned short fine)
    {
        const int tone = _svm_cur.tone + (_svm_cur.fake_program * kMaxTonesPerProgram);
        int step = (fine + _svm_tn[tone].shift) / kPitchShiftDivisor;
        int octave_base = 0;
        if (step >= kPitchStepsPerSemitone)
        {
            octave_base = 1;
            step -= kPitchStepsPerSemitone;
        }
        const int semitones =
            static_cast<short>(octave_base + (note + kMidiMiddleC - _svm_tn[tone].center));
        return PitchFromSemitones(semitones, step);
    }

    void _SsInit(void)
    {
        _svm_sreg = reinterpret_cast<SPU_RXX*>(_spu_RXX);
        Psyz_SpuBindExternalRegs(reinterpret_cast<unsigned short*>(_spu_RXX));
        Psx_SpuSetMusicVoiceMask(0);
        for (int i = 0; i < NUM_VOICES; ++i)
        {
            WriteSpuWords(static_cast<unsigned int>(i) * kSpuVoiceStrideBytes, kDefaultVoiceRegs);
        }
        WriteSpuWords(kSpuCommonBaseOffset, kDefaultStateRegs);
        std::memset(_ss_spu_vm_rec, 0, sizeof(_ss_spu_vm_rec));
        _SsVmInit(NUM_VOICES);
        CoreMemorySet(_SsMarkCallback, 0, sizeof(_SsMarkCallback));
        s_nrpn.fill({});
        s_damper_mask.fill({});
        s_voice_damper_deferred.fill(0);
        _svm_envx_ptr = 0;
        _autovol = nullptr;
        _autopan = nullptr;
        _spu_isCalled = 0;
        _svm_auto_kof_mode = 0;
        VBLANK_MINUS = kDefaultVblankRate;
        _snd_openflag = 0;
        _snd_ev_flag = 0;
    }

    void _SsNoteOn(short access, short seq, unsigned char note, unsigned char vel)
    {
        SeqStruct* score = Score(access, seq);
        const short sep = MakeSeqSep(access, seq);
        const int channel = score->channel_idx;
        const int prog = score->programs[channel];

        if (vel == 0)
        {
            const bool damper_on =
                ValidScoreIndex(access, seq) &&
                ((s_damper_mask[static_cast<size_t>(access)][static_cast<size_t>(seq)] &
                  static_cast<uint16_t>(1U << channel)) != 0U);
            for (int i = 0; i < _SsVmMaxVoice; ++i)
            {
                const SpuVoice* v = &_svm_voice[i];
                if (v->note != note || v->prog != prog || v->seq_sep_no != sep ||
                    v->vabId != score->vab_id || v->pad4[0] != channel)
                {
                    continue;
                }
                if (damper_on)
                {
                    s_voice_damper_deferred[static_cast<size_t>(i)] = 1;
                }
                else
                {
                    VoiceKeyOff(i);
                }
            }
            return;
        }
        if (_SsVmVSetUp(score->vab_id, static_cast<short>(prog)) != 0)
        {
            return;
        }
        for (int tone = 0; tone < _svm_pg[prog].tones; ++tone)
        {
            const int tn = _svm_cur.fake_program * kMaxTonesPerProgram + tone;
            if (note < _svm_tn[tn].min || note > _svm_tn[tn].max || _svm_tn[tn].vag == 0)
            {
                continue;
            }
            _svm_cur.seq_sep_no = sep;
            _svm_cur.note = static_cast<char>(note);
            _svm_cur.fine = 0;
            _svm_cur.tone = static_cast<char>(tone);
            _svm_cur.pan = static_cast<char>(score->panpot[channel]);
            _svm_cur.volume = static_cast<char>(vel * score->vol[channel] / kMaxMidiValue);
            _svm_cur.mvol = static_cast<char>(_svm_pg[prog].mvol);
            _svm_cur.mpan = static_cast<char>(_svm_pg[prog].mpan);
            _svm_cur.prog_tones = static_cast<char>(_svm_pg[prog].tones);
            _svm_cur.tone_prior = static_cast<char>(_svm_tn[tn].prior);
            _svm_cur.tone_vag_idx = _svm_tn[tn].vag;
            _svm_cur.tone_vol = static_cast<char>(_svm_tn[tn].vol);
            _svm_cur.tone_pan = static_cast<char>(_svm_tn[tn].pan);
            _svm_cur.tone_center = static_cast<char>(_svm_tn[tn].center);
            _svm_cur.tone_shift = _svm_tn[tn].shift;
            _svm_cur.tone_mode = _svm_tn[tn].mode;
            _svm_cur.tone_min = static_cast<char>(_svm_tn[tn].min);
            _svm_cur.tone_max = static_cast<char>(_svm_tn[tn].max);
            const int voice = static_cast<int>(static_cast<unsigned char>(_SsVmAlloc(0)));
            if (voice >= _SsVmMaxVoice || !ValidVoiceIndex(voice))
            {
                continue;
            }
            _svm_cur.voice = static_cast<short>(voice);
            _svm_voice[voice].seq_sep_no = sep;
            _svm_voice[voice].vabId = score->vab_id;
            _svm_voice[voice].fake_program =
                static_cast<s16>(static_cast<unsigned char>(_svm_cur.fake_program));
            _svm_voice[voice].prog = static_cast<s16>(prog);
            _svm_voice[voice].vag_idx = _svm_cur.tone_vag_idx;
            _svm_voice[voice].tone = static_cast<s16>(tone);
            _svm_voice[voice].note = note;
            _svm_voice[voice].voll1 = vel;
            _svm_voice[voice].pan = static_cast<char>(score->panpot[channel]);
            _svm_voice[voice].pad4[0] = static_cast<u8>(channel);
            _svm_voice[voice].unk1b = kDefaultVoiceFlags;
            s_voice_damper_deferred[static_cast<size_t>(voice)] = 0;
            _SsVmDoAllocate();
            Psx_SpuMarkNextKeyOnMusic(voice);
            if (_svm_cur.tone_vag_idx == kNoiseVagIndex)
            {
                vmNoiseOn(static_cast<char>(voice));
            }
            else
            {
                _SsVmKeyOnNow(1, note2pitch2(note, 0));
            }
        }
    }

    void _SsSetProgramChange(short access, short seq, unsigned char prog)
    {
        SeqStruct* score = Score(access, seq);
        score->programs[score->channel_idx] = prog;
    }

    void _SsSetPitchBend(short access, short seq)
    {
        SeqStruct* score = Score(access, seq);
        const int lsb = ReadByte(score);
        const int bend = ((ReadByte(score) << 7) | lsb) - kBendCenter;
        const int channel = score->channel_idx;
        const short sep = MakeSeqSep(access, seq);

        for (int i = 0; i < _SsVmMaxVoice; ++i)
        {
            if (!IsChannelVoice(i, sep, channel) ||
                _SsVmVSetUp(_svm_voice[i].vabId, _svm_voice[i].prog) != 0)
            {
                continue;
            }
            _svm_cur.tone = static_cast<char>(_svm_voice[i].tone);
            const int tn = _svm_cur.fake_program * kMaxTonesPerProgram + _svm_cur.tone;
            const int range = bend >= 0 ? _svm_tn[tn].pbmax : _svm_tn[tn].pbmin;
            int total = _svm_voice[i].note * kBendFinePerSemitone +
                        bend * range * kBendFinePerSemitone / kBendCenter;
            if (total < 0)
            {
                total = 0;
            }
            _svm_sreg_buf[i].pitch =
                note2pitch2(static_cast<unsigned short>(total / kBendFinePerSemitone),
                            static_cast<unsigned short>(total % kBendFinePerSemitone));
            _svm_sreg_dirty[i] =
                static_cast<char>(static_cast<uint8_t>(_svm_sreg_dirty[i]) | kSregDirtyPitchMask);
        }
    }

    void _SsSetControlChange(short access, short seq, unsigned char cc)
    {
        const int slot = ControlSlot(cc);
        const auto value = static_cast<uint8_t>(ReadByte(Score(access, seq)));
        if (slot >= 0 && SsFCALL.control[slot] != nullptr)
        {
            reinterpret_cast<ByteEventFn>(SsFCALL.control[slot])(access, seq, value);
        }
    }

    void _SsContMainVol(short access, short seq, unsigned char value)
    {
        SeqStruct* score = Score(access, seq);
        score->vol[score->channel_idx] = value;
        RefreshChannel(access, seq);
    }

    void _SsContPanpot(short access, short seq, unsigned char value)
    {
        SeqStruct* score = Score(access, seq);
        const int channel = score->channel_idx;
        const short sep = MakeSeqSep(access, seq);

        score->panpot[channel] = value;
        for (int i = 0; i < _SsVmMaxVoice; ++i)
        {
            if (IsChannelVoice(i, sep, channel))
            {
                _svm_voice[i].pan = static_cast<char>(value);
            }
        }
        RefreshChannel(access, seq);
    }

    void _SsContNrpn1(short access, short seq, unsigned char value)
    {
        if (ValidScoreIndex(access, seq))
        {
            SeqNrpnState& st = s_nrpn[static_cast<size_t>(access)][static_cast<size_t>(seq)];
            st.lsb = value;
            st.has_lsb = true;
            st.has_msb = false;
        }
    }

    void _SsContNrpn2(short access, short seq, unsigned char value)
    {
        SeqStruct* score = Score(access, seq);
        SeqNrpnState* st = ValidScoreIndex(access, seq)
                               ? &s_nrpn[static_cast<size_t>(access)][static_cast<size_t>(seq)]
                               : nullptr;

        if (st != nullptr)
        {
            st->msb = value;
            st->has_msb = true;
            st->has_lsb = false;
        }
        if (value == kNrpnLoopStart)
        {
            score->loop_pos = score->seq_ptr;
            score->unk21 = 0;
            if (st != nullptr)
            {
                st->has_loop_count = false;
            }
        }
        else if (value == kNrpnLoopEnd)
        {
            if (st != nullptr && st->has_loop_count)
            {
                const uint8_t count = st->loop_count;
                if (count == 0U)
                {
                    return;
                }
                if (count < kInfiniteLoopMarker && --st->loop_count == 0U)
                {
                    return;
                }
                score->seq_ptr = score->loop_pos;
            }
            else
            {
                (void)Rewind(score);
            }
        }
    }

    void _SsContDamper(short access, short seq, unsigned char value)
    {
        const SeqStruct* score = Score(access, seq);
        const int channel = score->channel_idx;
        const short sep = MakeSeqSep(access, seq);

        if (!ValidScoreIndex(access, seq))
        {
            return;
        }
        uint16_t& mask = s_damper_mask[static_cast<size_t>(access)][static_cast<size_t>(seq)];
        if (value >= kMidiDamperThreshold)
        {
            mask |= static_cast<uint16_t>(1U << channel);
            _svm_damper = kDamperActiveValue;
            return;
        }
        mask &= static_cast<uint16_t>(~(1U << channel));
        _svm_damper = 0;
        for (int i = 0; i < _SsVmMaxVoice; ++i)
        {
            if (ValidVoiceIndex(i) && s_voice_damper_deferred[static_cast<size_t>(i)] != 0U &&
                IsChannelVoice(i, sep, channel))
            {
                VoiceKeyOff(i);
            }
        }
    }

    void _SsContDataEntry(short access, short seq, unsigned char value)
    {
        SeqStruct* score = Score(access, seq);
        if (!ValidScoreIndex(access, seq))
        {
            return;
        }
        SeqNrpnState& st = s_nrpn[static_cast<size_t>(access)][static_cast<size_t>(seq)];
        if (st.has_msb)
        {
            if (st.msb == kNrpnLoopStart)
            {
                st.loop_count = value;
                st.has_loop_count = true;
                score->unk21 = 0;
            }
            else if (st.msb == kNrpnMarkCallback)
            {
                if (_SsMarkCallback[access][seq] != nullptr)
                {
                    _SsMarkCallback[access][seq](access, seq, static_cast<short>(value));
                }
            }
            st.has_msb = false;
            return;
        }
        if (st.has_lsb)
        {
            if (st.lsb < NUM_DE && SsFCALL.ccentry[st.lsb] != nullptr)
            {
                const int prog = score->programs[score->channel_idx];
                if (_SsVmVSetUp(score->vab_id, static_cast<short>(prog)) == 0)
                {
                    const VagAtr attr = _svm_tn[_svm_cur.fake_program * kMaxTonesPerProgram];
                    reinterpret_cast<CcEntryFn>(SsFCALL.ccentry[st.lsb])(
                        score->vab_id, static_cast<short>(prog), 0, attr, 0, value);
                }
            }
            st.has_lsb = false;
        }
    }

    void _SsContRpn1(short access, short seq, unsigned char value)
    {
        (void)access;
        (void)seq;
        (void)value;
    }

    void _SsContRpn2(short access, short seq, unsigned char value)
    {
        (void)access;
        (void)seq;
        (void)value;
    }

    void _SsGetMetaEvent(short access, short seq, unsigned char type)
    {
        SeqStruct* score = Score(access, seq);
        const int length = ReadByte(score);

        if (type == kMetaEnd)
        {
            if (!Rewind(score))
            {
                Stop(access, seq);
            }
        }
        else if (type == kMetaTempo && length == kMetaTempoLength)
        {
            const int usec =
                (score->seq_ptr[0] << 16) | (score->seq_ptr[1] << 8) | score->seq_ptr[2];
            if (usec != 0)
            {
                score->tempo = kMicrosPerMinute / usec;
                SetTempoRate(score);
            }
            score->seq_ptr += length;
        }
        else
        {
            score->seq_ptr += length;
        }
    }

    void _SsSeqPlay(short access, short seq)
    {
        SeqStruct* score = Score(access, seq);
        if (score->play_mode != SSPLAY_PLAY)
        {
            return;
        }
        if (score->unkAC == 0)
        {
            score->unkAC = 1;
            score->tempo = static_cast<s32>(score->unk94);
            score->delta_value = score->unk84;
        }
        if (score->delta_value > score->unk54)
        {
            if (score->unk52 > 0)
            {
                score->unk52--;
            }
            else if (score->unk52 == 0)
            {
                score->unk52 = score->unk54;
                score->delta_value--;
            }
            else
            {
                score->delta_value -= score->unk54;
            }
            return;
        }
        int span = score->delta_value;
        do
        {
            do
            {
                RunEvent(access, seq);
                if (score->play_mode != SSPLAY_PLAY)
                {
                    return;
                }
                score->delta_value = _SsReadDeltaValue(access, seq);
            } while (score->delta_value == 0);
            span += score->delta_value;
        } while (span < score->unk54);
        score->delta_value = span - score->unk54;
    }

    void _SsSndTempo(short access, short seq)
    {
        SeqStruct* score = Score(access, seq);
        if (score->unkA4 > 0 && score->unkA8 > 0)
        {
            const int remaining = static_cast<int>(score->unkA4);
            const int diff = score->unkA8 - score->tempo;
            int step = diff / remaining;
            if (step == 0 && diff != 0)
            {
                step = diff > 0 ? 1 : -1;
            }
            score->tempo += step;
            if (score->tempo < 1)
            {
                score->tempo = 1;
            }
            SetTempoRate(score);
            score->unkA4--;
            if (score->unkA4 == 0 || score->tempo == score->unkA8)
            {
                score->tempo = score->unkA8;
                SetTempoRate(score);
                score->unkA4 = 0;
                score->flags &= ~(kSeqFlagAccel | kSeqFlagRitard);
            }
            return;
        }
        score->flags &= ~(kSeqFlagAccel | kSeqFlagRitard);
    }

    void SsSetMarkCallback(short access, short seq, SsMarkCallbackProc proc)
    {
        _SsMarkCallback[access][seq] = reinterpret_cast<SndSsMarkCallbackProc>(proc);
    }

    void _SsVmGetSeqVol(short sep, short* voll, short* volr)
    {
        const auto access = static_cast<int16_t>(static_cast<unsigned int>(sep) & kSndByteMask);
        const auto seq =
            static_cast<int16_t>(static_cast<unsigned int>(sep >> kSndByteShift) & kSndByteMask);
        const SeqStruct* score = Score(access, seq);
        *voll = static_cast<short>(score->voll);
        *volr = static_cast<short>(score->volr);
    }

    short _SsVmSetSeqVol(short seq_sep_no, u16 voll, u16 volr, short arg3)
    {
        const auto access =
            static_cast<int16_t>(static_cast<unsigned int>(seq_sep_no) & kSndByteMask);
        const auto seq = static_cast<int16_t>(
            static_cast<unsigned int>(seq_sep_no >> kSndByteShift) & kSndByteMask);
        SeqStruct* score = Score(access, seq);

        _svm_cur.seq_sep_no = seq_sep_no;
        if (voll == 0U)
        {
            voll = 1U;
        }
        if (volr == 0U)
        {
            volr = 1U;
        }
        score->voll = std::min<u16>(voll, kMaxMidiValue);
        score->volr = std::min<u16>(volr, kMaxMidiValue);
        if (arg3 == 1)
        {
            for (int i = 0; i < _SsVmMaxVoice; ++i)
            {
                if (static_cast<u16>(_svm_voice[i].seq_sep_no) == static_cast<u16>(seq_sep_no))
                {
                    int channel = _svm_voice[i].pad4[0];
                    if (channel < 0 || channel >= kMaxMidiChannels)
                    {
                        channel = score->channel_idx;
                    }
                    ApplyLevels(i, _svm_voice[i].voll1 * score->vol[channel] / kMaxMidiValue,
                                score->panpot[channel]);
                }
            }
        }
        return _svm_cur.seq_sep_no;
    }

    void _SsVmSeqKeyOff(s16 seq_sep_num)
    {
        for (int i = 0; i < _SsVmMaxVoice; ++i)
        {
            if (_svm_voice[i].seq_sep_no == seq_sep_num)
            {
                _svm_cur.voice = static_cast<short>(i);
                _SsVmKeyOffNow(0);
            }
        }
    }

    void _SsSndDecrescendo(short access, short seq)
    {
        SeqStruct* score = Score(access, seq);
        const short sep = MakeSeqSep(access, seq);
        const int rate = score->unk4C;

        score->v_time_r--;
        if (rate > 0)
        {
            if (score->v_time_r % rate == 0)
            {
                score->vol_r--;
                if (score->vol_r <= 0)
                {
                    score->flags &= ~kSeqFlagDecrescendo;
                }
                else
                {
                    short voll_raw = 0;
                    short volr_raw = 0;
                    _SsVmGetSeqVol(sep, &voll_raw, &volr_raw);
                    const auto voll = static_cast<u16>(voll_raw);
                    const auto volr = static_cast<u16>(volr_raw);
                    if (voll - score->vol_r <= 0 || volr - score->vol_r <= 0 || voll == 1U)
                    {
                        SetSeqVol(access, seq, 1, 1);
                    }
                    else
                    {
                        SetSeqVol(access, seq, voll - 1, volr - 1);
                    }
                }
            }
        }
        else
        {
            score->vol_r = static_cast<short>(score->vol_r + rate);
            if (score->vol_r <= 0)
            {
                score->flags &= ~kSeqFlagDecrescendo;
            }
            else
            {
                short voll_raw = 0;
                short volr_raw = 0;
                _SsVmGetSeqVol(sep, &voll_raw, &volr_raw);
                const auto voll = static_cast<u16>(voll_raw);
                const auto volr = static_cast<u16>(volr_raw);
                if (static_cast<unsigned int>(score->vol_l) <
                    static_cast<unsigned int>((score->v_time_l - score->v_time_r) * -rate))
                {
                    SetSeqVol(access, seq, 1, 1);
                }
                else if (-rate < voll)
                {
                    SetSeqVol(access, seq, voll + rate, volr + rate);
                }
                else
                {
                    score->flags &= ~kSeqFlagDecrescendo;
                }
            }
        }
        if (score->v_time_r == 0 || score->vol_r == 0)
        {
            score->flags &= ~kSeqFlagDecrescendo;
        }
        _SsVmGetSeqVol(sep, &score->unk5C, &score->unk5E);
    }

    void SsSeqSetDecrescendo(short access, short vol, long v_time)
    {
        SetDecrescendo(access, 0, vol, v_time);
    }

    void SsSepSetDecrescendo(short access, short seq, short vol, long v_time)
    {
        SetDecrescendo(access, seq, vol, v_time);
    }

    void vmNoiseOn(char voice)
    {
        const auto idx = static_cast<int>(static_cast<unsigned char>(voice));
        if (!ValidVoiceIndex(idx))
        {
            return;
        }
        _svm_voice[idx].unk1b = kNoiseVoiceFlags;
        SpuSetNoiseVoice(1, 1U << idx);
        _SsVmKeyOnNow(1, note2pitch2(static_cast<unsigned short>(_svm_cur.note),
                                     static_cast<unsigned short>(_svm_cur.fine)));
    }

    void SeAutoPan(short voice, short start, short end, short time)
    {
        if (!ValidVoiceIndex(voice))
        {
            return;
        }
        SpuVoice* v = &_svm_voice[voice];
        StartRamp(start, end, time, v->start_pan, v->end_pan, v->unk2a, v->unk2c, v->unk2e,
                  v->auto_pan);
    }

    void SeAutoVol(short voice, short start, short end, short time)
    {
        if (!ValidVoiceIndex(voice))
        {
            return;
        }
        SpuVoice* v = &_svm_voice[voice];
        StartRamp(start, end, time, v->start_vol, v->end_vol, v->unk1e, v->unk20, v->unk22,
                  v->auto_vol);
    }

    void SetAutoVol(short voice)
    {
        if (!ValidVoiceIndex(voice))
        {
            return;
        }
        SpuVoice* v = &_svm_voice[voice];
        if (v->unk22-- > 0)
        {
            return;
        }
        v->start_vol = static_cast<s16>(v->start_vol + v->unk1e);
        if ((v->unk1e > 0 && v->start_vol >= v->end_vol) ||
            (v->unk1e < 0 && v->start_vol <= v->end_vol))
        {
            v->start_vol = v->end_vol;
            v->auto_vol = 0;
        }
        v->unk22 = v->unk20;
        ApplyLevels(voice, v->start_vol, v->pan);
    }

    void _SsSndStop(short sep_access_num, short seq_num)
    {
        SeqStruct* score = Score(sep_access_num, seq_num);
        const short sep = MakeSeqSep(sep_access_num, seq_num);

        score->flags &= ~(SEQ_FLAG_1 | SEQ_FLAG_2 | SEQ_FLAG_8 | SEQ_FLAG_400);
        score->flags |= SEQ_FLAG_4;
        if (ValidScoreIndex(sep_access_num, seq_num))
        {
            s_damper_mask[static_cast<size_t>(sep_access_num)][static_cast<size_t>(seq_num)] = 0;
            SeqNrpnState& st =
                s_nrpn[static_cast<size_t>(sep_access_num)][static_cast<size_t>(seq_num)];
            st.has_msb = false;
            st.has_lsb = false;
        }
        for (int i = 0; i < NUM_VOICES; ++i)
        {
            if (_svm_voice[i].seq_sep_no == sep)
            {
                s_voice_damper_deferred[static_cast<size_t>(i)] = 0;
            }
        }
        _SsVmSeqKeyOff(sep);
        score->play_mode = SSPLAY_PAUSE;
        score->unk88 = 0;
        score->unk1C = 0;
        score->unk18 = 0;
        score->unk19 = 0;
        score->unk1E = 0;
        score->fn_idx = 0;
        score->unk1B = 0;
        score->unk1F = 0;
        score->channel_idx = 0;
        score->unk21 = 0;
        score->unk1D = 0;
        score->unk15 = 0;
        score->running_status = 0;
        score->delta_value = score->unk84;
        score->unk94 = static_cast<u32>(score->tempo);
        score->unk54 = score->unk56;
        score->seq_ptr = score->read_pos;
        score->next_sep_pos = score->read_pos;
        for (int i = 0; i < kMaxMidiChannels; ++i)
        {
            score->programs[i] = static_cast<u8>(i);
            score->panpot[i] = kMidiPanCenter;
            score->vol[i] = kMaxMidiValue;
        }
        score->unk5C = kMaxMidiValue;
        score->unk5E = kMaxMidiValue;
    }

    void SsSeqStop(short seq_access_num)
    {
        _SsSndStop(seq_access_num, 0);
    }

    void SsSepStop(short sep_access_num, short seq_num)
    {
        _SsSndStop(sep_access_num, seq_num);
    }

} // extern "C"
// NOLINTEND(readability-identifier-naming, bugprone-reserved-identifier)
