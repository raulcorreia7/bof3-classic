#pragma once

#include "platform/video/video.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string_view>

namespace host
{

void SetRendererPreference(RendererMode mode) noexcept;
void ClearRendererPreference() noexcept;
void SetGpuDebug(bool enabled) noexcept;
[[nodiscard]] std::string_view ActiveRendererName() noexcept;
[[nodiscard]] IHostVideo& HostVideo() noexcept;
void DisableBrokenLinuxHidapiDrivers() noexcept;

void PollHostEvents();

[[nodiscard]] bool InitHostPlatform();
[[nodiscard]] std::string_view LastHostInitError() noexcept;
void ShowHostErrorDialog(std::string_view title, std::string_view message);
[[nodiscard]] std::filesystem::path PickDiscFileDialog(std::string_view title);
void ShutdownHostPlatform();

[[nodiscard]] bool IsHostWindowVisible() noexcept;
[[nodiscard]] bool IsHostInBackground() noexcept;

enum class TimingResetConsumer : std::uint8_t
{
    Pacer = 1,
    Gpu = 2,
};

[[nodiscard]] bool ConsumeHostTimingReset(TimingResetConsumer consumer) noexcept;
void ApplyPendingHostFullscreen();

void SetWindowTitle(const char* title);
void SetHeadlessMode(bool headless);
void SetFullscreen(bool fullscreen);
void ToggleFullscreen();
[[nodiscard]] bool IsWindowFocused();
[[nodiscard]] bool QuitRequested();
void RequestQuit();

[[nodiscard]] std::filesystem::path ExecutableDir();
[[nodiscard]] std::filesystem::path ResolveConfigDir(std::string_view config_name,
                                                     std::string_view extra_marker = {});

struct PacedPlan
{
    unsigned vblanks = 0U;
    bool slept = false;
    std::int64_t period_ns = 0;
    std::int64_t time_to_next_ns = 0;
    std::chrono::steady_clock::time_point sim_start{};
};

class PacedLoop
{
public:
    static constexpr unsigned kMaxBatchVBlanks = 32U;

    explicit PacedLoop(bool is_pal = false) noexcept;

    void SetPaused(bool paused) noexcept { m_paused = paused; }

    void ResetClock() noexcept;
    [[nodiscard]] PacedPlan BeginTick(unsigned speed = 1U);
    void EndTick(IHostVideo& video, const PacedPlan& plan, bool flush);

private:
    bool m_is_pal = false;
    bool m_paused = false;
    bool m_first_frame = true;
    std::int64_t m_accum_ns = 0;
    std::chrono::steady_clock::time_point m_prev_clock_tp{};
};

}
