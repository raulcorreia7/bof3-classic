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
constexpr Sint16 pad_trigger_threshold = SDL_JOYSTICK_AXIS_MAX / 4;
constexpr float pad_stick_deadzone = 0.35F * 32767.0F;
constexpr float pad_stick_deadzone_sq = pad_stick_deadzone * pad_stick_deadzone;
constexpr float pad_octant_tan = 0.41421356F;

constexpr std::array<std::pair<SDL_GamepadButton, std::uint16_t>, 14> pad_gamepad_buttons = {{
    {SDL_GAMEPAD_BUTTON_SOUTH, psx::pad_bit::cross},
    {SDL_GAMEPAD_BUTTON_EAST, psx::pad_bit::circle},
    {SDL_GAMEPAD_BUTTON_WEST, psx::pad_bit::square},
    {SDL_GAMEPAD_BUTTON_NORTH, psx::pad_bit::triangle},
    {SDL_GAMEPAD_BUTTON_DPAD_UP, psx::pad_bit::up},
    {SDL_GAMEPAD_BUTTON_DPAD_DOWN, psx::pad_bit::down},
    {SDL_GAMEPAD_BUTTON_DPAD_LEFT, psx::pad_bit::left},
    {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, psx::pad_bit::right},
    {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, psx::pad_bit::l1},
    {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, psx::pad_bit::r1},
    {SDL_GAMEPAD_BUTTON_LEFT_STICK, psx::pad_bit::l3},
    {SDL_GAMEPAD_BUTTON_RIGHT_STICK, psx::pad_bit::r3},
    {SDL_GAMEPAD_BUTTON_START, psx::pad_bit::start},
    {SDL_GAMEPAD_BUTTON_BACK, psx::pad_bit::select},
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

constexpr std::array<PadBinding, 16> bindings = {{
    {psx::pad_bit::up, SDL_SCANCODE_UP, {SDL_SCANCODE_W, SDL_SCANCODE_UP}},
    {psx::pad_bit::down, SDL_SCANCODE_DOWN, {SDL_SCANCODE_S, SDL_SCANCODE_DOWN}},
    {psx::pad_bit::left, SDL_SCANCODE_LEFT, {SDL_SCANCODE_A, SDL_SCANCODE_LEFT}},
    {psx::pad_bit::right, SDL_SCANCODE_RIGHT, {SDL_SCANCODE_D, SDL_SCANCODE_RIGHT}},
    {psx::pad_bit::cross,
     SDL_SCANCODE_Z,
     {SDL_SCANCODE_RETURN, SDL_SCANCODE_SPACE, SDL_SCANCODE_Z}},
    {psx::pad_bit::circle,
     SDL_SCANCODE_X,
     {SDL_SCANCODE_LSHIFT, SDL_SCANCODE_RSHIFT, SDL_SCANCODE_X}},
    {psx::pad_bit::square, SDL_SCANCODE_A, {SDL_SCANCODE_I, SDL_SCANCODE_C}},
    {psx::pad_bit::triangle,
     SDL_SCANCODE_S,
     {SDL_SCANCODE_F, SDL_SCANCODE_BACKSPACE, SDL_SCANCODE_V}},
    {psx::pad_bit::l1, SDL_SCANCODE_Q, {SDL_SCANCODE_Q, SDL_SCANCODE_PAGEUP}},
    {psx::pad_bit::r1, SDL_SCANCODE_W, {SDL_SCANCODE_E, SDL_SCANCODE_PAGEDOWN}},
    {psx::pad_bit::l2, SDL_SCANCODE_1, {SDL_SCANCODE_1, SDL_SCANCODE_LEFTBRACKET}},
    {psx::pad_bit::r2, SDL_SCANCODE_2, {SDL_SCANCODE_2, SDL_SCANCODE_RIGHTBRACKET}},
    {psx::pad_bit::l3, SDL_SCANCODE_3, {SDL_SCANCODE_3}},
    {psx::pad_bit::r3, SDL_SCANCODE_4, {SDL_SCANCODE_4}},
    {psx::pad_bit::start,
     SDL_SCANCODE_RETURN,
     {SDL_SCANCODE_T, SDL_SCANCODE_P, SDL_SCANCODE_KP_ENTER}},
    {psx::pad_bit::select, SDL_SCANCODE_BACKSPACE, {SDL_SCANCODE_M, SDL_SCANCODE_BACKSLASH}},
}};

std::uint16_t PollPadGamepadButtons(SDL_Gamepad* pad) noexcept
{
    std::uint16_t mask = 0U;
    const auto add = [&](bool on, std::uint16_t bit)
    { mask = static_cast<std::uint16_t>(mask | (on ? bit : 0U)); };
    for (const auto& [btn, bit] : pad_gamepad_buttons)
    {
        add(SDL_GetGamepadButton(pad, btn), bit);
    }
    const Sint16 lx = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX);
    const Sint16 ly = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY);
    mask = static_cast<std::uint16_t>(mask | MapAnalogStickToDpad(lx, ly));
    add(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > pad_trigger_threshold,
        psx::pad_bit::l2);
    add(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > pad_trigger_threshold,
        psx::pad_bit::r2);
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

constexpr float pad_touch_cross_top = 0.45F;
constexpr float pad_touch_deadzone = 0.025F;
constexpr std::array<PadTouchRectZone, 6> pad_touch_rect_zones = {{
    {0.00F, 0.00F, 0.14F, 0.25F, psx::pad_bit::l2},
    {0.14F, 0.00F, 0.30F, 0.25F, psx::pad_bit::l1},
    {0.70F, 0.00F, 0.86F, 0.25F, psx::pad_bit::r1},
    {0.86F, 0.00F, 1.00F, 0.25F, psx::pad_bit::r2},
    {0.35F, 0.80F, 0.50F, 1.00F, psx::pad_bit::select},
    {0.50F, 0.80F, 0.65F, 1.00F, psx::pad_bit::start},
}};
constexpr std::array<PadTouchCrossZone, 2> pad_touch_cross_zones = {{
    {0.00F, 0.30F, 0.15F, 0.72F, psx::pad_bit::left, psx::pad_bit::right, psx::pad_bit::up,
     psx::pad_bit::down},
    {0.70F, 1.00F, 0.85F, 0.72F, psx::pad_bit::square, psx::pad_bit::circle, psx::pad_bit::triangle,
     psx::pad_bit::cross},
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
    for (const auto& binding : bindings)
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
    static constexpr std::size_t max_gamepads = 4U;
    static constexpr std::size_t max_pending_pads = 8U;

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
            owns_gamepad_ = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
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
        for (const Slot& slot : std::span(pads_.data(), count_))
        {
            SDL_CloseGamepad(slot.pad);
        }
        pads_ = {};
        count_ = 0U;
        pending_ = {};
        pending_count_ = 0U;
        if (owns_gamepad_)
        {
            SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
            owns_gamepad_ = false;
        }
    }

    [[nodiscard]] bool HasId(SDL_JoystickID id) const noexcept
    {
        return std::ranges::contains(std::span(pads_.data(), count_), id, &Slot::id);
    }

    void QueueAdd(SDL_JoystickID id) noexcept
    {
        if (HasId(id) || pending_count_ >= max_pending_pads ||
            std::ranges::contains(std::span(pending_.data(), pending_count_), id))
        {
            return;
        }
        pending_[pending_count_++] = id;
    }

    void OpenOnePending()
    {
        if (pending_count_ == 0U)
        {
            return;
        }
        const SDL_JoystickID id = pending_[0];
        std::shift_left(pending_.begin(),
                        pending_.begin() + static_cast<std::ptrdiff_t>(pending_count_), 1);
        --pending_count_;
        Add(id);
    }

    void Add(SDL_JoystickID id)
    {
        if (HasId(id) || count_ >= max_gamepads)
        {
            return;
        }
        if (SDL_Gamepad* pad = SDL_OpenGamepad(id))
        {
            pads_[count_++] = Slot{.id = id, .pad = pad};
        }
    }

    void Remove(SDL_JoystickID id)
    {
        const auto pend_end = pending_.begin() + static_cast<std::ptrdiff_t>(pending_count_);
        if (const auto it = std::ranges::find(pending_.begin(), pend_end, id); it != pend_end)
        {
            std::move(it + 1, pend_end, it);
            --pending_count_;
        }
        const auto pad_end = pads_.begin() + static_cast<std::ptrdiff_t>(count_);
        if (const auto it = std::ranges::find(pads_.begin(), pad_end, id, &Slot::id); it != pad_end)
        {
            SDL_CloseGamepad(it->pad);
            *it = pads_[--count_];
            pads_[count_] = Slot{};
        }
    }

    [[nodiscard]] std::pair<int, std::uint16_t> Sample() const noexcept
    {
        int connected = 0;
        std::uint16_t mask = 0U;
        for (const Slot& slot : std::span(pads_.data(), count_))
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

    std::array<Slot, max_gamepads> pads_{};
    std::size_t count_ = 0U;
    std::array<SDL_JoystickID, max_pending_pads> pending_{};
    std::size_t pending_count_ = 0U;
    bool owns_gamepad_ = false;
};

std::uint16_t MapAnalogStickToDpad(std::int16_t lx, std::int16_t ly) noexcept
{
    const auto x = static_cast<float>(lx);
    const auto y = static_cast<float>(ly);
    if ((x * x) + (y * y) <= pad_stick_deadzone_sq)
    {
        return 0U;
    }
    const float ax = std::fabs(x);
    const float ay = std::fabs(y);
    std::uint16_t mask = 0U;
    if (ax > ay * pad_octant_tan)
    {
        mask = static_cast<std::uint16_t>(mask |
                                          (x < 0.0F ? psx::pad_bit::left : psx::pad_bit::right));
    }
    if (ay > ax * pad_octant_tan)
    {
        mask =
            static_cast<std::uint16_t>(mask | (y < 0.0F ? psx::pad_bit::up : psx::pad_bit::down));
    }
    return mask;
}

std::uint16_t TouchPointToPadBit(float norm_x, float norm_y) noexcept
{
    for (const PadTouchRectZone& z : pad_touch_rect_zones)
    {
        if (norm_x >= z.x0 && norm_x <= z.x1 && norm_y >= z.y0 && norm_y <= z.y1)
        {
            return z.bit;
        }
    }
    if (norm_y < pad_touch_cross_top)
    {
        return 0U;
    }
    for (const PadTouchCrossZone& c : pad_touch_cross_zones)
    {
        if (norm_x < c.x0 || norm_x > c.x1)
        {
            continue;
        }
        const float dx = norm_x - c.cx;
        const float dy = norm_y - c.cy;
        if (std::fabs(dx) < pad_touch_deadzone && std::fabs(dy) < pad_touch_deadzone)
        {
            return 0U;
        }
        return std::fabs(dx) >= std::fabs(dy) ? (dx < 0.0F ? c.left : c.right)
                                              : (dy < 0.0F ? c.up : c.down);
    }
    return 0U;
}

PadInput::PadInput(PadSettings settings)
    : settings_(settings), pads_(std::make_unique<GamepadPool>())
{
    pads_->OpenConnected();
}

PadInput::~PadInput() = default;

void PadInput::UpdateFinger(std::uint64_t id, float x, float y) noexcept
{
    const std::span active(fingers_.data(), finger_count_);
    if (const auto it = std::ranges::find(active, id, &TouchFinger::id); it != active.end())
    {
        *it = TouchFinger{.id = id, .x = x, .y = y};
        return;
    }
    if (finger_count_ < max_touch_fingers)
    {
        fingers_[finger_count_++] = TouchFinger{.id = id, .x = x, .y = y};
    }
}

void PadInput::ReleaseFinger(std::uint64_t id) noexcept
{
    const std::span active(fingers_.data(), finger_count_);
    if (const auto it = std::ranges::find(active, id, &TouchFinger::id); it != active.end())
    {
        *it = fingers_[--finger_count_];
    }
}

std::uint16_t PadInput::PollTouch() const noexcept
{
    std::uint16_t mask = 0U;
    for (const TouchFinger& finger : std::span(fingers_.data(), finger_count_))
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
        pads_->QueueAdd(event.gdevice.which);
        break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        pads_->Remove(event.gdevice.which);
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
        finger_count_ = 0U;
        break;
    default:
        break;
    }
}

std::uint16_t PadInput::PollPort1()
{
    pads_->OpenOnePending();
    const auto [connected, pad_mask] = pads_->Sample();
    int count = 0;
    const bool* keys = SDL_GetKeyboardState(&count);
    const auto keyboard = MapKeyboard({keys, static_cast<std::size_t>(count)}, settings_.keymap);
    auto mask = static_cast<std::uint16_t>(keyboard | pad_mask);
    if (connected == 0 && finger_count_ > 0U)
    {
        mask = static_cast<std::uint16_t>(mask | PollTouch());
    }
    return settings_.confirm_cancel_swap ? psx::SwapConfirmCancel(mask) : mask;
}

}
