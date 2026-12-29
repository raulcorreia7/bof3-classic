#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

union SDL_Event;

namespace host
{

class GamepadPool;

[[nodiscard]] std::uint16_t TouchPointToPadBit(float norm_x, float norm_y) noexcept;
[[nodiscard]] std::uint16_t MapAnalogStickToDpad(std::int16_t lx, std::int16_t ly) noexcept;

class PadInput
{
public:
    static constexpr std::size_t kMaxTouchFingers = 8U;

    PadInput();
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

    std::unique_ptr<GamepadPool> m_pads;
    std::array<TouchFinger, kMaxTouchFingers> m_fingers{};
    std::size_t m_finger_count = 0U;
};

}
