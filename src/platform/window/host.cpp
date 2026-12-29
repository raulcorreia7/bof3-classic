#include "platform/window/host.h"

#include "base/log.h"
#include "base/os.h"
#include "base/raii.h"
#include "base/trace.h"
#include "console/backend.h"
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
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace host
{
namespace
{
constexpr int kDefaultWindowWidth = 1280;
constexpr int kDefaultWindowHeight = 960;
constexpr std::size_t kTitleCapacity = 256U;
constexpr int kBackgroundWaitMs = 50;
constexpr std::int64_t kNtscPeriodNs = 500LL * 1000000000LL / 29913LL;
constexpr std::int64_t kPalPeriodNs = 1000000000LL / 50LL;
constexpr std::int64_t kMaxCatchupNs = 100000000LL;

struct WindowDeleter
{
    void operator()(SDL_Window* ptr) const noexcept
    {
        if (ptr != nullptr)
        {
            SDL_DestroyWindow(ptr);
        }
    }
};

struct SdlFreeDeleter
{
    void operator()(char* ptr) const noexcept { SDL_free(ptr); }
};

using UniqueWindow = core::UniqueHandle<SDL_Window, WindowDeleter>;

struct HostPlatformState
{
    UniqueWindow window;
    std::unique_ptr<IHostVideo> video;
    bool initialized = false;
    bool init_ok = false;
    bool headless_mode = false;
    bool gpu_debug = false;
    bool window_visible = false;
    bool fullscreen = false;
    bool pending_fullscreen = false;
    bool fullscreen_dirty = false;
    bool event_watch_installed = false;
    int win_w = kDefaultWindowWidth;
    int win_h = kDefaultWindowHeight;
    std::optional<RendererMode> renderer_override;
    std::string active_renderer;
    std::string last_init_error;
    std::array<char, kTitleCapacity> title{"PSY-Z"};

    SDL_AtomicInt quit_requested{0};
    SDL_AtomicInt in_background{0};
    SDL_AtomicInt timing_reset{0};

    IEventListener* input_listener = nullptr;
};

HostPlatformState s_host;

bool EnvFlagTruthy(const char* name) noexcept
{
    const char* value = core::GetEnv(name);
    return value != nullptr && value[0] != '\0' && std::string_view(value) != "0";
}

bool IsWindowlessVideoDriver() noexcept
{
    const char* driver = core::GetEnv(SDL_HINT_VIDEO_DRIVER);
    return driver != nullptr &&
           (std::string_view(driver) == "offscreen" || std::string_view(driver) == "dummy");
}

bool IsHandheldOrGamescopeSession() noexcept
{
    if (EnvFlagTruthy("GAMESCOPE_WAYLAND_DISPLAY") || EnvFlagTruthy("STEAM_GAMEPADUI") ||
        EnvFlagTruthy("SteamDeck") || EnvFlagTruthy("SteamOS"))
    {
        return true;
    }
    const char* driver = SDL_GetCurrentVideoDriver();
    return driver != nullptr && std::string_view(driver) == "kmsdrm";
}

void ApplyFullscreenState(bool fullscreen)
{
    s_host.fullscreen = fullscreen;
    if (!s_host.window)
    {
        return;
    }
    if (!SDL_SetWindowFullscreen(s_host.window.get(), s_host.fullscreen))
    {
        s_host.fullscreen = !s_host.fullscreen;
        return;
    }
    SDL_SyncWindow(s_host.window.get());
    SDL_GetWindowSizeInPixels(s_host.window.get(), &s_host.win_w, &s_host.win_h);
    if (s_host.video)
    {
        s_host.video->OnResize(s_host.win_w, s_host.win_h);
    }
}

bool SDLCALL OnAppEvent([[maybe_unused]] void* userdata, SDL_Event* event)
{
    if (event->type == SDL_EVENT_TERMINATING)
    {
        SDL_SetAtomicInt(&s_host.quit_requested, 1);
    }
    else if (event->type == SDL_EVENT_WILL_ENTER_BACKGROUND ||
             event->type == SDL_EVENT_DID_ENTER_BACKGROUND)
    {
        SDL_SetAtomicInt(&s_host.in_background, 1);
        if (s_host.video)
        {
            s_host.video->OnLifecycle(true);
        }
    }
    else if (event->type == SDL_EVENT_DID_ENTER_FOREGROUND)
    {
        SDL_SetAtomicInt(&s_host.in_background, 0);
        if (s_host.video)
        {
            s_host.video->OnLifecycle(false);
        }
        SDL_SetAtomicInt(&s_host.timing_reset, static_cast<int>(TimingResetConsumer::Pacer) |
                                                   static_cast<int>(TimingResetConsumer::Gpu));
    }
    return true;
}

void HandleSystemEvent(const SDL_Event& event)
{
    switch (event.type)
    {
    case SDL_EVENT_QUIT:
        SDL_SetAtomicInt(&s_host.quit_requested, 1);
        break;
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        if (s_host.window)
        {
            SDL_GetWindowSizeInPixels(s_host.window.get(), &s_host.win_w, &s_host.win_h);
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

RendererMode ResolveRequestedRenderer(bool& valid)
{
    valid = true;
    if (s_host.renderer_override.has_value())
    {
        return *s_host.renderer_override;
    }
    const char* setting = core::GetEnv("BOF3_RENDERER");
    if (setting == nullptr || setting[0] == '\0')
    {
        return RendererMode::Auto;
    }
    RendererMode mode = RendererMode::Auto;
    if (!ParseRendererMode(setting, mode))
    {
        s_host.last_init_error = "BOF3_RENDERER must be auto, vulkan, opengles or software.";
        valid = false;
        return RendererMode::Auto;
    }
    return mode;
}

bool InitWindow(bool headless)
{
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");
    DisableBrokenLinuxHidapiDrivers();
    if (!SDL_Init(SDL_INIT_VIDEO))
    {
        const char* err = SDL_GetError();
        core::Log::Error("psyz", "SDL_Init: {}", err);
        s_host.last_init_error = std::format("Video subsystem failed to start ({}).", err);
        return false;
    }
    if (headless)
    {
        s_host.window.reset();
        s_host.window_visible = false;
        return true;
    }
    s_host.window.reset(SDL_CreateWindow(s_host.title.data(), kDefaultWindowWidth,
                                         kDefaultWindowHeight,
                                         SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY));
    if (!s_host.window)
    {
        const char* err = SDL_GetError();
        core::Log::Error("psyz", "SDL_CreateWindow: {}", err);
        s_host.last_init_error = std::format("Could not create game window ({}).", err);
        return false;
    }
    SDL_SyncWindow(s_host.window.get());
    SDL_GetWindowSizeInPixels(s_host.window.get(), &s_host.win_w, &s_host.win_h);
    s_host.window_visible = true;
    return true;
}

void SleepPacedNs(std::int64_t sleep_ns) noexcept
{
    if (sleep_ns > 0)
    {
        SDL_DelayPrecise(static_cast<Uint64>(sleep_ns));
    }
}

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
    if (s_host.initialized)
    {
        return s_host.init_ok;
    }
    s_host.initialized = true;
    if (!InitWindow(s_host.headless_mode))
    {
        return false;
    }
    bool valid = true;
    const RendererMode mode = ResolveRequestedRenderer(valid);
    if (!valid)
    {
        return false;
    }
    s_host.active_renderer.clear();
    s_host.last_init_error.clear();
    s_host.video = host::CreateVideoBackend(
        {s_host.window.get(), s_host.headless_mode, s_host.gpu_debug, mode},
        s_host.last_init_error);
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
    s_host.init_ok = true;
    if (s_host.window)
    {
        SDL_GetWindowSizeInPixels(s_host.window.get(), &s_host.win_w, &s_host.win_h);
        s_host.video->OnResize(s_host.win_w, s_host.win_h);
    }
    if (s_host.pending_fullscreen || s_host.fullscreen)
    {
        s_host.fullscreen_dirty = false;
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
    if (s_host.headless_mode || IsWindowlessVideoDriver() || IsHandheldOrGamescopeSession())
    {
        return;
    }
    const std::string title_str(title);
    const std::string msg_str(message);
    (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title_str.c_str(), msg_str.c_str(),
                                   s_host.window.get());
}

std::filesystem::path PickDiscFileDialog(std::string_view title)
{
#ifdef __ANDROID__
    (void)title;
    return {};
#else
    if (s_host.headless_mode || IsWindowlessVideoDriver() || IsHandheldOrGamescopeSession())
    {
        return {};
    }
    if (SDL_WasInit(SDL_INIT_VIDEO) == 0U && !SDL_InitSubSystem(SDL_INIT_VIDEO))
    {
        return {};
    }
    static constexpr std::array<SDL_DialogFileFilter, 2> kFilters = {{
        {"PlayStation disc", "cue;bin"},
        {"All files", "*"},
    }};
    (void)title;
    DiscDialogState state{};
    SDL_ShowOpenFileDialog(OnDiscFilePicked, &state, s_host.window.get(), kFilters.data(),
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
    s_host.window.reset();
    s_host.window_visible = false;
    SDL_Quit();
    s_host.initialized = false;
    s_host.init_ok = false;
    s_host.active_renderer.clear();
    s_host.last_init_error.clear();
}

bool IsHostWindowVisible() noexcept
{
    return s_host.window_visible;
}

bool IsHostInBackground() noexcept
{
    return SDL_GetAtomicInt(&s_host.in_background) != 0;
}

bool ConsumeHostTimingReset(TimingResetConsumer consumer) noexcept
{
    const int bit = static_cast<int>(consumer);
    int cur = SDL_GetAtomicInt(&s_host.timing_reset);
    while ((cur & bit) != 0)
    {
        if (SDL_CompareAndSwapAtomicInt(&s_host.timing_reset, cur, cur & ~bit))
        {
            return true;
        }
        cur = SDL_GetAtomicInt(&s_host.timing_reset);
    }
    return false;
}

void ApplyPendingHostFullscreen()
{
    if (!s_host.fullscreen_dirty)
    {
        return;
    }
    s_host.fullscreen_dirty = false;
    if (s_host.pending_fullscreen == s_host.fullscreen)
    {
        return;
    }
    if (s_host.video)
    {
        s_host.video->OnBeforeSurfaceChange();
    }
    ApplyFullscreenState(s_host.pending_fullscreen);
}

void SetHeadlessMode(bool headless)
{
    s_host.headless_mode = headless;
}

void SetFullscreen(bool fullscreen)
{
    if (fullscreen == s_host.pending_fullscreen && !s_host.fullscreen_dirty)
    {
        return;
    }
    s_host.pending_fullscreen = fullscreen;
    s_host.fullscreen_dirty = true;
}

void ToggleFullscreen()
{
    const bool current = s_host.fullscreen_dirty ? s_host.pending_fullscreen : s_host.fullscreen;
    SetFullscreen(!current);
}

bool IsWindowFocused()
{
    if (!s_host.window)
    {
        return true;
    }
    return (SDL_GetWindowFlags(s_host.window.get()) & SDL_WINDOW_INPUT_FOCUS) != 0U;
}

bool QuitRequested()
{
    return SDL_GetAtomicInt(&s_host.quit_requested) != 0;
}

void RequestQuit()
{
    SDL_SetAtomicInt(&s_host.quit_requested, 1);
}

void SetWindowTitle(const char* title)
{
    if (title == nullptr)
    {
        return;
    }
    std::strncpy(s_host.title.data(), title, s_host.title.size() - 1U);
    s_host.title.back() = '\0';
    if (s_host.window)
    {
        SDL_SetWindowTitle(s_host.window.get(), s_host.title.data());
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
    const core::UniqueHandle<char, SdlFreeDeleter> pref(SDL_GetPrefPath("", pref_app.c_str()));
    return pref ? std::filesystem::path(pref.get()) : std::filesystem::path{};
}

PacedLoop::PacedLoop(bool is_pal) noexcept
    : m_is_pal(is_pal), m_prev_clock_tp(std::chrono::steady_clock::now())
{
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
    m_is_pal = psx::IsPalVideoMode();
    out.period_ns = m_is_pal ? kPalPeriodNs : kNtscPeriodNs;
    out.sim_start = std::chrono::steady_clock::now();
    const std::int64_t dt_ns =
        m_first_frame
            ? out.period_ns
            : std::chrono::duration_cast<std::chrono::nanoseconds>(out.sim_start - m_prev_clock_tp)
                  .count();
    m_prev_clock_tp = out.sim_start;
    m_first_frame = false;

    m_accum_ns = std::min(m_accum_ns + std::max<std::int64_t>(0, dt_ns), kMaxCatchupNs);
    const unsigned mult = std::max(1U, speed);
    if (m_accum_ns >= out.period_ns)
    {
        m_accum_ns %= out.period_ns;
        out.vblanks = std::min(mult, kMaxBatchVBlanks);
        out.time_to_next_ns = out.period_ns - m_accum_ns;
    }
    else
    {
        out.time_to_next_ns = out.period_ns - m_accum_ns;
        SleepPacedNs(out.time_to_next_ns);
        out.slept = true;
    }
    BOF3_TRACE_EVENT("plan", "speed={} vblanks={} slept={} dt_ns={}", speed, out.vblanks,
                     out.slept ? 1 : 0, dt_ns);
    return out;
}

void PacedLoop::EndTick(IHostVideo& video, const PacedPlan& plan, bool flush)
{
    video.Present(flush);
    const auto after_tp = std::chrono::steady_clock::now();
    const auto spent_ns =
        std::chrono::duration_cast<std::chrono::nanoseconds>(after_tp - plan.sim_start).count();
    const auto sleep_ns =
        std::clamp<std::int64_t>(plan.time_to_next_ns - spent_ns, 0, plan.period_ns);
    SleepPacedNs(sleep_ns);
    if (core::Trace::Get().Enabled())
    {
        const auto total_ms = std::chrono::duration<double, std::milli>(
                                  std::chrono::steady_clock::now() - plan.sim_start)
                                  .count();
        BOF3_TRACE_EVENT("tick_end", "vblanks={} total_ms={:.3f}", plan.vblanks, total_ms);
    }
}

}
