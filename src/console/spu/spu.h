#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace psx
{

inline constexpr std::size_t spu_ram_size = 512U * 1024U;
inline constexpr std::size_t spu_num_voices = 24U;
inline constexpr std::uint32_t spu_sample_rate = 44100U;
inline constexpr std::size_t spu_reg_halfwords = 0x100U;
inline constexpr std::size_t spu_reg_bytes = spu_reg_halfwords * sizeof(std::uint16_t);

using SpuCdPullFn = std::size_t (*)(std::int16_t* out, std::size_t frames);

enum class AdsrPhase : std::uint8_t
{
    Attack = 0,
    Decay = 1,
    Sustain = 2,
    Release = 3,
    Off = 4,
};

struct VolumeSweep
{
    std::int16_t current = 0;
    std::int64_t wait = 0;
};

struct alignas(64) SpuVoice
{
    std::uint32_t cur_addr = 0U;
    std::uint32_t repeat_addr = 0U;
    std::uint32_t counter = 0U;
    std::int32_t env_level = 0;
    std::int64_t env_wait = 0;
    VolumeSweep vol_l{};
    VolumeSweep vol_r{};
    std::int16_t adpcm_prev1 = 0;
    std::int16_t adpcm_prev2 = 0;
    std::uint8_t block_flags = 0U;
    AdsrPhase env_phase = AdsrPhase::Off;
    bool loop_addr_written = false;
    bool ended = false;
};

struct SpuReverbState
{
    std::uint32_t cursor = 0U;
    std::array<std::array<std::array<std::int16_t, 64>, 2>, 2> input_half{};
    std::array<std::array<std::int16_t, 64>, 2> output_ring{};
    std::array<std::uint32_t, 2> output_ticks{};
};

class Spu
{
public:
    Spu() = default;

    void Init();
    void Reset(bool hot);
    void BindExternalRegs(std::uint16_t* regs);

    void WriteReg(std::uint32_t reg_offset, std::uint16_t value);
    [[nodiscard]] std::uint16_t ReadReg(std::uint32_t reg_offset) const;

    void SetTransferAddr(std::uint32_t addr);
    void FifoWrite(std::uint16_t word);
    void MemRead(std::uint32_t offset, void* dst, std::uint32_t size) const;
    void MemWrite(std::uint32_t offset, const void* src, std::uint32_t size);

    void PullSamples(std::int16_t* out, int frames, SpuCdPullFn cd_pull);

    [[nodiscard]] std::uint8_t* Ram() { return ram_.data(); }

    [[nodiscard]] const std::uint8_t* Ram() const { return ram_.data(); }

private:
    void SetRegRaw(std::size_t index, std::uint16_t value);
    void SyncExternalRegs() const;
    void WriteVoiceReg(std::size_t voice, std::size_t field, std::size_t idx, std::uint16_t value);
    void WriteControlReg(std::size_t idx, std::uint16_t value);
    void KeyOnVoice(std::size_t voice);
    void KeyOffVoice(std::size_t voice);
    void DecodeBlock(std::size_t voice);
    void NextBlock(std::size_t voice);
    void StepEnvelopeSlow(std::size_t voice);
    void AdvanceNoiseSilent(int block);
    [[nodiscard]] std::int16_t StepNoise();
    [[nodiscard]] std::uint32_t ReverbBase() const;
    struct ReverbBlockParams;
    [[nodiscard]] std::int16_t ReverbNetwork(int ch, std::int32_t input,
                                             const ReverbBlockParams& rp);
    [[nodiscard]] std::int32_t ReverbDownsample(int ch, std::uint32_t centre) const;
    [[nodiscard]] std::int32_t ReverbUpsample(int ch, bool on_output_frame) const;
    [[nodiscard]] std::pair<std::int32_t, std::int32_t>
    ReverbTick(std::int32_t in_left, std::int32_t in_right, const ReverbBlockParams& rp);
    void RenderBlock(std::int16_t* out, int block, SpuCdPullFn cd_pull);
    struct BlockBuffers;
    struct VoiceBlockCtx;
    struct VoiceBlockParams;
    struct ComplexVoiceParams;
    template <bool ReverbSend>
    void RenderSimpleVoiceChunk(std::size_t voice, int start, int count, const VoiceBlockCtx& ctx,
                                std::int32_t vl_cur, std::int32_t vr_cur, std::uint32_t step);
    [[nodiscard]] bool AdvanceToReadyBlock(std::size_t voice);
    [[nodiscard]] std::int64_t StationarySustainCycles(std::size_t voice) const noexcept;
    [[nodiscard]] bool StepSimpleVoiceEnvelope(std::size_t voice, std::int64_t& stuck_cycles,
                                               int& stuck_samples, int run);
    void RenderSimpleVoiceBlock(std::size_t voice, int block, const VoiceBlockCtx& ctx,
                                const VoiceBlockParams& p);
    void PrepareNoiseBlock(int block, std::uint32_t noise_mask, BlockBuffers& bufs);
    void MixComplexVoiceSample(std::size_t voice, std::size_t idx, ComplexVoiceParams cp,
                               BlockBuffers& bufs);
    void RenderComplexVoiceBlock(std::size_t voice, int block, ComplexVoiceParams cp,
                                 BlockBuffers& bufs);
    void RenderActiveVoices(int block, BlockBuffers& bufs);
    void MixBlockOutput(std::int16_t* out, int block, const BlockBuffers& bufs);

    alignas(64) std::array<std::uint8_t, spu_ram_size> ram_{};
    alignas(64) std::array<SpuVoice, spu_num_voices> voices_{};
    alignas(64) std::array<std::array<std::int16_t, 32>, spu_num_voices> voice_window_{};
    std::array<std::uint16_t, spu_reg_halfwords> regs_{};
    std::uint16_t* external_regs_ = nullptr;
    std::uint32_t active_mask_ = 0U;
    std::uint32_t transfer_addr_ = 0U;
    std::uint32_t ticks_ = 0U;
    std::uint16_t capture_pos_ = 0U;
    std::int16_t noise_level_ = 1;
    std::int32_t noise_timer_ = 0;
    VolumeSweep main_vol_l_{};
    VolumeSweep main_vol_r_{};
    SpuReverbState reverb_{};
    bool initialized_ = false;
};

Spu& GlobalSpu();

}
