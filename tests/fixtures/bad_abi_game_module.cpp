#include "machine/game.h"
#include "machine/game_module.h"

extern "C" BOF3_CLASSIC_MODULE_EXPORT bool
ClassicGameModuleInit(const machine::GameModuleHost* /*host*/,
                      machine::GameModuleDescriptor* out_descriptor)
{
    if (out_descriptor == nullptr)
    {
        return false;
    }
    *out_descriptor = machine::GameModuleDescriptor{
        .magic = machine::kGameModuleMagic,
        .abi_version = machine::kGameModuleAbiVersion + 7U,
        .struct_size = sizeof(machine::GameModuleDescriptor),
        .game_struct_size = sizeof(machine::Game),
        .module_id = machine::kGameModuleId,
        .module_version = "0.0.0-bad-abi",
        .game = nullptr,
        .is_loading_title = nullptr,
    };
    return true;
}
