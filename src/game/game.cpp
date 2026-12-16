#include "runtime/game.h"

#include "console/bus/address_space.h"
#include "console/bus/arena.h"
#include "console/cdrom/disc.h"
#include "console/kernel/kernel.h"
#include "game/descriptor.h"
#include "game/disc_catalog.h"
#include "game/emi.h"
#include "game/native_runtime.h"

#include "runtime/images.h"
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
constexpr psx::DiscCatalog kCatalog{.serial = game::kDiscSerial, .files = game::kDiscCatalog};
constexpr std::uint32_t kLogoMovieSectors = 1155;
constexpr std::size_t kScratchpadHostSlack = 64U;
constexpr std::size_t kScratchpadBackingBytes = psx::kArenaScratchpadBytes + kScratchpadHostSlack;

alignas(psx::kArenaAlign) std::array<std::uint8_t, psx::kArenaTotalBytes> s_psx_arenas{};
alignas(psx::kArenaAlign) std::array<std::uint8_t, kScratchpadBackingBytes> s_psx_scratchpad{};

bool OnBoot(psx::IDiscSource& disc, machine::OverlayRegistry& overlays)
{
    s_psx_scratchpad.fill(0U);
    psx::ResetGuestRam();
    psx::BindDefaultArenas(s_psx_arenas.data(), s_psx_scratchpad.data());
    psx::ActiveArenas()->Reset();
    psx::ClearResidentRegions();
    for (const machine::StateRegion& region : NativeStateRegions())
    {
        psx::RegisterResidentRegion(static_cast<std::uint8_t*>(region.ResolvedPtr()),
                                    region.ResolvedSize());
    }
    NativeResetAll();
    overlays.SetSlotHooks(NativeSlotHooks());
    const EmiLoaderBindings bindings{
        .exe_image_name = game::kDiscNativeBootImage,
        .slot_lbas = g_EmiSlotLbas,
        .slot_count = kCatalog.files.size(),
        .catalog = kCatalog,
        .step = NativeEmiStepPtr(),
        .find_emi_image = &NativeEmiImageIndex,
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
    // NOLINTNEXTLINE(readability-identifier-naming)
    static const machine::Game kGame{
        .title = "Breath of Fire III",
        .short_name = "BOF III",
        .serial = kCatalog.serial,
        .region = "USA",
        .boot_exe = game::kDiscBootExe,
        .catalog = kCatalog,
        .config_name = "bof3",
        .is_pal = false,
        .logo_exe_path = "LOGO/LOGO.EXE",
        .logo_movie_path = "LOGO/CAPCOM30.STR",
        .logo_movie_sectors = kLogoMovieSectors,
        .battle_image_prefix = "emi/battle/",
        .boss_image_prefix = "emi/boss/",
        .area_image_prefix = "emi/world",
        .overlays = NativeProgramImages(),
        .resident_state = NativeStateRegions(),
        .resident_pointers = NativePointerSpans(),
        .on_boot = &OnBoot,
        .main = &RunMain,
    };
    return kGame;
}

}
