#include "game/emi.h"

#include "base/log.h"
#include "console/bus/address_space.h"
#include "console/cdrom/disc.h"

#include "runtime/images.h"
#include "runtime/overlay_registry.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace
{
constexpr std::uint32_t kEmiSectorBytes = 0x800U;

bof3::EmiLoader* s_active_loader = nullptr;

bof3::EmiLoader& DefaultLoader()
{
    static bof3::EmiLoader s_default;
    return s_default;
}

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

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C" int Port_ActivateOverlay(std::uint32_t load_arg, std::uint32_t first_word,
                                    std::uint32_t bytes_left)
{
    if (bof3::EmiLoader* loader = bof3::EmiLoader::Active())
    {
        return loader->OnLoadEntry(load_arg, first_word, bytes_left);
    }
    return 0;
}

extern "C" void Port_OnEmiNextEntry(std::uint32_t emi_slot, std::uint32_t entry_slot,
                                    std::uint32_t type, std::uint32_t /*load_arg*/,
                                    std::uint32_t /*first_word*/, std::uint32_t /*size*/)
{
    if (bof3::EmiLoader* loader = bof3::EmiLoader::Active())
    {
        loader->OnNextEntry(emi_slot, entry_slot, type);
    }
}

// NOLINTEND(readability-identifier-naming)

namespace bof3
{

EmiLoader* EmiLoader::Active() noexcept
{
    return s_active_loader;
}

EmiLoader* EmiLoader::SetActive(EmiLoader* loader) noexcept
{
    EmiLoader* prev = s_active_loader;
    s_active_loader = loader;
    return prev;
}

void EmiLoader::ForgetClamped(std::uint32_t destination, std::uint32_t size) const
{
    constexpr std::uint64_t kRamEnd = static_cast<std::uint64_t>(psx::kRamBase) + psx::kRamSize;
    if (destination < psx::kRamBase || destination >= kRamEnd || size == 0 || m_registry == nullptr)
    {
        return;
    }
    const std::uint64_t end =
        std::min<std::uint64_t>(static_cast<std::uint64_t>(destination) + size, kRamEnd);
    m_registry->ForgetOverlapping(destination, static_cast<std::uint32_t>(end));
}

int EmiLoader::OnLoadEntry(std::uint32_t load_arg, std::uint32_t first_word,
                           std::uint32_t bytes_left)
{
    if (m_registry == nullptr || m_bindings.step == nullptr)
    {
        return 0;
    }
    bool evicted = false;
    if (*m_bindings.step == 0U)
    {
        m_entry_image = nullptr;
        m_registry->SetPendingTransferImage(std::nullopt);
        const std::size_t installed_before = m_registry->Installed().size();
        ForgetClamped(load_arg, bytes_left);
        evicted = m_registry->Installed().size() != installed_before;
        SelectEntryCandidate(load_arg, first_word, bytes_left);
    }

    if (m_entry_image == nullptr)
    {
        if (evicted)
        {
            m_registry->NotifyChanged();
        }
        return 0;
    }

    if (bytes_left <= kEmiSectorBytes)
    {
        m_registry->Activate(*m_entry_image);
        m_entry_image = nullptr;
        m_registry->SetPendingTransferImage(std::nullopt);
        m_registry->NotifyChanged();
    }
    return 0;
}

void EmiLoader::OnNextEntry(std::uint32_t emi_slot, std::uint32_t entry_slot,
                            std::uint32_t type) noexcept
{
    if (type == 0U && entry_slot >= 1U)
    {
        m_next_emi_slot = static_cast<int>(emi_slot);
        m_next_emi_entry = static_cast<int>(entry_slot - 1U);
    }
    else
    {
        m_next_emi_slot = -1;
        m_next_emi_entry = -1;
    }
}

const machine::ProgramImage* EmiLoader::ResolveCandidate(std::uint32_t load_arg,
                                                         std::uint32_t first_word)
{
    const int emi_slot = m_next_emi_slot;
    const int emi_entry = m_next_emi_entry;
    m_next_emi_slot = -1;
    m_next_emi_entry = -1;

    if (m_bindings.find_by_emi != nullptr && emi_slot >= 0 && emi_entry >= 0)
    {
        const int idx = m_bindings.find_by_emi(emi_slot, emi_entry);
        const auto all = m_registry->All();
        if (idx >= 0 && static_cast<std::size_t>(idx) < all.size())
        {
            const machine::ProgramImage& image = all[static_cast<std::size_t>(idx)];
            return image.IsActivatable() ? &image : nullptr;
        }
        return nullptr;
    }
    return m_registry->Find(load_arg, first_word);
}

void EmiLoader::SelectEntryCandidate(std::uint32_t load_arg, std::uint32_t first_word,
                                     std::uint32_t bytes_left)
{
    const machine::ProgramImage* candidate = ResolveCandidate(load_arg, first_word);
    if (candidate == nullptr)
    {
        return;
    }
    if (TransferCoversCode(*candidate, load_arg, bytes_left))
    {
        m_entry_image = candidate;
        m_registry->SetPendingTransferImage(m_registry->ImageIndex(*candidate));
        return;
    }
    core::Log::Warn("game",
                    "skipping overlay \"{}\" at 0x{:08X}: transfer size 0x{:X} does "
                    "not cover code [0x{:08X}, 0x{:08X})",
                    candidate->name, load_arg, bytes_left, candidate->code_begin,
                    candidate->code_end);
}

bool EmiLoader::Install(machine::OverlayRegistry& registry, psx::IDiscSource& disc,
                        const EmiLoaderBindings& bindings)
{
    disc.BindSlotLbas({bindings.slot_lbas, bindings.slot_count});

    m_registry = &registry;
    m_bindings = bindings;
    m_next_emi_slot = -1;
    m_next_emi_entry = -1;
    const machine::ProgramImage* exe = registry.Named(bindings.exe_image_name);
    if (exe == nullptr)
    {
        core::Log::Error("game",
                         "the image table has no \"{}\"; this is not the supported disc version",
                         bindings.exe_image_name);
        return false;
    }

    m_entry_image = nullptr;
    registry.SetPendingTransferImage(std::nullopt);
    SetActive(this);
    registry.Activate(*exe);
    registry.NotifyChanged();
    return true;
}

bool InstallEmiLoader(machine::OverlayRegistry& registry, psx::IDiscSource& disc,
                      const EmiLoaderBindings& bindings)
{
    return DefaultLoader().Install(registry, disc, bindings);
}

}
