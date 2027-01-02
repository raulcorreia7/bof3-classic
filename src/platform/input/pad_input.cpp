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

struct PadBinding
{
    std::uint16_t bit;
    SDL_Scancode classic;
    std::array<SDL_Scancode, 3> modern;
};

constexpr std::array<PadBinding, 16> kBindings = {{
    {psx::PadBit::kUp, SDL_SCANCODE_UP, {SDL_SCANCODE_W, SDL_SCANCODE_UP}},
    {psx::PadBit::kDown, SDL_SCANCODE_DOWN, {SDL_SCANCODE_S, SDL_SCANCODE_DOWN}},
    {psx::PadBit::kLeft, SDL_SCANCODE_LEFT, {SDL_SCANCODE_A, SDL_SCANCODE_LEFT}},
    {psx::PadBit::kRight, SDL_SCANCODE_RIGHT, {SDL_SCANCODE_D, SDL_SCANCODE_RIGHT}},
    {psx::PadBit::kCross,
     SDL_SCANCODE_Z,
     {SDL_SCANCODE_RETURN, SDL_SCANCODE_SPACE, SDL_SCANCODE_Z}},
    {psx::PadBit::kCircle,
     SDL_SCANCODE_X,
     {SDL_SCANCODE_LSHIFT, SDL_SCANCODE_RSHIFT, SDL_SCANCODE_X}},
    {psx::PadBit::kSquare, SDL_SCANCODE_A, {SDL_SCANCODE_I, SDL_SCANCODE_C}},
    {psx::PadBit::kTriangle,
     SDL_SCANCODE_S,
     {SDL_SCANCODE_F, SDL_SCANCODE_BACKSPACE, SDL_SCANCODE_V}},
    {psx::PadBit::kL1, SDL_SCANCODE_Q, {SDL_SCANCODE_Q, SDL_SCANCODE_PAGEUP}},
    {psx::PadBit::kR1, SDL_SCANCODE_W, {SDL_SCANCODE_E, SDL_SCANCODE_PAGEDOWN}},
    {psx::PadBit::kL2, SDL_SCANCODE_1, {SDL_SCANCODE_1, SDL_SCANCODE_LEFTBRACKET}},
    {psx::PadBit::kR2, SDL_SCANCODE_2, {SDL_SCANCODE_2, SDL_SCANCODE_RIGHTBRACKET}},
    {psx::PadBit::kL3, SDL_SCANCODE_3, {SDL_SCANCODE_3}},
    {psx::PadBit::kR3, SDL_SCANCODE_4, {SDL_SCANCODE_4}},
    {psx::PadBit::kStart,
     SDL_SCANCODE_RETURN,
     {SDL_SCANCODE_T, SDL_SCANCODE_P, SDL_SCANCODE_KP_ENTER}},
    {psx::PadBit::kSelect, SDL_SCANCODE_BACKSPACE, {SDL_SCANCODE_M, SDL_SCANCODE_BACKSLASH}},
}};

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

