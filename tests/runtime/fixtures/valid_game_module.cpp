#include "runtime/game.h"
#include "runtime/game_module.h"

namespace
{

bool DummyOnBoot(psx::DiscSource&, machine::OverlayRegistry&)
{
    return true;
}

void DummyMain() {}

bool DummyIsLoadingTitle() noexcept
{
    return false;
}

const machine::Game fixture_game{
    .title = "Fixture Classic",
    .serial = "SLUS-00422",
    .boot_exe = "SLUS_004.22",
    .config_name = "bof3",
    .on_boot = &DummyOnBoot,
    .main = &DummyMain,
};

}

extern "C" BOF3_CLASSIC_MODULE_EXPORT bool
ClassicGameModuleInit(const machine::GameModuleHost* host,
                      machine::GameModuleDescriptor* out_descriptor)
{
    if (host == nullptr || out_descriptor == nullptr)
    {
        return false;
    }
    if (host->magic != machine::game_module_magic ||
        host->abi_version != machine::game_module_abi_version ||
        host->struct_size != sizeof(machine::GameModuleHost) ||
        host->game_struct_size != sizeof(machine::Game) ||
        host->module_id != machine::game_module_id)
    {
        return false;
    }
    *out_descriptor = machine::GameModuleDescriptor{
        .magic = machine::game_module_magic,
        .abi_version = machine::game_module_abi_version,
        .struct_size = sizeof(machine::GameModuleDescriptor),
        .game_struct_size = sizeof(machine::Game),
        .module_id = machine::game_module_id,
        .module_version = "0.1.1-test",
        .game = &fixture_game,
        .is_loading_title = &DummyIsLoadingTitle,
    };
    return true;
}
