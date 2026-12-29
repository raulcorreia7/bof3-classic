#include "platform/input/pad_input.h"

#include "console/pad_bits.h"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>

namespace host
{
namespace
{
constexpr Sint16 kPadTriggerThreshold = SDL_JOYSTICK_AXIS_MAX / 4;
constexpr float kPadStickDeadzone = 0.35F * 32767.0F;
constexpr float kPadStickDeadzoneSq = kPadStickDeadzone * kPadStickDeadzone;
constexpr float kPadOctantTan = 0.41421356F;

constexpr std::array<std::pair<SDL_GamepadButton, std::uint16_t>, 14> kPadGamepadButtons = {{
    {SDL_GAMEPAD_BUTTON_SOUTH, psx::PadBit::kCross},
    {SDL_GAMEPAD_BUTTON_EAST, psx::PadBit::kCircle},
    {SDL_GAMEPAD_BUTTON_WEST, psx::PadBit::kSquare},
    {SDL_GAMEPAD_BUTTON_NORTH, psx::PadBit::kTriangle},
    {SDL_GAMEPAD_BUTTON_DPAD_UP, psx::PadBit::kUp},
    {SDL_GAMEPAD_BUTTON_DPAD_DOWN, psx::PadBit::kDown},
    {SDL_GAMEPAD_BUTTON_DPAD_LEFT, psx::PadBit::kLeft},
    {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, psx::PadBit::kRight},
    {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, psx::PadBit::kL1},
    {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, psx::PadBit::kR1},
    {SDL_GAMEPAD_BUTTON_LEFT_STICK, psx::PadBit::kL3},
    {SDL_GAMEPAD_BUTTON_RIGHT_STICK, psx::PadBit::kR3},
    {SDL_GAMEPAD_BUTTON_START, psx::PadBit::kStart},
    {SDL_GAMEPAD_BUTTON_BACK, psx::PadBit::kSelect},
}};

void DisablePadBrokenLinuxHidapiDrivers() noexcept
{
#if defined(__linux__) && !defined(__ANDROID__)
    for (const char* hint : {SDL_HINT_HIDAPI_LIBUSB, SDL_HINT_HIDAPI_UDEV,
                             SDL_HINT_JOYSTICK_HIDAPI_8BITDO, SDL_HINT_JOYSTICK_HIDAPI})
    {
        SDL_SetHintWithPriority(hint, "0", SDL_HINT_DEFAULT);
    }
    SDL_SetHintWithPriority("SDL_JOYSTICK_DISABLE_UDEV", "1", SDL_HINT_DEFAULT);
#endif
}

std::uint16_t PollPadKeyboard()
{
    static const auto s_scancodes = []
    {
        std::array<SDL_Scancode, psx::kDefaultPadBindings.size()> out{};
        for (std::size_t i = 0U; i < psx::kDefaultPadBindings.size(); ++i)
        {
            out[i] = SDL_GetScancodeFromName(psx::kDefaultPadBindings[i].key);
        }
        return out;
    }();
    int n = 0;
    const bool* keys = SDL_GetKeyboardState(&n);
    const bool alt_held =
        keys != nullptr && ((static_cast<int>(SDL_SCANCODE_LALT) < n && keys[SDL_SCANCODE_LALT]) ||
                            (static_cast<int>(SDL_SCANCODE_RALT) < n && keys[SDL_SCANCODE_RALT]));
    std::uint16_t mask = 0U;
    for (std::size_t i = 0U; keys != nullptr && i < s_scancodes.size(); ++i)
    {
        if (alt_held && psx::kDefaultPadBindings[i].bit == psx::PadBit::kStart)
        {
            continue;
        }
        if (const int sc = static_cast<int>(s_scancodes[i]); sc > 0 && sc < n && keys[sc])
        {
            mask = static_cast<std::uint16_t>(mask | psx::kDefaultPadBindings[i].bit);
        }
    }
    return mask;
}

std::uint16_t PollPadGamepadButtons(SDL_Gamepad* pad) noexcept
{
    std::uint16_t mask = 0U;
    const auto add = [&](bool on, std::uint16_t bit)
    { mask = static_cast<std::uint16_t>(mask | (on ? bit : 0U)); };
    for (const auto& [btn, bit] : kPadGamepadButtons)
    {
        add(SDL_GetGamepadButton(pad, btn), bit);
    }
    const Sint16 lx = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX);
    const Sint16 ly = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY);
    mask = static_cast<std::uint16_t>(mask | MapAnalogStickToDpad(lx, ly));
    add(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > kPadTriggerThreshold,
        psx::PadBit::kL2);
    add(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > kPadTriggerThreshold,
        psx::PadBit::kR2);
    return mask;
}

struct PadTouchRectZone
{
    float x0, y0, x1, y1;
    std::uint16_t bit;
};

struct PadTouchCrossZone
{
    float x0, x1, cx, cy;
    std::uint16_t left, right, up, down;
};

