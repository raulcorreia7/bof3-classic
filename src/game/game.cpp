#include "runtime/game.h"

#include "console/bus/address_space.h"
#include "console/bus/arena.h"
#include "console/kernel/kernel.h"
#include "game/descriptor.h"
#include "game/emi.h"
#include "game/native_runtime.h"
#include "runtime/overlay_registry.h"

#include <array>
#include <cstddef>
#include <cstdint>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    extern const std::uint32_t g_EmiSlotLbas[];
    void SYS_Main(void);
    int Bof3IsTitleLoad(std::uint8_t site);

    void Port_SetResumeSite(std::uint8_t site)
    {
        psx::SetResumeSite(site);
    }
}

// NOLINTEND(readability-identifier-naming)

namespace bof3
{
namespace
{
constexpr std::size_t emi_slot_count = 887;
constexpr std::uint32_t logo_movie_sectors = 1155;
constexpr std::size_t scratchpad_host_slack = 64U;
constexpr std::size_t scratchpad_backing_bytes =
    psx::arena_scratchpad_bytes + scratchpad_host_slack;

alignas(psx::arena_align) std::array<std::uint8_t, psx::arena_total_bytes> psx_arenas{};
alignas(psx::arena_align) std::array<std::uint8_t, scratchpad_backing_bytes> psx_scratchpad{};

bool OnBoot(psx::DiscSource& disc, machine::OverlayRegistry& overlays)
{
    psx_scratchpad.fill(0U);
    psx::BindDefaultArenas(psx_arenas.data(), psx_scratchpad.data());
    psx::ActiveArenas()->Reset();
    psx::ClearResidentRegions();
    for (const machine::StateRegion& region : NativeStateRegions())
    {
        psx::RegisterResidentRegion(static_cast<std::uint8_t*>(region.ptr), region.size);
    }
    NativeResetAll();
    overlays.SetSlotHooks(NativeSlotHooks());
    const EmiLoaderBindings bindings{
        .exe_image_name = "exe/slus_004_22",
        .slot_lbas = g_EmiSlotLbas,
        .slot_count = emi_slot_count,
        .step = NativeEmiStepPtr(),
        .find_by_emi = &NativeFindImageByEmi,
    };
    return InstallEmiLoader(overlays, disc, bindings);
}

void RunMain()
{
    SYS_Main();
}

}

bool IsLoadingTitle() noexcept
{
    return psx::AnyThreadAtResumeSite(Bof3IsTitleLoad);
}

const machine::Game& GameDescriptor()
{
    static const machine::Game game{
        .title = "Breath of Fire III",
        .serial = "SLUS-00422",
        .boot_exe = "SLUS_004.22",
        .config_name = "bof3",
        .is_pal = false,
        .logo_exe_path = "LOGO/LOGO.EXE",
        .logo_movie_path = "LOGO/CAPCOM30.STR",
        .logo_movie_sectors = logo_movie_sectors,
        .overlays = NativeProgramImages(),
        .on_boot = &OnBoot,
        .main = &RunMain,
    };
    return game;
}

}
