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
#include <memory>
#include <span>
#include <vector>

namespace machine
{
namespace
{
constexpr std::size_t port1_high_buttons_byte = 3;

Machine* active_machine = nullptr;

std::int32_t RunProgram(const psx::ExecHeader& header)
{
    if (active_machine == nullptr || psx::AttachedDisc() == nullptr || !Machine::PlayLogoMovie())
    {
        core::Log::Warn("machine", "Exec of 0x{:08X}: no native replacement for that program",
                        header.pc0);
        return 0;
    }
    return 1;
}

void ResetMachineSubsystems(psx::Console& console, psx::Video& video, const Game& game)
{
    console.arenas.Reset();
    console.events.Reset();
    console.xa.Reset();
    psx::ResetGuestRam();
    video.HardReset();
    psx::ResetGpuGlobals();
    psx::SetPalVideoMode(game.is_pal);
    psx::InitSpu();
    psx::ResetAudioClock();
}

void SetPads(const Pads& pads)
{
    constexpr char digital_pad = 0x41;
    constexpr int button_shift = 8;
    constexpr unsigned byte_mask = 0xFFU;
    std::array<char, psx::pad_buffer_size> port1{};
    port1[1] = digital_pad;
    const unsigned mask = pads.port1;
    port1[2] = static_cast<char>((~mask) & byte_mask);
    port1[port1_high_buttons_byte] = static_cast<char>((~(mask >> button_shift)) & byte_mask);
    psx::SetPadBuffer(0, port1);
    std::array<char, psx::pad_buffer_size> disconnected{};
    disconnected.fill(static_cast<char>(byte_mask));
    psx::SetPadBuffer(1, disconnected);
}

}

Machine::Machine(const Game& game, psx::Video& video)
    : prev_console_(psx::SetActiveConsole(&console_)), game_(game), video_(video),
      prev_video_(psx::SetActiveVideo(&video_)), overlays_{game.overlays}
{
    active_machine = this;
}

Machine::~Machine()
{
    psx::ShutdownKernel();
    psx::SetProgramRunner(nullptr);
    console_.Shutdown();
    // The disc outlives the machine; drop the console's pointer so AttachedDisc()
    // never outlives its owner.
    psx::DetachDisc();
    if (active_machine == this)
    {
        active_machine = nullptr;
    }
    psx::SetActiveVideo(prev_video_);
    psx::SetActiveConsole(prev_console_);
}

void Machine::RunGameTrampoline()
{
    if (active_machine != nullptr)
    {
        psx::SeedKernelRam();
        active_machine->game_.main();
    }
}

std::unique_ptr<Machine> Machine::Create(psx::DiscSource& disc, const Game& game, psx::Video& video)
{
    if (active_machine != nullptr)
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
    ResetMachineSubsystems(machine->console_, machine->video_, game);
    if (game.on_boot != nullptr && !game.on_boot(disc, machine->overlays_))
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
                (exe->size + static_cast<std::uint32_t>(psx::sector_size) - 1U) /
                static_cast<std::uint32_t>(psx::sector_size);
            machine->console_.cd.SetHeadLba(exe->lba + exe_sectors);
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
    if (!running_)
    {
        audio_.clear();
        return {.vsync = vsync_, .frame = frame_, .presented = false, .running = false};
    }
    SetPads(pads);
    psx::RefreshPadBuffers();

    bool presented = false;
    if (psx::PendingVBlanks() == 0)
    {
        running_ = psx::ResumeGame();
        if (!running_)
        {
            audio_.clear();
            return {.vsync = vsync_, .frame = frame_, .presented = false, .running = false};
        }
        presented = true;
        ++frame_;
    }

    psx::DeliverCdSectors();
    psx::RunKernelVBlank();
    psx::PumpAudioVBlank(audio_);
    psx::ConsumeOneVBlank();
    vsync_ = psx::VSyncCount();
    return {.vsync = vsync_, .frame = frame_, .presented = presented, .running = running_};
}

bool Machine::PlayLogoMovieImpl()
{
    if (game_.logo_movie_path.empty() || psx::AttachedDisc() == nullptr)
    {
        return false;
    }
    const psx::LogoMovieSpec spec{
        .exe_path = game_.logo_exe_path,
        .path = game_.logo_movie_path,
        .sectors = game_.logo_movie_sectors,
        .is_pal = game_.is_pal,
    };
    return psx::PlayLogoMovie(*psx::AttachedDisc(), spec);
}

bool Machine::PlayLogoMovie()
{
    return active_machine != nullptr && active_machine->PlayLogoMovieImpl();
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C" int Port_PlayLogoMovie(void)
{
    return machine::Machine::PlayLogoMovie() ? 1 : 0;
}

// NOLINTEND(readability-identifier-naming)