std::uint16_t MapKeyboard(std::span<const bool> keys, Keymap keymap) noexcept
{
    const auto pressed = [keys](SDL_Scancode code)
    {
        const auto index = static_cast<std::size_t>(code);
        return code != SDL_SCANCODE_UNKNOWN && index < keys.size() && keys[index];
    };
    if (pressed(SDL_SCANCODE_LALT) || pressed(SDL_SCANCODE_RALT) || pressed(SDL_SCANCODE_LCTRL) ||
        pressed(SDL_SCANCODE_RCTRL))
    {
        return 0U;
    }
    std::uint16_t mask = 0U;
    for (const auto& binding : kBindings)
    {
        if (keymap == Keymap::Classic ? pressed(binding.classic)
                                      : std::ranges::any_of(binding.modern, pressed))
        {
            mask |= binding.bit;
        }
    }
    return mask;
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
        for (const Slot& slot : std::span(m_pads.data(), m_count))
        {
            SDL_CloseGamepad(slot.pad);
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
        return std::ranges::contains(std::span(m_pads.data(), m_count), id, &Slot::id);
    }

    void QueueAdd(SDL_JoystickID id) noexcept
    {
        if (HasId(id) || m_pending_count >= kMaxPendingPads ||
            std::ranges::contains(std::span(m_pending.data(), m_pending_count), id))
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
        std::shift_left(m_pending.begin(),
                        m_pending.begin() + static_cast<std::ptrdiff_t>(m_pending_count), 1);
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
        const auto pend_end = m_pending.begin() + static_cast<std::ptrdiff_t>(m_pending_count);
        if (const auto it = std::ranges::find(m_pending.begin(), pend_end, id); it != pend_end)
        {
            std::move(it + 1, pend_end, it);
            --m_pending_count;
        }
        const auto pad_end = m_pads.begin() + static_cast<std::ptrdiff_t>(m_count);
        if (const auto it = std::ranges::find(m_pads.begin(), pad_end, id, &Slot::id);
            it != pad_end)
        {
            SDL_CloseGamepad(it->pad);
            *it = m_pads[--m_count];
            m_pads[m_count] = Slot{};
        }
    }

    [[nodiscard]] std::pair<int, std::uint16_t> Sample() const noexcept
    {
        int connected = 0;
        std::uint16_t mask = 0U;
        for (const Slot& slot : std::span(m_pads.data(), m_count))
        {
            if (slot.pad != nullptr && SDL_GamepadConnected(slot.pad))
            {
                ++connected;
                mask = static_cast<std::uint16_t>(mask | PollPadGamepadButtons(slot.pad));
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
    if ((x * x) + (y * y) <= kPadStickDeadzoneSq)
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
        if (norm_x >= z.x0 && norm_x <= z.x1 && norm_y >= z.y0 && norm_y <= z.y1)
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

PadInput::PadInput(PadSettings settings)
    : m_settings(settings), m_pads(std::make_unique<GamepadPool>())
{
    m_pads->OpenConnected();
}

PadInput::~PadInput() = default;

void PadInput::UpdateFinger(std::uint64_t id, float x, float y) noexcept
{
    const std::span active(m_fingers.data(), m_finger_count);
    if (const auto it = std::ranges::find(active, id, &TouchFinger::id); it != active.end())
    {
        *it = TouchFinger{.id = id, .x = x, .y = y};
        return;
    }
    if (m_finger_count < kMaxTouchFingers)
    {
        m_fingers[m_finger_count++] = TouchFinger{.id = id, .x = x, .y = y};
    }
}

void PadInput::ReleaseFinger(std::uint64_t id) noexcept
{
    const std::span active(m_fingers.data(), m_finger_count);
    if (const auto it = std::ranges::find(active, id, &TouchFinger::id); it != active.end())
    {
        *it = m_fingers[--m_finger_count];
    }
}

std::uint16_t PadInput::PollTouch() const noexcept
{
    std::uint16_t mask = 0U;
    for (const TouchFinger& finger : std::span(m_fingers.data(), m_finger_count))
    {
        mask = static_cast<std::uint16_t>(mask | TouchPointToPadBit(finger.x, finger.y));
    }
    return mask;
}

void PadInput::OnEvent(const SDL_Event& event)
{
    switch (event.type)
    {
    case SDL_EVENT_GAMEPAD_ADDED:
        m_pads->QueueAdd(event.gdevice.which);
        break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        m_pads->Remove(event.gdevice.which);
        break;
    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_MOTION:
        UpdateFinger(static_cast<std::uint64_t>(event.tfinger.fingerID), event.tfinger.x,
                     event.tfinger.y);
        break;
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED:
        ReleaseFinger(static_cast<std::uint64_t>(event.tfinger.fingerID));
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
    case SDL_EVENT_WILL_ENTER_BACKGROUND:
        m_finger_count = 0U;
        break;
    default:
        break;
    }
}

std::uint16_t PadInput::PollPort1()
{
    m_pads->OpenOnePending();
    const auto [connected, pad_mask] = m_pads->Sample();
    int count = 0;
    const bool* keys = SDL_GetKeyboardState(&count);
    const auto keyboard = MapKeyboard({keys, static_cast<std::size_t>(count)}, m_settings.keymap);
    auto mask = static_cast<std::uint16_t>(keyboard | pad_mask);
    if (connected == 0 && m_finger_count > 0U)
    {
        mask = static_cast<std::uint16_t>(mask | PollTouch());
    }
    return m_settings.confirm_cancel_swap ? psx::SwapConfirmCancel(mask) : mask;
}

}
