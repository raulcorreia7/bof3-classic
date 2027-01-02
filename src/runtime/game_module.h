#pragma once

#include "base/os.h"
#include "runtime/game.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

#define BOF3_CLASSIC_MODULE_EXPORT CORE_EXPORT

namespace machine
{

constexpr std::uint32_t game_module_magic = 0x424F4643U;
constexpr std::uint32_t game_module_abi_version = 1U;
constexpr const char* game_module_entry_symbol = "ClassicGameModuleInit";
constexpr std::string_view game_module_id = "bof3-classic";

struct GameModuleHost
{
    std::uint32_t magic = game_module_magic;
    std::uint32_t abi_version = game_module_abi_version;
    std::size_t struct_size = sizeof(GameModuleHost);
    std::size_t game_struct_size = sizeof(Game);
    std::string_view module_id = game_module_id;
    std::string_view host_version{};
};

struct GameModuleDescriptor
{
    std::uint32_t magic = game_module_magic;
    std::uint32_t abi_version = game_module_abi_version;
    std::size_t struct_size = sizeof(GameModuleDescriptor);
    std::size_t game_struct_size = sizeof(Game);
    std::string_view module_id = game_module_id;
    std::string_view module_version{};
    const Game* game = nullptr;
    bool (*is_loading_title)() noexcept = nullptr;
};

using GameModuleInitFn = bool (*)(const GameModuleHost* host, GameModuleDescriptor* out_descriptor);

}
