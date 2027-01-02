#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace psx
{

inline constexpr int xa_unity_volume = 128;

struct XaVolume
{
    int left_to_left = xa_unity_volume;
    int left_to_right = 0;
    int right_to_right = xa_unity_volume;
    int right_to_left = 0;
};

struct XaCoding
{
    bool eight_bit = false;
    bool half_rate = false;
};

class XaDecoder
{
public:
    static constexpr std::size_t ring_capacity = 32768U;
    static constexpr std::size_t half_band_taps = 14U;
    static constexpr std::size_t poly_taps = 12U;

    void Reset();
    void FlushStream();
    void DecodeSector(const std::uint8_t* raw_sector);
    void SetVolume(const XaVolume& volume);
    void SetMute(bool mute);
    std::size_t PullSamples(std::int16_t* out, std::size_t num_frames);

private:
    struct History
    {
        int newer = 0;
        int older = 0;
    };

    using Frame = std::array<std::int16_t, 2>;

    void PushFrame37k(Frame frame);
    [[nodiscard]] Frame PopFrame37k();
    [[nodiscard]] Frame FilterHalfBandOdd() const;
    void PushFrame(Frame frame, bool half_rate);
    void DecodeStereo(const std::uint8_t* user, XaCoding coding);
    void DecodeMono(const std::uint8_t* user, XaCoding coding);
    [[nodiscard]] bool AdvancePolyWindow();
    [[nodiscard]] Frame ApplyPolyphase() const;
    [[nodiscard]] Frame MixSample(Frame sample);
    void StepVolumeRamp();

    std::array<Frame, ring_capacity> ring_{};
    std::size_t ring_read_ = 0U;
    std::size_t ring_count_ = 0U;
    std::array<History, 2> history_{};
    std::array<Frame, half_band_taps * 2U> half_window_{};
    std::size_t half_pos_ = 0U;
    std::array<Frame, poly_taps * 2U> poly_window_{};
    std::size_t poly_pos_ = 0U;
    std::size_t poly_phase_ = 0U;
    bool poly_primed_ = false;

    XaVolume target_vol_{};
    std::array<float, 4> cur_vol_ = {
        static_cast<float>(xa_unity_volume),
        0.0F,
        static_cast<float>(xa_unity_volume),
        0.0F,
    };
    std::array<int, 4> cur_vol_i_ = {
        xa_unity_volume,
        0,
        xa_unity_volume,
        0,
    };
    std::array<float, 4> vol_step_{};
    std::size_t vol_ramp_rem_ = 0U;
    bool muted_ = false;

    Frame last_out_{};
    Frame decay_anchor_{};
    std::size_t decay_rem_ = 0U;
    bool had_audio_ = false;
};

void XaReset();
void XaPlay(const std::uint8_t* raw_sector);
void XaSetVolume(const XaVolume& volume);
std::size_t XaPullSamples(std::int16_t* out, std::size_t num_frames);

}
