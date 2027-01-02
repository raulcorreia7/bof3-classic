#include "runtime/game.h"
#include "runtime/game_module.h"

extern "C" BOF3_CLASSIC_MODULE_EXPORT bool
ClassicGameModuleInit(const machine::GameModuleHost*, machine::GameModuleDescriptor* out_descriptor)
{
    if (out_descriptor == nullptr)
    {
        return false;
    }
    *out_descriptor = machine::GameModuleDescriptor{
        .magic = machine::game_module_magic,
        .abi_version = machine::game_module_abi_version + 7U,
        .struct_size = sizeof(machine::GameModuleDescriptor),
        .game_struct_size = sizeof(machine::Game),
        .module_id = machine::game_module_id,
        .module_version = "0.0.0-bad-abi",
        .game = nullptr,
        .is_loading_title = nullptr,
    };
    return true;
}
