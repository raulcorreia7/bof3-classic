#pragma once

#include <cstddef>
#include <cstdint>

namespace psx
{
class IDiscSource;
}

namespace machine
{
class OverlayRegistry;
}

namespace bof3
{

struct EmiLoaderBindings
{
    const char* exe_image_name = nullptr;
    const std::uint32_t* slot_lbas = nullptr;
    std::size_t slot_count = 0;
    std::uint32_t* step = nullptr;
    int (*find_by_emi)(int emi_slot, int emi_entry) noexcept = nullptr;
};

bool InstallEmiLoader(machine::OverlayRegistry& registry, psx::IDiscSource& disc,
                      const EmiLoaderBindings& bindings);

}
