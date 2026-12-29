#include "platform/input/pad_input.h"

#include "console/pad_bits.h"

#include "platform/window/host.h"
#include "platform/window/host_events.h"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_keycode.h>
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
constexpr Sint16 kStickDeadzone = SDL_JOYSTICK_AXIS_MAX / 2;

constexpr std::array<std::pair<SDL_GamepadButton, std::uint16_t>, 14> kGamepadButtons = {{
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

std::uint16_t PollDefaultKeyboard()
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
    std::uint16_t mask = 0U;
    for (std::size_t i = 0U; keys != nullptr && i < s_scancodes.size(); ++i)
    {
        if (const int sc = static_cast<int>(s_scancodes[i]); sc > 0 && sc < n && keys[sc])
        {
            mask = static_cast<std::uint16_t>(mask | psx::kDefaultPadBindings[i].bit);
        }
    }
    return mask;
}

std::uint16_t PollGamepadButtons(SDL_Gamepad* pad) noexcept
{
    std::uint16_t mask = 0U;
    const auto add = [&](bool on, std::uint16_t bit)
    { mask = static_cast<std::uint16_t>(mask | (on ? bit : 0U)); };
    for (const auto& [btn, bit] : kGamepadButtons)
    {
        add(SDL_GetGamepadButton(pad, btn), bit);
    }
    const Sint16 lx = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX);
    const Sint16 ly = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY);
    add(lx < -kStickDeadzone, psx::PadBit::kLeft);
    add(lx > kStickDeadzone, psx::PadBit::kRight);
    add(ly < -kStickDeadzone, psx::PadBit::kUp);
    add(ly > kStickDeadzone, psx::PadBit::kDown);
    add(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > kStickDeadzone, psx::PadBit::kL2);
    add(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > kStickDeadzone, psx::PadBit::kR2);
    return mask;
}
}

class GamepadPool
{
public:
    static constexpr std::size_t kMaxGamepads = 4U;

    struct Slot
    {
        std::uint32_t id = 0U;
        SDL_Gamepad* pad = nullptr;
    };

    std::array<Slot, kMaxGamepads> pads{};
    std::size_t count = 0U;
    bool owns_gamepad = false;

    GamepadPool() = default;

    ~GamepadPool() { Close(); }

    GamepadPool(const GamepadPool&) = delete;
    GamepadPool& operator=(const GamepadPool&) = delete;

    void OpenConnected()
    {
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");
        DisableBrokenLinuxHidapiDrivers();
        if (SDL_WasInit(SDL_INIT_GAMEPAD) == 0U)
        {
            owns_gamepad = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
        }
        int n = 0;
        SDL_JoystickID* ids = SDL_GetGamepads(&n);
        for (int i = 0; ids != nullptr && i < n; ++i)
        {
            Add(static_cast<std::uint32_t>(ids[i]));
        }
        SDL_free(ids);
    }

    void Close()
    {
        for (std::size_t i = 0U; i < count; ++i)
        {
            SDL_CloseGamepad(pads[i].pad);
        }
        pads = {};
        count = 0U;
        if (owns_gamepad)
        {
            SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
            owns_gamepad = false;
        }
    }

    [[nodiscard]] bool HasId(std::uint32_t id) const noexcept
    {
        return std::ranges::any_of(std::span(pads.data(), count),
                                   [id](const Slot& s) { return s.id == id; });
    }

    void Add(std::uint32_t id)
    {
        if (HasId(id) || count >= kMaxGamepads)
        {
            return;
        }
        if (SDL_Gamepad* pad = SDL_OpenGamepad(static_cast<SDL_JoystickID>(id)))
        {
            pads[count++] = Slot{.id = id, .pad = pad};
        }
    }

    void Remove(std::uint32_t id)
    {
        for (std::size_t i = 0U; i < count; ++i)
        {
            if (pads[i].id == id)
            {
                SDL_CloseGamepad(pads[i].pad);
                pads[i] = pads[--count];
                pads[count] = Slot{};
                return;
            }
        }
    }

    std::pair<int, std::uint16_t> Sample() const noexcept
    {
        int connected = 0;
        std::uint16_t mask = 0U;
        for (std::size_t i = 0U; i < count; ++i)
        {
            if (pads[i].pad != nullptr && SDL_GamepadConnected(pads[i].pad))
            {
                ++connected;
                mask = static_cast<std::uint16_t>(mask | PollGamepadButtons(pads[i].pad));
            }
        }
        return {connected, mask};
    }
};

