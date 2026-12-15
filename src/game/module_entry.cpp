#include "console/bus/address_space.h"
#include "game/descriptor.h"

#include "runtime/game.h"
#include "runtime/game_module.h"

#ifndef BOF3_VERSION
  #define BOF3_VERSION "0.0.0"
#endif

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
    psx::RegisterModuleImage(reinterpret_cast<const void*>(&ClassicGameModuleInit));
    *out_descriptor = machine::GameModuleDescriptor{
        .magic = machine::kGameModuleMagic,
        .abi_version = machine::kGameModuleAbiVersion,
        .struct_size = sizeof(machine::GameModuleDescriptor),
        .game_struct_size = sizeof(machine::Game),
        .module_id = machine::kGameModuleId,
        .module_version = BOF3_VERSION,
        .game = &bof3::GameDescriptor(),
        .is_loading_title = &bof3::IsLoadingTitle,
    };
    return true;
}
