#pragma once

#include "runtime/game.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

#if defined(_WIN32)
#define BOF3_CLASSIC_MODULE_EXPORT __declspec(dllexport)
#else
#define BOF3_CLASSIC_MODULE_EXPORT __attribute__((visibility("default")))
#endif

// ABI contract: bof3-classic and its game module (game.so / game.dylib / game.dll) are built
// together by the same toolchain, C++ standard library, and CRT.
namespace machine
{

constexpr std::uint32_t kGameModuleMagic = 0x424F4643U; // "BOFC"
constexpr std::uint32_t kGameModuleAbiVersion = 1U;
constexpr const char* kGameModuleEntrySymbol = "ClassicGameModuleInit";
constexpr std::string_view kGameModuleId = "bof3-classic";

struct GameModuleHost
{
    std::uint32_t magic = kGameModuleMagic;
    std::uint32_t abi_version = kGameModuleAbiVersion;
    std::size_t struct_size = sizeof(GameModuleHost);
    std::size_t game_struct_size = sizeof(Game);
    std::string_view module_id = kGameModuleId;
    std::string_view host_version{};
};

struct GameModuleDescriptor
{
    std::uint32_t magic = kGameModuleMagic;
    std::uint32_t abi_version = kGameModuleAbiVersion;
    std::size_t struct_size = sizeof(GameModuleDescriptor);
    std::size_t game_struct_size = sizeof(Game);
    std::string_view module_id = kGameModuleId;
    std::string_view module_version{};
    const Game* game = nullptr;
    bool (*is_loading_title)() noexcept = nullptr;
};

using GameModuleInitFn = bool (*)(const GameModuleHost* host, GameModuleDescriptor* out_descriptor);

} // namespace machine
