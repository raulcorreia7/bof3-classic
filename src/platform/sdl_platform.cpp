#include "platform/sdl_platform.h"

#include "base/log.h"
#include "base/os.h"
#include "console/gpu/video.h"
#include "platform/audio/audio_out.h"
#include "platform/input/pad_input.h"
#include "platform/video/sdl_video_internal.h"
#include "platform/video/video.h"
#ifdef __ANDROID__
  #include <SDL3/SDL_system.h>
#endif
#include <SDL3/SDL.h>
#include <SDL3/SDL_dialog.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace host
{
bool RequestsQuit(const SDL_Event& event) noexcept
{
    if (event.type != SDL_EVENT_KEY_DOWN || event.key.repeat)
    {
        return event.type == SDL_EVENT_QUIT;
    }
    return (event.key.key == SDLK_Q && (event.key.mod & SDL_KMOD_CTRL) != 0U) ||
           (event.key.key == SDLK_F4 && (event.key.mod & SDL_KMOD_ALT) != 0U);
}

namespace
{
constexpr int kPlatformWindowWidth = 1280;
constexpr int kPlatformWindowHeight = 960;
#ifndef __ANDROID__
constexpr int kPlatformDialogWaitMs = 50;
#endif

bool ShouldSuppressPlatformDialogs() noexcept
{
#ifdef __ANDROID__
    return true;
#else
    const auto is_headless = [](const char* driver) noexcept
    {
        if (driver == nullptr)
        {
            return false;
        }
        const std::string_view v(driver);
        return v == "offscreen" || v == "dummy" || v == "kmsdrm";
    };
    if (is_headless(core::GetEnv(SDL_HINT_VIDEO_DRIVER)) ||
        is_headless(SDL_GetCurrentVideoDriver()))
    {
        return true;
    }
    return std::ranges::any_of(
        std::array{"GAMESCOPE_WAYLAND_DISPLAY", "STEAM_GAMEPADUI", "SteamDeck", "SteamOS"},
        [](const char* name) noexcept
        {
            const char* val = core::GetEnv(name);
            return val != nullptr && val[0] != '\0' && std::string_view(val) != "0";
        });
#endif
}

#ifndef __ANDROID__
struct PlatformDiscDialogState
{
    std::atomic<bool> done{false};
    std::atomic<bool> abandoned{false};
    std::filesystem::path selected;
};

void SDLCALL OnPlatformDiscFilePicked(void* userdata, const char* const* filelist, int /*filter*/)
{
    std::unique_ptr<std::shared_ptr<PlatformDiscDialogState>> holder(
        static_cast<std::shared_ptr<PlatformDiscDialogState>*>(userdata));
    if (!holder || !(*holder))
    {
        return;
    }
    const std::shared_ptr<PlatformDiscDialogState>& state = *holder;
    if (state->abandoned.load(std::memory_order_acquire))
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

class SdlPlatform final : public IPlatform
{
public:
    SdlPlatform() = default;

    ~SdlPlatform() override
    {
        if (m_event_watch_installed)
        {
            SDL_RemoveEventWatch(OnAppEvent, this);
        }
        m_audio.Close();
        m_pad.reset();
        if (m_video && psx::ActiveVideo() == m_video.get())
        {
            psx::SetActiveVideo(nullptr);
        }
        m_video.reset();
        if (m_window != nullptr)
        {
            SDL_DestroyWindow(m_window);
        }
        if (m_sdl_initialized)
        {
            SDL_Quit();
        }
    }

    SdlPlatform(const SdlPlatform&) = delete;
    SdlPlatform& operator=(const SdlPlatform&) = delete;

    [[nodiscard]] bool Init(const PlatformConfig& cfg, std::string& error_out)
    {
        error_out.clear();
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");

        if (!SDL_Init(SDL_INIT_VIDEO))
        {
            const char* err = SDL_GetError();
            core::Log::Error("platform", "SDL_Init: {}", err);
            error_out = std::format("Video subsystem failed to start ({}).", err);
            return false;
        }
        m_sdl_initialized = true;

        RendererMode mode = cfg.renderer;
        if (mode == RendererMode::Auto)
        {
            if (const char* setting = core::GetEnv("BOF3_RENDERER");
                setting != nullptr && setting[0] != '\0' && !ParseRendererMode(setting, mode))
            {
                error_out = "BOF3_RENDERER must be auto, vulkan, opengles or software.";
                return false;
            }
        }

        const std::string title = cfg.title.empty() ? std::string("Breath of Fire III") : cfg.title;
        m_window = SDL_CreateWindow(title.c_str(), kPlatformWindowWidth, kPlatformWindowHeight,
                                    SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
        if (m_window == nullptr)
        {
            const char* err = SDL_GetError();
            core::Log::Error("platform", "SDL_CreateWindow: {}", err);
            error_out = std::format("Could not create game window ({}).", err);
            return false;
        }
        SDL_SyncWindow(m_window);

        m_video = CreateSdlHostVideo(
            {.window = m_window, .requested = mode, .gpu_debug = cfg.gpu_debug}, error_out);
        if (!m_video)
        {
            return false;
        }

        psx::SetActiveVideo(m_video.get());
        m_pad.emplace(cfg.pad);
        (void)m_audio.Open();
        m_event_watch_installed = SDL_AddEventWatch(OnAppEvent, this);
        if (cfg.fullscreen)
        {
            ApplyFullscreen(true);
        }
        return true;
    }

    [[nodiscard]] psx::IVideo& Video() noexcept override { return *m_video; }

    [[nodiscard]] bool PumpFrame() override
    {
        bool toggle_fullscreen = false;
        SDL_Event event{};
        while (SDL_PollEvent(&event))
        {
            if (RequestsQuit(event))
            {
                m_quit_requested.store(true, std::memory_order_release);
            }
            else if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat &&
                     (event.key.key == SDLK_F11 ||
                      ((event.key.mod & SDL_KMOD_ALT) != 0U && event.key.key == SDLK_RETURN)))
            {
                toggle_fullscreen = !toggle_fullscreen;
            }
            if (m_pad)
            {
                m_pad->OnEvent(event);
            }
        }
        if (toggle_fullscreen)
        {
            ApplyFullscreen(!m_fullscreen);
        }
        return !m_quit_requested.load(std::memory_order_acquire) &&
               !(m_video && m_video->NeedsQuit());
    }

    [[nodiscard]] std::uint16_t PollPad1() override
    {
        if (m_window != nullptr && (SDL_GetWindowFlags(m_window) & SDL_WINDOW_INPUT_FOCUS) == 0U)
        {
            return 0U;
        }
        return m_pad ? m_pad->PollPort1() : 0U;
    }

    void PushAudio(std::span<const std::int16_t> stereo_s16) override
    {
        m_audio.PushSamples(stereo_s16);
    }

    void Present(bool flush = true) override
    {
        if (m_video)
        {
            m_video->Present(flush);
        }
    }

    [[nodiscard]] std::string_view RendererName() const noexcept override
    {
        return m_video ? m_video->RendererName() : std::string_view{};
    }

    [[nodiscard]] bool IsDriverVsyncActive() const noexcept override
    {
        return m_video && m_video->IsDriverVsyncActive();
    }

    [[nodiscard]] bool IsPaused() const noexcept override
    {
        return m_in_background.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool ConsumeClockReset() noexcept override
    {
        return m_clock_reset.exchange(false, std::memory_order_acq_rel);
    }

    void SleepNs(std::int64_t ns) noexcept override
    {
        if (ns > 0)
        {
            SDL_DelayPrecise(static_cast<Uint64>(ns));
        }
    }

private:
    static bool SDLCALL OnAppEvent(void* userdata, SDL_Event* event)
    {
        if (userdata != nullptr && event != nullptr)
        {
            static_cast<SdlPlatform*>(userdata)->HandleAppEvent(*event);
        }
        return true;
    }

    void HandleAppEvent(const SDL_Event& event)
    {
        const auto set_surface = [this](bool restored)
        {
            if (m_video)
            {
                if (restored)
                {
                    m_video->OnSurfaceRestored();
                }
                else
                {
                    m_video->OnSurfaceLost();
                }
            }
        };
        switch (event.type)
        {
        case SDL_EVENT_TERMINATING:
            m_quit_requested.store(true, std::memory_order_release);
            m_audio.SetPaused(true);
            break;
        case SDL_EVENT_WILL_ENTER_BACKGROUND:
        case SDL_EVENT_DID_ENTER_BACKGROUND:
            if (!m_in_background.exchange(true, std::memory_order_acq_rel))
            {
                set_surface(false);
                m_audio.SetPaused(true);
            }
            break;
        case SDL_EVENT_DID_ENTER_FOREGROUND:
            m_in_background.store(false, std::memory_order_release);
            set_surface(true);
            m_audio.SetPaused(false);
            m_clock_reset.store(true, std::memory_order_release);
            break;
        case SDL_EVENT_RENDER_DEVICE_LOST:
            set_surface(false);
            break;
        case SDL_EVENT_RENDER_TARGETS_RESET:
        case SDL_EVENT_RENDER_DEVICE_RESET:
            set_surface(true);
            m_clock_reset.store(true, std::memory_order_release);
            break;
        default:
            break;
        }
    }

    void ApplyFullscreen(bool fullscreen)
    {
        if (m_window != nullptr && SDL_SetWindowFullscreen(m_window, fullscreen))
        {
            m_fullscreen = fullscreen;
            SDL_SyncWindow(m_window);
        }
    }

    SDL_Window* m_window = nullptr;
    std::unique_ptr<IHostVideo> m_video;
    AudioOut m_audio;
    std::optional<PadInput> m_pad;
    bool m_sdl_initialized = false;
    bool m_event_watch_installed = false;
    bool m_fullscreen = false;

    std::atomic<bool> m_quit_requested{false};
    std::atomic<bool> m_in_background{false};
    std::atomic<bool> m_clock_reset{false};
};

}

std::unique_ptr<IPlatform> CreateSdlPlatform(const PlatformConfig& cfg, std::string& error_out)
{
    auto platform = std::make_unique<SdlPlatform>();
    return platform->Init(cfg, error_out) ? std::move(platform) : nullptr;
}

void ShowErrorDialog(std::string_view title, std::string_view message)
{
    core::Log::Error("platform", "{}: {}", title, message);
    if (ShouldSuppressPlatformDialogs())
    {
        return;
    }
    const std::string title_str(title);
    const std::string msg_str(message);
    (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title_str.c_str(), msg_str.c_str(),
                                   nullptr);
}

std::filesystem::path PickDiscDialog(std::string_view title)
{
#ifdef __ANDROID__
    (void)title;
    return {};
#else
    if (ShouldSuppressPlatformDialogs())
    {
        return {};
    }
    const bool initialized_here = SDL_WasInit(SDL_INIT_VIDEO) == 0U;
    if (initialized_here && !SDL_InitSubSystem(SDL_INIT_VIDEO))
    {
        return {};
    }
    static constexpr std::array<SDL_DialogFileFilter, 2> kFilters = {{
        {"PlayStation disc", "cue;bin"},
        {"All files", "*"},
    }};
    auto state = std::make_shared<PlatformDiscDialogState>();
    auto* callback_state = new std::shared_ptr<PlatformDiscDialogState>(state);
    if (const SDL_PropertiesID props = SDL_CreateProperties(); props != 0U)
    {
        SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_FILTERS_POINTER,
                               const_cast<SDL_DialogFileFilter*>(kFilters.data()));
        SDL_SetNumberProperty(props, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER,
                              static_cast<Sint64>(kFilters.size()));
        SDL_SetBooleanProperty(props, SDL_PROP_FILE_DIALOG_MANY_BOOLEAN, false);
        if (!title.empty())
        {
            const std::string title_str(title);
            SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_TITLE_STRING, title_str.c_str());
        }
        SDL_ShowFileDialogWithProperties(SDL_FILEDIALOG_OPENFILE, OnPlatformDiscFilePicked,
                                         callback_state, props);
        SDL_DestroyProperties(props);
    }
    else
    {
        SDL_ShowOpenFileDialog(OnPlatformDiscFilePicked, callback_state, nullptr, kFilters.data(),
                               static_cast<int>(kFilters.size()), nullptr, false);
    }
    bool aborted = false;
    while (!state->done.load(std::memory_order_acquire) && !aborted)
    {
        SDL_Event event{};
        aborted =
            SDL_WaitEventTimeout(&event, kPlatformDialogWaitMs) && event.type == SDL_EVENT_QUIT;
    }
    if (aborted)
    {
        state->abandoned.store(true, std::memory_order_release);
    }
    if (initialized_here)
    {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
    return aborted ? std::filesystem::path{} : std::move(state->selected);
#endif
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

std::filesystem::path ResolveConfigDir(std::string_view config_name)
{
    std::error_code ec;
    std::filesystem::path exe_dir = ExecutableDir();
    if (!exe_dir.empty() && (std::filesystem::exists(exe_dir / "portable.txt", ec) ||
                             std::filesystem::exists(exe_dir / "classic.cfg", ec)))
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

}