constexpr float kPadTouchCrossTop = 0.45F;
constexpr float kPadTouchDeadzone = 0.025F;
constexpr std::array<PadTouchRectZone, 6> kPadTouchRectZones = {{
    {0.00F, 0.00F, 0.14F, 0.25F, psx::PadBit::kL2},
    {0.14F, 0.00F, 0.30F, 0.25F, psx::PadBit::kL1},
    {0.70F, 0.00F, 0.86F, 0.25F, psx::PadBit::kR1},
    {0.86F, 0.00F, 1.00F, 0.25F, psx::PadBit::kR2},
    {0.35F, 0.80F, 0.50F, 1.00F, psx::PadBit::kSelect},
    {0.50F, 0.80F, 0.65F, 1.00F, psx::PadBit::kStart},
}};
constexpr std::array<PadTouchCrossZone, 2> kPadTouchCrossZones = {{
    {0.00F, 0.30F, 0.15F, 0.72F, psx::PadBit::kLeft, psx::PadBit::kRight, psx::PadBit::kUp,
     psx::PadBit::kDown},
    {0.70F, 1.00F, 0.85F, 0.72F, psx::PadBit::kSquare, psx::PadBit::kCircle, psx::PadBit::kTriangle,
     psx::PadBit::kCross},
}};
}

class GamepadPool
{
public:
    static constexpr std::size_t kMaxGamepads = 4U;
    static constexpr std::size_t kMaxPendingPads = 8U;

    GamepadPool() = default;

    ~GamepadPool() { Close(); }

    GamepadPool(const GamepadPool&) = delete;
    GamepadPool& operator=(const GamepadPool&) = delete;

    void OpenConnected()
    {
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");
        DisablePadBrokenLinuxHidapiDrivers();
        if (SDL_WasInit(SDL_INIT_GAMEPAD) == 0U)
        {
            m_owns_gamepad = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
        }
        int n = 0;
        SDL_JoystickID* ids = SDL_GetGamepads(&n);
        for (int i = 0; ids != nullptr && i < n; ++i)
        {
            Add(ids[i]);
        }
        SDL_free(ids);
    }

    void Close()
    {
        for (std::size_t i = 0U; i < m_count; ++i)
        {
            SDL_CloseGamepad(m_pads[i].pad);
        }
        m_pads = {};
        m_count = 0U;
        m_pending = {};
        m_pending_count = 0U;
        if (m_owns_gamepad)
        {
            SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
            m_owns_gamepad = false;
        }
    }

    [[nodiscard]] bool HasId(SDL_JoystickID id) const noexcept
    {
        return std::ranges::any_of(std::span(m_pads.data(), m_count),
                                   [id](const Slot& s) { return s.id == id; });
    }

    void QueueAdd(SDL_JoystickID id) noexcept
    {
        if (HasId(id) || m_pending_count >= kMaxPendingPads)
        {
            return;
        }
        const auto queued = std::span(m_pending.data(), m_pending_count);
        if (std::ranges::any_of(queued, [id](SDL_JoystickID queued_id) { return queued_id == id; }))
        {
            return;
        }
        m_pending[m_pending_count++] = id;
    }

    void OpenOnePending()
    {
        if (m_pending_count == 0U)
        {
            return;
        }
        const SDL_JoystickID id = m_pending[0];
        for (std::size_t i = 1U; i < m_pending_count; ++i)
        {
            m_pending[i - 1U] = m_pending[i];
        }
        --m_pending_count;
        Add(id);
    }

    void Add(SDL_JoystickID id)
    {
        if (HasId(id) || m_count >= kMaxGamepads)
        {
            return;
        }
        if (SDL_Gamepad* pad = SDL_OpenGamepad(id))
        {
            m_pads[m_count++] = Slot{.id = id, .pad = pad};
        }
    }

    void Remove(SDL_JoystickID id)
    {
        for (std::size_t i = 0U; i < m_pending_count; ++i)
        {
            if (m_pending[i] == id)
            {
                for (std::size_t j = i + 1U; j < m_pending_count; ++j)
                {
                    m_pending[j - 1U] = m_pending[j];
                }
                --m_pending_count;
                break;
            }
        }
        for (std::size_t i = 0U; i < m_count; ++i)
        {
            if (m_pads[i].id == id)
            {
                SDL_CloseGamepad(m_pads[i].pad);
                m_pads[i] = m_pads[--m_count];
                m_pads[m_count] = Slot{};
                return;
            }
        }
    }

    [[nodiscard]] std::pair<int, std::uint16_t> Sample() const noexcept
    {
        int connected = 0;
        std::uint16_t mask = 0U;
        for (std::size_t i = 0U; i < m_count; ++i)
        {
            if (m_pads[i].pad != nullptr && SDL_GamepadConnected(m_pads[i].pad))
            {
                ++connected;
                mask = static_cast<std::uint16_t>(mask | PollPadGamepadButtons(m_pads[i].pad));
            }
        }
        return {connected, mask};
    }

private:
    struct Slot
    {
        SDL_JoystickID id = 0U;
        SDL_Gamepad* pad = nullptr;
    };

