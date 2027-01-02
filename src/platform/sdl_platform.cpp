#include "platform/sdl_platform.h"

#include "base/log.h"
#include "base/os.h"
#include "console/gpu/video.h"
#include "platform/audio/out.h"
#include "platform/input/pad_input.h"
#include "platform/platform.h"
#include "platform/video/sdl_video_internal.h"
#include "platform/video/video.h"
#ifdef __ANDROID__
  #include <SDL3/SDL_system.h>
#endif
#include <SDL3/SDL_dialog.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <expected>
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
constexpr int platform_window_width = 1280;
constexpr int platform_window_height = 960;
#ifndef __ANDROID__
constexpr int platform_dialog_wait_ms = 50;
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

class SdlPlatform final : public Platform
{
public:
    SdlPlatform() = default;

    ~SdlPlatform() override
    {
        if (event_watch_installed_)
        {
            SDL_RemoveEventWatch(OnAppEvent, this);
        }
        audio_.Close();
        pad_.reset();
        if (video_ && psx::ActiveVideo() == video_.get())
        {
            psx::SetActiveVideo(nullptr);
        }
        video_.reset();
        if (window_ != nullptr)
        {
            SDL_DestroyWindow(window_);
        }
        if (sdl_initialized_)
        {
            SDL_Quit();
        }
    }

    SdlPlatform(const SdlPlatform&) = delete;
    SdlPlatform& operator=(const SdlPlatform&) = delete;

    [[nodiscard]] static std::expected<std::unique_ptr<Platform>, std::string>
    Create(const PlatformConfig& cfg)
    {
        auto self = std::make_unique<SdlPlatform>();
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");

        if (!SDL_Init(SDL_INIT_VIDEO))
        {
            const char* err = SDL_GetError();
            core::Log::Error("platform", "SDL_Init: {}", err);
            return std::unexpected(std::format("Video subsystem failed to start ({}).", err));
        }
        self->sdl_initialized_ = true;

        RendererMode mode = cfg.renderer;
        if (mode == RendererMode::Auto)
        {
            if (const char* setting = core::GetEnv("BOF3_RENDERER");
                setting != nullptr && setting[0] != '\0' && !ParseRendererMode(setting, mode))
            {
                return std::unexpected("BOF3_RENDERER must be auto, vulkan, opengles or software.");
            }
        }

        const std::string title = cfg.title.empty() ? std::string("Breath of Fire III") : cfg.title;
        self->window_ =
            SDL_CreateWindow(title.c_str(), platform_window_width, platform_window_height,
                             SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
        if (self->window_ == nullptr)
        {
            const char* err = SDL_GetError();
            core::Log::Error("platform", "SDL_CreateWindow: {}", err);
            return std::unexpected(std::format("Could not create game window ({}).", err));
        }
        SDL_SyncWindow(self->window_);

        auto video = CreateSdlHostVideo(
            {.window = self->window_, .requested = mode, .gpu_debug = cfg.gpu_debug});
        if (!video)
        {
            return std::unexpected(std::move(video.error()));
        }
        self->video_ = std::move(*video);

        psx::SetActiveVideo(self->video_.get());
        self->pad_.emplace(cfg.pad);
        (void)self->audio_.Open();
        self->event_watch_installed_ = SDL_AddEventWatch(OnAppEvent, self.get());
        if (cfg.fullscreen)
        {
            self->ApplyFullscreen(true);
        }
        return self;
    }

    [[nodiscard]] psx::Video& Video() noexcept override { return *video_; }

    [[nodiscard]] bool PumpFrame() override
    {
        bool toggle_fullscreen = false;
        SDL_Event event{};
        while (SDL_PollEvent(&event))
        {
            if (RequestsQuit(event))
            {
                quit_requested_.store(true, std::memory_order_release);
            }
            else if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat &&
                     (event.key.key == SDLK_F11 ||
                      ((event.key.mod & SDL_KMOD_ALT) != 0U && event.key.key == SDLK_RETURN)))
            {
                toggle_fullscreen = !toggle_fullscreen;
            }
            if (pad_)
            {
                pad_->OnEvent(event);
            }
        }
        if (toggle_fullscreen)
        {
            ApplyFullscreen(!fullscreen_);
        }
        return !quit_requested_.load(std::memory_order_acquire) && !(video_ && video_->NeedsQuit());
    }

