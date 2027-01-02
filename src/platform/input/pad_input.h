#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

union SDL_Event;

namespace host
{

class GamepadPool;

enum class Keymap : std::uint8_t
{
    Modern,
    Classic
};

struct PadSettings
{
    Keymap keymap = Keymap::Modern;
    bool confirm_cancel_swap = false;
};

[[nodiscard]] std::uint16_t MapKeyboard(std::span<const bool> keys, Keymap keymap) noexcept;

[[nodiscard]] std::uint16_t TouchPointToPadBit(float norm_x, float norm_y) noexcept;
[[nodiscard]] std::uint16_t MapAnalogStickToDpad(std::int16_t lx, std::int16_t ly) noexcept;

class PadInput
{
public:
    static constexpr std::size_t kMaxTouchFingers = 8U;

    explicit PadInput(PadSettings settings = {});
    ~PadInput();

    PadInput(const PadInput&) = delete;
    PadInput& operator=(const PadInput&) = delete;

    void OnEvent(const SDL_Event& event);
    [[nodiscard]] std::uint16_t PollPort1();

private:
    struct TouchFinger
    {
        std::uint64_t id = 0U;
        float x = 0.0F;
        float y = 0.0F;
    };

    void UpdateFinger(std::uint64_t id, float x, float y) noexcept;
    void ReleaseFinger(std::uint64_t id) noexcept;
    [[nodiscard]] std::uint16_t PollTouch() const noexcept;

    PadSettings m_settings;
    std::unique_ptr<GamepadPool> m_pads;
    std::array<TouchFinger, kMaxTouchFingers> m_fingers{};
    std::size_t m_finger_count = 0U;
};

}
