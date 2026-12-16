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
struct ProgramImage;
}

namespace bof3
{

struct EmiLoaderBindings
{
    const char* exe_image_name = nullptr;
    const std::uint32_t* slot_lbas = nullptr;
    std::size_t slot_count = 0;
    std::uint32_t* step = nullptr;
};

class EmiLoader
{
public:
    bool Install(machine::OverlayRegistry& registry, psx::IDiscSource& disc,
                 const EmiLoaderBindings& bindings);
    void OnNextEntry(std::int32_t emi_slot, std::int32_t entry_slot, std::uint32_t type,
                     std::uint32_t load_arg, std::uint32_t first_word, std::uint32_t size) noexcept;
    int OnLoadEntry(std::uint32_t load_arg, std::uint32_t first_word, std::uint32_t bytes_left);

    static EmiLoader* Active() noexcept;
    static EmiLoader* SetActive(EmiLoader* loader) noexcept;

private:
    void ForgetClamped(std::uint32_t destination, std::uint32_t size) const;
    void SelectEntryCandidate(std::uint32_t load_arg, std::uint32_t first_word,
                              std::uint32_t bytes_left);

    machine::OverlayRegistry* m_registry = nullptr;
    EmiLoaderBindings m_bindings{};
    const machine::ProgramImage* m_entry_image = nullptr;
    std::int32_t m_pending_emi_slot = -1;
    std::int32_t m_pending_emi_entry = -1;
};

bool InstallEmiLoader(machine::OverlayRegistry& registry, psx::IDiscSource& disc,
                      const EmiLoaderBindings& bindings);

}