    [[nodiscard]] std::uint16_t PollPad1() override
    {
        if (window_ != nullptr && (SDL_GetWindowFlags(window_) & SDL_WINDOW_INPUT_FOCUS) == 0U)
        {
            return 0U;
        }
        return pad_ ? pad_->PollPort1() : 0U;
    }

    void PushAudio(std::span<const std::int16_t> stereo_s16) override
    {
        audio_.PushSamples(stereo_s16);
    }

    void Present(bool flush = true) override
    {
        if (video_)
        {
            video_->Present(flush);
        }
    }

    [[nodiscard]] std::string_view RendererName() const noexcept override
    {
        return video_ ? video_->RendererName() : std::string_view{};
    }

    [[nodiscard]] bool IsDriverVsyncActive() const noexcept override
    {
        return video_ && video_->IsDriverVsyncActive();
    }

    [[nodiscard]] bool IsPaused() const noexcept override
    {
        return in_background_.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool ConsumeClockReset() noexcept override
    {
        return clock_reset_.exchange(false, std::memory_order_acq_rel);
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
            if (video_)
            {
                if (restored)
                {
                    video_->OnSurfaceRestored();
                }
                else
                {
                    video_->OnSurfaceLost();
                }
            }
        };
        switch (event.type)
        {
        case SDL_EVENT_TERMINATING:
            quit_requested_.store(true, std::memory_order_release);
            audio_.SetPaused(true);
            break;
        case SDL_EVENT_WILL_ENTER_BACKGROUND:
        case SDL_EVENT_DID_ENTER_BACKGROUND:
            if (!in_background_.exchange(true, std::memory_order_acq_rel))
            {
                set_surface(false);
                audio_.SetPaused(true);
            }
            break;
        case SDL_EVENT_DID_ENTER_FOREGROUND:
            in_background_.store(false, std::memory_order_release);
            set_surface(true);
            audio_.SetPaused(false);
            clock_reset_.store(true, std::memory_order_release);
            break;
        case SDL_EVENT_RENDER_DEVICE_LOST:
            set_surface(false);
            break;
        case SDL_EVENT_RENDER_TARGETS_RESET:
        case SDL_EVENT_RENDER_DEVICE_RESET:
            set_surface(true);
            clock_reset_.store(true, std::memory_order_release);
            break;
        default:
            break;
        }
    }

    void ApplyFullscreen(bool fullscreen)
    {
        if (window_ != nullptr && SDL_SetWindowFullscreen(window_, fullscreen))
        {
            fullscreen_ = fullscreen;
            SDL_SyncWindow(window_);
        }
    }

    SDL_Window* window_ = nullptr;
    std::unique_ptr<psx::Video> video_;
    AudioOut audio_;
    std::optional<PadInput> pad_;
    bool sdl_initialized_ = false;
    bool event_watch_installed_ = false;
    bool fullscreen_ = false;

    std::atomic<bool> quit_requested_{false};
    std::atomic<bool> in_background_{false};
    std::atomic<bool> clock_reset_{false};
};

}

std::expected<std::unique_ptr<Platform>, std::string> CreateSdlPlatform(const PlatformConfig& cfg)
{
    return SdlPlatform::Create(cfg);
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
    static constexpr std::array<SDL_DialogFileFilter, 2> filters = {{
        {"PlayStation disc", "cue;bin"},
        {"All files", "*"},
    }};
    auto state = std::make_shared<PlatformDiscDialogState>();
    auto* callback_state = new std::shared_ptr<PlatformDiscDialogState>(state);
    if (const SDL_PropertiesID props = SDL_CreateProperties(); props != 0U)
    {
        SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_FILTERS_POINTER,
                               const_cast<SDL_DialogFileFilter*>(filters.data()));
        SDL_SetNumberProperty(props, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER,
                              static_cast<Sint64>(filters.size()));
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
        SDL_ShowOpenFileDialog(OnPlatformDiscFilePicked, callback_state, nullptr, filters.data(),
                               static_cast<int>(filters.size()), nullptr, false);
    }
    bool aborted = false;
    while (!state->done.load(std::memory_order_acquire) && !aborted)
    {
        SDL_Event event{};
        aborted =
            SDL_WaitEventTimeout(&event, platform_dialog_wait_ms) && event.type == SDL_EVENT_QUIT;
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
