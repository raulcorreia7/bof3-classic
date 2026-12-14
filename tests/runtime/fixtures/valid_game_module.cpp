#include "runtime/game.h"
#include "runtime/game_module.h"

namespace
{

bool DummyOnBoot(psx::IDiscSource& /*disc*/, machine::OverlayRegistry& /*overlays*/)
{
    return true;
}

void DummyMain() {}

bool DummyIsLoadingTitle() noexcept
{
    return false;
}

const machine::Game kFixtureGame{
    .title = "Fixture Classic",
    .short_name = "FIX",
    .serial = "SLUS-00422",
    .region = "USA",
    .boot_exe = "SLUS_004.22",
    .config_name = "bof3",
    .on_boot = &DummyOnBoot,
    .main = &DummyMain,
};

} // namespace

extern "C" BOF3_CLASSIC_MODULE_EXPORT bool
ClassicGameModuleInit(const machine::GameModuleHost* host,
                      machine::GameModuleDescriptor* out_descriptor)
{
    if (host == nullptr || out_descriptor == nullptr)
    {
        return false;
    }
    if (host->magic != machine::kGameModuleMagic ||
        host->abi_version != machine::kGameModuleAbiVersion ||
        host->struct_size != sizeof(machine::GameModuleHost) ||
        host->game_struct_size != sizeof(machine::Game) ||
        host->module_id != machine::kGameModuleId)
    {
        return false;
    }
    *out_descriptor = machine::GameModuleDescriptor{
        .magic = machine::kGameModuleMagic,
        .abi_version = machine::kGameModuleAbiVersion,
        .struct_size = sizeof(machine::GameModuleDescriptor),
        .game_struct_size = sizeof(machine::Game),
        .module_id = machine::kGameModuleId,
        .module_version = "0.1.1-test",
        .game = &kFixtureGame,
        .is_loading_title = &DummyIsLoadingTitle,
    };
    return true;
}