    std::array<Slot, kMaxGamepads> m_pads{};
    std::size_t m_count = 0U;
    std::array<SDL_JoystickID, kMaxPendingPads> m_pending{};
    std::size_t m_pending_count = 0U;
    bool m_owns_gamepad = false;
};

std::uint16_t MapAnalogStickToDpad(std::int16_t lx, std::int16_t ly) noexcept
{
    const auto x = static_cast<float>(lx);
    const auto y = static_cast<float>(ly);
    const float r_sq = (x * x) + (y * y);
    if (r_sq <= kPadStickDeadzoneSq)
    {
        return 0U;
    }
    const float ax = std::fabs(x);
    const float ay = std::fabs(y);
    std::uint16_t mask = 0U;
    if (ax > ay * kPadOctantTan)
    {
        mask = static_cast<std::uint16_t>(mask |
                                          (x < 0.0F ? psx::PadBit::kLeft : psx::PadBit::kRight));
    }
    if (ay > ax * kPadOctantTan)
    {
        mask =
            static_cast<std::uint16_t>(mask | (y < 0.0F ? psx::PadBit::kUp : psx::PadBit::kDown));
    }
    return mask;
}

std::uint16_t TouchPointToPadBit(float norm_x, float norm_y) noexcept
{
    for (const PadTouchRectZone& z : kPadTouchRectZones)
    {
        if (norm_x >= z.x0 && norm_x < z.x1 && norm_y >= z.y0 && norm_y <= z.y1)
        {
            return z.bit;
        }
    }
    if (norm_y < kPadTouchCrossTop)
    {
        return 0U;
    }
    for (const PadTouchCrossZone& c : kPadTouchCrossZones)
    {
        if (norm_x < c.x0 || norm_x > c.x1)
        {
            continue;
        }
        const float dx = norm_x - c.cx;
        const float dy = norm_y - c.cy;
        if (std::fabs(dx) < kPadTouchDeadzone && std::fabs(dy) < kPadTouchDeadzone)
        {
            return 0U;
        }
        return std::fabs(dx) >= std::fabs(dy) ? (dx < 0.0F ? c.left : c.right)
                                              : (dy < 0.0F ? c.up : c.down);
    }
    return 0U;
}

PadInput::PadInput() : m_pads(std::make_unique<GamepadPool>())
{
    m_pads->OpenConnected();
}

PadInput::~PadInput() = default;

void PadInput::UpdateFinger(std::uint64_t id, float x, float y) noexcept
{
    for (std::size_t i = 0U; i < m_finger_count; ++i)
    {
        if (m_fingers[i].id == id)
        {
            m_fingers[i] = TouchFinger{.id = id, .x = x, .y = y};
            return;
        }
    }
    if (m_finger_count < kMaxTouchFingers)
    {
        m_fingers[m_finger_count++] = TouchFinger{.id = id, .x = x, .y = y};
    }
}

void PadInput::ReleaseFinger(std::uint64_t id) noexcept
{
    for (std::size_t i = 0U; i < m_finger_count; ++i)
    {
        if (m_fingers[i].id == id)
        {
            m_fingers[i] = m_fingers[--m_finger_count];
            return;
        }
    }
}

std::uint16_t PadInput::PollTouch() const noexcept
{
    std::uint16_t mask = 0U;
    for (std::size_t i = 0U; i < m_finger_count; ++i)
    {
        mask =
            static_cast<std::uint16_t>(mask | TouchPointToPadBit(m_fingers[i].x, m_fingers[i].y));
    }
    return mask;
}

void PadInput::OnEvent(const SDL_Event& event)
{
    if (event.type == SDL_EVENT_GAMEPAD_ADDED)
    {
        m_pads->QueueAdd(event.gdevice.which);
    }
    else if (event.type == SDL_EVENT_GAMEPAD_REMOVED)
    {
        m_pads->Remove(event.gdevice.which);
    }
    else if (event.type == SDL_EVENT_FINGER_DOWN || event.type == SDL_EVENT_FINGER_MOTION)
    {
        UpdateFinger(static_cast<std::uint64_t>(event.tfinger.fingerID), event.tfinger.x,
                     event.tfinger.y);
    }
    else if (event.type == SDL_EVENT_FINGER_UP || event.type == SDL_EVENT_FINGER_CANCELED)
    {
        ReleaseFinger(static_cast<std::uint64_t>(event.tfinger.fingerID));
    }
    else if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST ||
             event.type == SDL_EVENT_WILL_ENTER_BACKGROUND)
    {
        m_finger_count = 0U;
    }
}

std::uint16_t PadInput::PollPort1()
{
    m_pads->OpenOnePending();
    const auto [connected, pad_mask] = m_pads->Sample();
    auto mask = static_cast<std::uint16_t>(PollPadKeyboard() | pad_mask);
    if (connected == 0 && m_finger_count > 0U)
    {
        mask = static_cast<std::uint16_t>(mask | PollTouch());
    }
    return mask;
}

}
