#include "runtime/machine.h"

#include "base/log.h"
#include "console/bus/address_space.h"
#include "console/bus/arena.h"
#include "console/bus/console.h"
#include "console/cdrom/cd.h"
#include "console/cdrom/disc.h"
#include "console/cdrom/movie.h"
#include "console/gpu/video.h"
#include "console/kernel/kernel.h"
#include "console/kernel/psyq_ext.h"
#include "console/kernel/vsync.h"
#include "console/spu/audio.h"

#include "runtime/game.h"
#include "runtime/overlay_registry.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace machine
{
namespace
{
constexpr std::size_t kPort1HighButtonsByte = 3;

Machine* s_active_machine = nullptr;

class ScopedExecGuard
{
public:
    ScopedExecGuard(OverlayRegistry& registry, std::uint32_t image_index) : m_registry(registry)
    {
        m_registry.SetActiveExecImage(image_index);
    }

    ~ScopedExecGuard() { m_registry.SetActiveExecImage(std::nullopt); }

    ScopedExecGuard(const ScopedExecGuard&) = delete;
    ScopedExecGuard& operator=(const ScopedExecGuard&) = delete;

private:
    OverlayRegistry& m_registry;
};

std::int32_t RunProgram(const psx::ExecHeader& header)
{
    if (s_active_machine == nullptr || psx::AttachedDisc() == nullptr)
    {
        std::fprintf(stderr, "engine: Exec of 0x%08X: no native replacement for that program\n",
                     header.pc0);
        return 0;
    }
    if (!Machine::PlayLogoMovie())
    {
        std::fprintf(stderr, "engine: Exec of 0x%08X: no native replacement for that program\n",
                     header.pc0);
        return 0;
    }
    return 1;
}

void ResetMachineSubsystems(psx::Console& console, psx::IVideo& video, const Game& game)
{
    console.arenas.Reset();
    console.events.Reset();
    console.xa.Reset();
    psx::ResetGuestRam();
    video.HardReset();
    psx::ResetGpuGlobals();
    psx::ClearGpuTagHostFallback();
    psx::ResetStubs();
    psx::SetPalVideoMode(game.is_pal);
    psx::InitSpu();
    psx::ResetAudioClock();
}

void SetPads(const Pads& pads)
{
    constexpr char kDigitalPad = 0x41;
    constexpr int kButtonShift = 8;
    constexpr unsigned kByteMask = 0xFFU;
    std::array<char, psx::kPadBufferSize> port1{};
    port1[1] = kDigitalPad;
    const unsigned mask = pads.port1;
    port1[2] = static_cast<char>((~mask) & kByteMask);
    port1[kPort1HighButtonsByte] = static_cast<char>((~(mask >> kButtonShift)) & kByteMask);
    psx::SetPadBuffer(0, port1);
    std::array<char, psx::kPadBufferSize> disconnected{};
    disconnected.fill(static_cast<char>(kByteMask));
    psx::SetPadBuffer(1, disconnected);
}

}

Machine::Machine(const Game& game, psx::IVideo& video)
    : m_prev_console(psx::SetActiveConsole(&m_console)), m_game(game), m_video(video),
      m_prev_video(psx::SetActiveVideo(&m_video)), m_overlays{game.overlays}
{
    s_active_machine = this;
}

Machine::~Machine()
{
    psx::ShutdownKernel();
    psx::SetProgramRunner(nullptr);
    m_console.Shutdown();
    // The disc outlives the machine; drop the console's pointer so AttachedDisc()
    // never outlives its owner.
    psx::DetachDisc();
    if (s_active_machine == this)
    {
        s_active_machine = nullptr;
    }
    psx::SetActiveVideo(m_prev_video);
    psx::SetActiveConsole(m_prev_console);
}

void Machine::SetOnImagesChanged(OverlayRegistry::OnChangeFn fn, void* user)
{
    m_overlays.SetOnChange(fn, user);
}

void Machine::RunGameTrampoline()
{
    if (s_active_machine != nullptr)
    {
        psx::SeedKernelRam();
        s_active_machine->m_game.main();
    }
}

std::unique_ptr<Machine> Machine::Create(psx::IDiscSource& disc, const Game& game,
                                         psx::IVideo& video)
{
    if (s_active_machine != nullptr)
    {
        core::Log::Error("game", "cannot create a second live Machine in the same process");
        return nullptr;
    }
    if (game.main == nullptr)
    {
        core::Log::Error("game", "game descriptor has no entry point");
        return nullptr;
    }
    std::unique_ptr<Machine> machine{new Machine(game, video)};
    ResetMachineSubsystems(machine->m_console, machine->m_video, game);
    if (game.on_boot != nullptr && !game.on_boot(disc, machine->m_overlays))
    {
        return nullptr;
    }
    psx::SetProgramRunner(&RunProgram);
    if (!psx::AttachDisc(disc))
    {
        return nullptr;
    }
    if (!game.boot_exe.empty())
    {
        if (const auto exe = disc.Find(game.boot_exe))
        {
            const std::uint32_t exe_sectors =
                (exe->size + static_cast<std::uint32_t>(psx::kSectorSize) - 1U) /
                static_cast<std::uint32_t>(psx::kSectorSize);
            machine->m_console.cd.SetHeadLba(exe->lba + exe_sectors);
        }
    }
    if (!psx::StartGame(RunGameTrampoline))
    {
        core::Log::Error("game",
                         "cannot create the game's stack; free some memory and start again");
        return nullptr;
    }
    psx::ResetVSyncState();
    return machine;
}

VBlankStep Machine::RunVBlank(const Pads& pads)
{
    if (!m_running)
    {
        m_audio.clear();
        return {.vsync = m_vsync, .frame = m_frame, .presented = false, .running = false};
    }
    SetPads(pads);
    psx::RefreshPadBuffers();

    bool presented = false;
    if (psx::PendingVBlanks() == 0)
    {
        m_running = psx::ResumeGame();
        if (!m_running)
        {
            m_audio.clear();
            return {.vsync = m_vsync, .frame = m_frame, .presented = false, .running = false};
        }
        presented = true;
        ++m_frame;
    }

    psx::DeliverCdSectors();
    psx::RunKernelVBlank();
    psx::PumpAudioVBlank(m_audio);
    psx::ConsumeOneVBlank();
    m_vsync = psx::VSyncCount();
    return {.vsync = m_vsync, .frame = m_frame, .presented = presented, .running = m_running};
}

Machine::FrameInfo Machine::Frame() const
{
    FrameInfo info = m_video.GetFrameInfo();
    info.vsync = m_vsync;
    return info;
}

bool Machine::PlayLogoMovieImpl()
{
    if (m_skip_logo)
    {
        return true;
    }
    if (m_game.logo_movie_path.empty() || psx::AttachedDisc() == nullptr)
    {
        return false;
    }
    const ScopedExecGuard exec_guard(m_overlays, OverlayRegistry::kNoExecImage);
    const psx::LogoMovieSpec spec{
        .exe_path = m_game.logo_exe_path,
        .path = m_game.logo_movie_path,
        .sectors = m_game.logo_movie_sectors,
        .is_pal = m_game.is_pal,
    };
    return psx::PlayLogoMovie(*psx::AttachedDisc(), spec);
}

bool Machine::PlayLogoMovie()
{
    return s_active_machine != nullptr && s_active_machine->PlayLogoMovieImpl();
}

void Machine::OnFrameBoundary() {}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    int Port_PlayLogoMovie(void)
    {
        return machine::Machine::PlayLogoMovie() ? 1 : 0;
    }

    void Port_OnFrameBoundary(void)
    {
        machine::Machine::OnFrameBoundary();
    }
}
// NOLINTEND(readability-identifier-naming)