namespace
{
struct TouchRectZone
{
    float x0, y0, x1, y1;
    std::uint16_t bit;
};

struct TouchCrossZone
{
    float x0, x1, cx, cy;
    std::uint16_t left, right, up, down;
};

constexpr float kTouchCrossTop = 0.45F;
constexpr float kTouchDeadzone = 0.025F;
constexpr std::array<TouchRectZone, 6> kTouchRectZones = {{
    {0.00F, 0.00F, 0.14F, 0.25F, psx::PadBit::kL2},
    {0.14F, 0.00F, 0.30F, 0.25F, psx::PadBit::kL1},
    {0.70F, 0.00F, 0.86F, 0.25F, psx::PadBit::kR1},
    {0.86F, 0.00F, 1.00F, 0.25F, psx::PadBit::kR2},
    {0.35F, 0.80F, 0.50F, 1.00F, psx::PadBit::kSelect},
    {0.50F, 0.80F, 0.65F, 1.00F, psx::PadBit::kStart},
}};
constexpr std::array<TouchCrossZone, 2> kTouchCrossZones = {{
    {0.00F, 0.30F, 0.15F, 0.72F, psx::PadBit::kLeft, psx::PadBit::kRight, psx::PadBit::kUp,
     psx::PadBit::kDown},
    {0.70F, 1.00F, 0.85F, 0.72F, psx::PadBit::kSquare, psx::PadBit::kCircle, psx::PadBit::kTriangle,
     psx::PadBit::kCross},
}};
}

std::uint16_t TouchPointToPadBit(float x, float y) noexcept
{
    for (const TouchRectZone& z : kTouchRectZones)
    {
        if (x >= z.x0 && x < z.x1 && y >= z.y0 && y <= z.y1)
        {
            return z.bit;
        }
    }
    if (y < kTouchCrossTop)
    {
        return 0U;
    }
    for (const TouchCrossZone& c : kTouchCrossZones)
    {
        if (x < c.x0 || x > c.x1)
        {
            continue;
        }
        const float dx = x - c.cx;
        const float dy = y - c.cy;
        if (std::fabs(dx) < kTouchDeadzone && std::fabs(dy) < kTouchDeadzone)
        {
            return 0U;
        }
        return std::fabs(dx) >= std::fabs(dy) ? (dx < 0.0F ? c.left : c.right)
                                              : (dy < 0.0F ? c.up : c.down);
    }
    return 0U;
}

DefaultPadHost::DefaultPadHost() : m_pads(std::make_unique<GamepadPool>())
{
    m_pads->OpenConnected();
    SetHostInputListener(this);
}

DefaultPadHost::~DefaultPadHost()
{
    RemoveHostInputListener(this);
}

void DefaultPadHost::UpdateFinger(std::uint64_t id, float x, float y) noexcept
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

void DefaultPadHost::ReleaseFinger(std::uint64_t id) noexcept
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

std::uint16_t DefaultPadHost::PollTouch() const noexcept
{
    std::uint16_t mask = 0U;
    for (std::size_t i = 0U; i < m_finger_count; ++i)
    {
        mask =
            static_cast<std::uint16_t>(mask | TouchPointToPadBit(m_fingers[i].x, m_fingers[i].y));
    }
    return mask;
}

void DefaultPadHost::OnEvent(const SDL_Event& event)
{
    if (event.type == SDL_EVENT_GAMEPAD_ADDED)
    {
        const auto id = static_cast<std::uint32_t>(event.gdevice.which);
        if (!m_pads->HasId(id))
        {
            m_pending_pads.push_back(id);
        }
    }
    else if (event.type == SDL_EVENT_GAMEPAD_REMOVED)
    {
        const auto id = static_cast<std::uint32_t>(event.gdevice.which);
        std::erase(m_pending_pads, id);
        m_pads->Remove(id);
    }
    else if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat)
    {
        if (event.key.key == SDLK_ESCAPE
#ifdef __ANDROID__
            || event.key.key == SDLK_AC_BACK
#endif
        )
        {
            RequestQuit();
        }
        else if (event.key.key == SDLK_F11 ||
                 ((event.key.mod & SDL_KMOD_ALT) != 0U && event.key.key == SDLK_RETURN))
        {
            ToggleFullscreen();
        }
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

std::uint16_t DefaultPadHost::PollPort1() const
{
    if (!m_pending_pads.empty())
    {
        m_pads->Add(m_pending_pads.front());
        m_pending_pads.erase(m_pending_pads.begin());
    }
    if (!IsWindowFocused())
    {
        return 0U;
    }
    const auto [connected, pad_mask] = m_pads->Sample();
    auto mask = static_cast<std::uint16_t>(PollDefaultKeyboard() | pad_mask);
    if (connected == 0 && m_finger_count > 0U)
    {
        mask = static_cast<std::uint16_t>(mask | PollTouch());
    }
    return mask;
}

}
