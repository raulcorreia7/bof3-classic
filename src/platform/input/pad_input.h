#pragma once

#include "platform/window/host_events.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace host
{

class GamepadPool;

[[nodiscard]] std::uint16_t TouchPointToPadBit(float x, float y) noexcept;

class IPadInput
{
public:
    virtual ~IPadInput() = default;

    [[nodiscard]] virtual std::uint16_t PollPort1() const = 0;
};

class DefaultPadHost final : public IPadInput, public IEventListener
{
public:
    static constexpr std::size_t kMaxTouchFingers = 8U;

    DefaultPadHost();
    ~DefaultPadHost() override;

    DefaultPadHost(const DefaultPadHost&) = delete;
    DefaultPadHost& operator=(const DefaultPadHost&) = delete;

    void OnEvent(const SDL_Event& event) override;
    [[nodiscard]] std::uint16_t PollPort1() const override;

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
    mutable std::vector<std::uint32_t> m_pending_pads;
    std::array<TouchFinger, kMaxTouchFingers> m_fingers{};
    std::size_t m_finger_count = 0U;
};

}
