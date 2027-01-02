#include "game/emi.h"

#include "base/log.h"
#include "console/bus/address_space.h"
#include "console/cdrom/disc.h"
#include "runtime/game.h"
#include "runtime/overlay_registry.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace
{
constexpr std::uint32_t emi_sector_bytes = 0x800U;

struct EmiState
{
    machine::OverlayRegistry* registry = nullptr;
    bof3::EmiLoaderBindings bindings{};
    const machine::ProgramImage* entry_image = nullptr;
    int next_emi_slot = -1;
    int next_emi_entry = -1;
};

EmiState emi;

bool TransferCoversCode(const machine::ProgramImage& image, std::uint32_t destination,
                        std::uint32_t size)
{
    if (!image.HasCodeRange())
    {
        return true;
    }
    const std::uint64_t end = static_cast<std::uint64_t>(destination) + size;
    return destination <= image.code_begin && static_cast<std::uint64_t>(image.code_end) <= end;
}

const machine::ProgramImage* ResolveCandidate(std::uint32_t load_arg, std::uint32_t first_word)
{
    const int emi_slot = emi.next_emi_slot;
    const int emi_entry = emi.next_emi_entry;
    emi.next_emi_slot = -1;
    emi.next_emi_entry = -1;

    if (emi.bindings.find_by_emi != nullptr && emi_slot >= 0 && emi_entry >= 0)
    {
        const int idx = emi.bindings.find_by_emi(emi_slot, emi_entry);
        const auto all = emi.registry->All();
        if (idx >= 0 && static_cast<std::size_t>(idx) < all.size())
        {
            const machine::ProgramImage& image = all[static_cast<std::size_t>(idx)];
            return image.IsActivatable() ? &image : nullptr;
        }
        return nullptr;
    }
    return emi.registry->Find(load_arg, first_word);
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C" int Port_ActivateOverlay(std::uint32_t load_arg, std::uint32_t first_word,
                                    std::uint32_t bytes_left)
{
    if (emi.registry == nullptr || emi.bindings.step == nullptr)
    {
        return 0;
    }
    if (*emi.bindings.step == 0U)
    {
        emi.entry_image = nullptr;
        constexpr std::uint64_t ram_end = static_cast<std::uint64_t>(psx::ram_base) + psx::ram_size;
        if (load_arg >= psx::ram_base && load_arg < ram_end && bytes_left > 0U)
        {
            const std::uint64_t end =
                std::min<std::uint64_t>(static_cast<std::uint64_t>(load_arg) + bytes_left, ram_end);
            emi.registry->ForgetOverlapping(load_arg, static_cast<std::uint32_t>(end));
        }
        if (const machine::ProgramImage* candidate = ResolveCandidate(load_arg, first_word))
        {
            if (TransferCoversCode(*candidate, load_arg, bytes_left))
            {
                emi.entry_image = candidate;
            }
            else
            {
                core::Log::Warn("game",
                                "skipping overlay \"{}\" at 0x{:08X}: transfer size 0x{:X} does "
                                "not cover code [0x{:08X}, 0x{:08X})",
                                candidate->name, load_arg, bytes_left, candidate->code_begin,
                                candidate->code_end);
            }
        }
    }
    if (emi.entry_image != nullptr && bytes_left <= emi_sector_bytes)
    {
        emi.registry->Activate(*emi.entry_image);
        emi.entry_image = nullptr;
    }
    return 0;
}

extern "C" void Port_OnEmiNextEntry(std::uint32_t emi_slot, std::uint32_t entry_slot,
                                    std::uint32_t type, std::uint32_t /*load_arg*/,
                                    std::uint32_t /*first_word*/, std::uint32_t /*size*/)
{
    if (type == 0U && entry_slot >= 1U)
    {
        emi.next_emi_slot = static_cast<int>(emi_slot);
        emi.next_emi_entry = static_cast<int>(entry_slot - 1U);
    }
    else
    {
        emi.next_emi_slot = -1;
        emi.next_emi_entry = -1;
    }
}

// NOLINTEND(readability-identifier-naming)

namespace bof3
{

bool InstallEmiLoader(machine::OverlayRegistry& registry, psx::DiscSource& disc,
                      const EmiLoaderBindings& bindings)
{
    disc.BindSlotLbas({bindings.slot_lbas, bindings.slot_count});
    emi = {.registry = &registry, .bindings = bindings};
    const machine::ProgramImage* exe = registry.Named(bindings.exe_image_name);
    if (exe == nullptr)
    {
        core::Log::Error("game",
                         "the image table has no \"{}\"; this is not the supported disc version",
                         bindings.exe_image_name);
        return false;
    }
    registry.Activate(*exe);
    return true;
}

}
