#include "platform/window/host.h"

#include "base/log.h"
#include "base/os.h"
#include "base/trace.h"
#include "console/gpu/video.h"
#include "console/kernel/vsync.h"

#include "platform/video/video.h"
#include "platform/window/host_events.h"
#ifdef __ANDROID__
  #include <SDL3/SDL_system.h>
#endif
#include <SDL3/SDL.h>
#include <SDL3/SDL_dialog.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace host
{
namespace
{
constexpr int kDefaultWindowWidth = 1280;
constexpr int kDefaultWindowHeight = 960;
constexpr int kBackgroundWaitMs = 50;
constexpr std::int64_t kNtscPeriodNs = 500LL * 1000000000LL / 29913LL;
constexpr std::int64_t kPalPeriodNs = 1000000000LL / 50LL;
constexpr std::int64_t kMaxCatchupNs = 100000000LL;

struct HostPlatformState
{
    SDL_Window* window = nullptr;
    std::unique_ptr<IHostVideo> video;
    bool headless_mode = false;
    bool gpu_debug = false;
    bool fullscreen = false;
    std::optional<bool> pending_fullscreen;
    bool event_watch_installed = false;
    int win_w = kDefaultWindowWidth;
    int win_h = kDefaultWindowHeight;
    std::optional<RendererMode> renderer_override;
    std::string active_renderer;
    std::string last_init_error;
    std::string title = "PSY-Z";

    std::atomic<bool> quit_requested{false};
    std::atomic<bool> in_background{false};
    std::atomic<int> timing_reset{0};

    IEventListener* input_listener = nullptr;
};

HostPlatformState s_host;

bool ShouldSuppressDialogs() noexcept
{
    if (s_host.headless_mode)
    {
        return true;
    }
    const char* video_env = core::GetEnv(SDL_HINT_VIDEO_DRIVER);
    if (video_env != nullptr &&
        (std::string_view(video_env) == "offscreen" || std::string_view(video_env) == "dummy"))
    {
        return true;
    }
    for (const char* name :
         {"GAMESCOPE_WAYLAND_DISPLAY", "STEAM_GAMEPADUI", "SteamDeck", "SteamOS"})
    {
        const char* val = core::GetEnv(name);
        if (val != nullptr && val[0] != '\0' && std::string_view(val) != "0")
        {
            return true;
        }
    }
    const char* driver = SDL_GetCurrentVideoDriver();
    return driver != nullptr && std::string_view(driver) == "kmsdrm";
}

void ApplyFullscreenState(bool fullscreen)
{
    s_host.fullscreen = fullscreen;
    if (s_host.window == nullptr)
    {
        return;
    }
    if (!SDL_SetWindowFullscreen(s_host.window, s_host.fullscreen))
    {
        s_host.fullscreen = !s_host.fullscreen;
        return;
    }
    SDL_SyncWindow(s_host.window);
    SDL_GetWindowSizeInPixels(s_host.window, &s_host.win_w, &s_host.win_h);
    if (s_host.video)
    {
        s_host.video->OnResize(s_host.win_w, s_host.win_h);
    }
}

bool SDLCALL OnAppEvent([[maybe_unused]] void* userdata, SDL_Event* event)
{
    if (event->type == SDL_EVENT_TERMINATING)
    {
        s_host.quit_requested.store(true, std::memory_order_release);
    }
    else if (event->type == SDL_EVENT_WILL_ENTER_BACKGROUND ||
             event->type == SDL_EVENT_DID_ENTER_BACKGROUND)
    {
        s_host.in_background.store(true, std::memory_order_release);
        if (s_host.video)
        {
            s_host.video->OnLifecycle(true);
        }
    }
    else if (event->type == SDL_EVENT_DID_ENTER_FOREGROUND)
    {
        s_host.in_background.store(false, std::memory_order_release);
        if (s_host.video)
        {
            s_host.video->OnLifecycle(false);
        }
        s_host.timing_reset.store(static_cast<int>(TimingResetConsumer::Pacer) |
                                      static_cast<int>(TimingResetConsumer::Gpu),
                                  std::memory_order_release);
    }
    return true;
}

void HandleSystemEvent(const SDL_Event& event)
{
    switch (event.type)
    {
    case SDL_EVENT_QUIT:
        s_host.quit_requested.store(true, std::memory_order_release);
        break;
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        if (s_host.window != nullptr)
        {
            SDL_GetWindowSizeInPixels(s_host.window, &s_host.win_w, &s_host.win_h);
            if (s_host.video)
            {
                s_host.video->OnResize(s_host.win_w, s_host.win_h);
            }
        }
        break;
    case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
    case SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED:
        if (s_host.video)
        {
            s_host.video->OnDisplayChanged();
        }
        break;
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
        if (s_host.video)
        {
            s_host.video->OnResize(s_host.win_w, s_host.win_h);
        }
        break;
    default:
        break;
    }
}

#ifndef __ANDROID__
struct DiscDialogState
{
    std::atomic<bool> done{false};
    std::filesystem::path selected;
};

void SDLCALL OnDiscFilePicked(void* userdata, const char* const* filelist, int /*filter*/)
{
    auto* state = static_cast<DiscDialogState*>(userdata);
    if (state == nullptr)
    {
        return;
    }
    if (filelist != nullptr && filelist[0] != nullptr && filelist[0][0] != '\0')
    {
        state->selected = std::filesystem::path(filelist[0]);
    }
    state->done.store(true, std::memory_order_release);
}
#endif
}

void SetHostInputListener(IEventListener* listener) noexcept
{
    s_host.input_listener = listener;
}

void RemoveHostInputListener(const IEventListener* listener) noexcept
{
    if (s_host.input_listener == listener)
    {
        s_host.input_listener = nullptr;
    }
}

void PollHostEvents()
{
    SDL_Event event{};
    while (SDL_PollEvent(&event))
    {
        HandleSystemEvent(event);
        if (s_host.input_listener != nullptr)
        {
            s_host.input_listener->OnEvent(event);
        }
    }
}

void DisableBrokenLinuxHidapiDrivers() noexcept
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

IHostVideo& HostVideo() noexcept
{
    return *s_host.video;
}

void SetRendererPreference(RendererMode mode) noexcept
{
    s_host.renderer_override = mode;
}

void ClearRendererPreference() noexcept
{
    s_host.renderer_override.reset();
}

void SetGpuDebug(bool enabled) noexcept
{
    s_host.gpu_debug = enabled;
}

std::string_view ActiveRendererName() noexcept
{
    return s_host.active_renderer;
}

bool InitHostPlatform()
{
    if (s_host.video)
    {
        return true;
    }
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");
    DisableBrokenLinuxHidapiDrivers();
    if (!SDL_Init(SDL_INIT_VIDEO))
    {
        const char* err = SDL_GetError();
        core::Log::Error("psyz", "SDL_Init: {}", err);
        s_host.last_init_error = std::format("Video subsystem failed to start ({}).", err);
        return false;
    }
    if (s_host.window != nullptr)
    {
        SDL_DestroyWindow(s_host.window);
        s_host.window = nullptr;
    }
    if (!s_host.headless_mode)
    {
        s_host.window =
            SDL_CreateWindow(s_host.title.c_str(), kDefaultWindowWidth, kDefaultWindowHeight,
                             SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
        if (s_host.window == nullptr)
        {
            const char* err = SDL_GetError();
            core::Log::Error("psyz", "SDL_CreateWindow: {}", err);
            s_host.last_init_error = std::format("Could not create game window ({}).", err);
            return false;
        }
        SDL_SyncWindow(s_host.window);
        SDL_GetWindowSizeInPixels(s_host.window, &s_host.win_w, &s_host.win_h);
    }

    RendererMode mode = RendererMode::Auto;
    if (s_host.renderer_override.has_value())
    {
        mode = *s_host.renderer_override;
    }
    else if (const char* setting = core::GetEnv("BOF3_RENDERER");
             setting != nullptr && setting[0] != '\0' && !ParseRendererMode(setting, mode))
    {
        s_host.last_init_error = "BOF3_RENDERER must be auto, vulkan, opengles or software.";
        return false;
    }

    s_host.active_renderer.clear();
    s_host.last_init_error.clear();
    s_host.video = host::CreateVideoBackend(
        {s_host.window, s_host.headless_mode, s_host.gpu_debug, mode}, s_host.last_init_error);
    if (!s_host.video)
    {
        return false;
    }
    s_host.active_renderer = std::string(s_host.video->RendererName());
    if (psx::ActiveVideo() == nullptr)
    {
        psx::SetActiveVideo(&HostVideo());
    }
    s_host.event_watch_installed = SDL_AddEventWatch(OnAppEvent, nullptr);
    if (s_host.window != nullptr)
    {
        SDL_GetWindowSizeInPixels(s_host.window, &s_host.win_w, &s_host.win_h);
        s_host.video->OnResize(s_host.win_w, s_host.win_h);
    }
    if (s_host.pending_fullscreen.value_or(s_host.fullscreen))
    {
        s_host.pending_fullscreen.reset();
        ApplyFullscreenState(true);
    }
    return true;
}

std::string_view LastHostInitError() noexcept
{
    return s_host.last_init_error;
}

void ShowHostErrorDialog(std::string_view title, std::string_view message)
{
    core::Log::Error("platform", "{}: {}", title, message);
    if (ShouldSuppressDialogs())
    {
        return;
    }
    const std::string title_str(title);
    const std::string msg_str(message);
    (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title_str.c_str(), msg_str.c_str(),
                                   s_host.window);
}

std::filesystem::path PickDiscFileDialog(std::string_view title)
{
#ifdef __ANDROID__
    (void)title;
    return {};
#else
    (void)title;
    if (ShouldSuppressDialogs() ||
        (SDL_WasInit(SDL_INIT_VIDEO) == 0U && !SDL_InitSubSystem(SDL_INIT_VIDEO)))
    {
        return {};
    }
    static constexpr std::array<SDL_DialogFileFilter, 2> kFilters = {{
        {"PlayStation disc", "cue;bin"},
        {"All files", "*"},
    }};
    DiscDialogState state{};
    SDL_ShowOpenFileDialog(OnDiscFilePicked, &state, s_host.window, kFilters.data(),
                           static_cast<int>(kFilters.size()), nullptr, false);
    while (!state.done.load(std::memory_order_acquire))
    {
        SDL_Event event{};
        if (SDL_WaitEventTimeout(&event, kBackgroundWaitMs) && event.type == SDL_EVENT_QUIT)
        {
            return {};
        }
    }
    return state.selected;
#endif
}

void ShutdownHostPlatform()
{
    if (s_host.event_watch_installed)
    {
        SDL_RemoveEventWatch(OnAppEvent, nullptr);
        s_host.event_watch_installed = false;
    }
    if (psx::ActiveVideo() == s_host.video.get())
    {
        psx::SetActiveVideo(nullptr);
    }
    s_host.video.reset();
    if (s_host.window != nullptr)
    {
        SDL_DestroyWindow(s_host.window);
        s_host.window = nullptr;
    }
    SDL_Quit();
    s_host.active_renderer.clear();
    s_host.last_init_error.clear();
}

bool IsHostInBackground() noexcept
{
    return s_host.in_background.load(std::memory_order_acquire);
}

bool ConsumeHostTimingReset(TimingResetConsumer consumer) noexcept
{
    const int bit = static_cast<int>(consumer);
    return (s_host.timing_reset.fetch_and(~bit, std::memory_order_acq_rel) & bit) != 0;
}

void ApplyPendingHostFullscreen()
{
    if (!s_host.pending_fullscreen)
    {
        return;
    }
    const bool target = *std::exchange(s_host.pending_fullscreen, std::nullopt);
    if (target == s_host.fullscreen)
    {
        return;
    }
    if (s_host.video)
    {
        s_host.video->OnBeforeSurfaceChange();
    }
    ApplyFullscreenState(target);
}

void SetHeadlessMode(bool headless)
{
    s_host.headless_mode = headless;
}

void SetFullscreen(bool fullscreen)
{
    if (fullscreen != s_host.fullscreen || s_host.pending_fullscreen.has_value())
    {
        s_host.pending_fullscreen = fullscreen;
    }
}

void ToggleFullscreen()
{
    SetFullscreen(!s_host.pending_fullscreen.value_or(s_host.fullscreen));
}

bool IsWindowFocused()
{
    return s_host.window == nullptr ||
           (SDL_GetWindowFlags(s_host.window) & SDL_WINDOW_INPUT_FOCUS) != 0U;
}

bool QuitRequested()
{
    return s_host.quit_requested.load(std::memory_order_acquire);
}

void RequestQuit()
{
    s_host.quit_requested.store(true, std::memory_order_release);
}

void SetWindowTitle(const char* title)
{
    if (title == nullptr)
    {
        return;
    }
    s_host.title = title;
    if (s_host.window != nullptr)
    {
        SDL_SetWindowTitle(s_host.window, s_host.title.c_str());
    }
}

std::filesystem::path ExecutableDir()
{
#ifdef __ANDROID__
    const char* base = SDL_GetAndroidInternalStoragePath();
#else
    const char* base = SDL_GetBasePath();
#endif
    return base != nullptr ? std::filesystem::path(base) : std::filesystem::path{};
}

std::filesystem::path ResolveConfigDir(std::string_view config_name, std::string_view extra_marker)
{
    std::error_code ec;
    std::filesystem::path exe_dir = ExecutableDir();
    if (!exe_dir.empty() &&
        (std::filesystem::exists(exe_dir / "portable.txt", ec) ||
         std::filesystem::exists(exe_dir / std::format("{}.toml", config_name), ec) ||
         (!extra_marker.empty() && std::filesystem::exists(exe_dir / extra_marker, ec))))
    {
        return exe_dir;
    }
    const std::string pref_app = std::format("{}-port", config_name);
    char* pref = SDL_GetPrefPath("", pref_app.c_str());
    std::filesystem::path out =
        pref != nullptr ? std::filesystem::path(pref) : std::filesystem::path{};
    SDL_free(pref);
    return out;
}

PacedLoop::PacedLoop(bool is_pal) noexcept : m_prev_clock_tp(std::chrono::steady_clock::now())
{
    (void)is_pal;
}

void PacedLoop::ResetClock() noexcept
{
    m_accum_ns = 0;
    m_first_frame = true;
    m_prev_clock_tp = std::chrono::steady_clock::now();
}

PacedPlan PacedLoop::BeginTick(unsigned speed)
{
    PacedPlan out{};
    if (IsHostInBackground() || m_paused)
    {
        (void)SDL_WaitEventTimeout(nullptr, kBackgroundWaitMs);
        ResetClock();
        out.slept = true;
        return out;
    }
    if (ConsumeHostTimingReset(TimingResetConsumer::Pacer))
    {
        ResetClock();
    }
    out.period_ns = psx::IsPalVideoMode() ? kPalPeriodNs : kNtscPeriodNs;
    out.sim_start = std::chrono::steady_clock::now();
    const std::int64_t dt_ns =
        m_first_frame
            ? out.period_ns
            : std::chrono::duration_cast<std::chrono::nanoseconds>(out.sim_start - m_prev_clock_tp)
                  .count();
    m_prev_clock_tp = out.sim_start;
    m_first_frame = false;

    m_accum_ns = std::min(m_accum_ns + std::max<std::int64_t>(0, dt_ns), kMaxCatchupNs);
    if (m_accum_ns >= out.period_ns)
    {
        m_accum_ns %= out.period_ns;
        out.vblanks = std::min(std::max(1U, speed), kMaxBatchVBlanks);
        out.time_to_next_ns = out.period_ns - m_accum_ns;
    }
    else
    {
        out.time_to_next_ns = out.period_ns - m_accum_ns;
        if (out.time_to_next_ns > 0)
        {
            SDL_DelayPrecise(static_cast<Uint64>(out.time_to_next_ns));
        }
        out.slept = true;
    }
    BOF3_TRACE_EVENT("plan", "speed={} vblanks={} slept={} dt_ns={}", speed, out.vblanks,
                     out.slept ? 1 : 0, dt_ns);
    return out;
}

void PacedLoop::EndTick(IHostVideo& video, const PacedPlan& plan, bool flush)
{
    video.Present(flush);
    const auto spent_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                              std::chrono::steady_clock::now() - plan.sim_start)
                              .count();
    const auto sleep_ns =
        std::clamp<std::int64_t>(plan.time_to_next_ns - spent_ns, 0, plan.period_ns);
    if (sleep_ns > 0)
    {
        SDL_DelayPrecise(static_cast<Uint64>(sleep_ns));
    }
    if (core::Trace::Get().Enabled())
    {
        const auto total_ms = std::chrono::duration<double, std::milli>(
                                  std::chrono::steady_clock::now() - plan.sim_start)
                                  .count();
        BOF3_TRACE_EVENT("tick_end", "vblanks={} total_ms={:.3f}", plan.vblanks, total_ms);
    }
}

}
