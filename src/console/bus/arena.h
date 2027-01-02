#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

namespace psx
{

inline constexpr std::size_t arena_count = 16U;
inline constexpr std::size_t arena_align = 16U;
inline constexpr std::uint32_t arena_range_base = 0x80010000U;
inline constexpr std::uint32_t arena_range_end = 0x80140000U;
inline constexpr std::size_t arena_total_bytes = arena_range_end - arena_range_base;
inline constexpr std::uint32_t arena_scratchpad_base = 0x1F800000U;
inline constexpr std::size_t arena_scratchpad_bytes = 0x400U;

enum class ArenaId : std::uint8_t
{
    Text = 0,
    GfxPrim = 1,
    AreaHeight = 2,
    Palette = 3,
    PaletteWork = 4,
    PartySprites = 5,
    SaveSlotRow = 6,
    BmagicScripts = 7,
    AreaScripts = 8,
    Scenes = 9,
    Encounter = 10,
    AreaWork = 11,
    BattleScripts = 12,
    AreaCode = 13,
    MapBundle = 14,
    SndHeap = 15,
};

struct ArenaDesc
{
    ArenaId id = ArenaId::Text;
    std::string_view name{};
    std::uint32_t ps1_base = 0U;
    std::uint32_t size = 0U;
};

inline constexpr std::array<ArenaDesc, arena_count> arena_table{{
    {ArenaId::Text, "text", 0x80010000U, 0x010000U},
    {ArenaId::GfxPrim, "gfx_prim", 0x80020000U, 0x012000U},
    {ArenaId::AreaHeight, "area_height", 0x80032000U, 0x001800U},
    {ArenaId::Palette, "palette", 0x80033800U, 0x004000U},
    {ArenaId::PaletteWork, "palette_work", 0x80037800U, 0x004000U},
    {ArenaId::PartySprites, "party_sprites", 0x8003B800U, 0x086EA0U},
    {ArenaId::SaveSlotRow, "save_slot_row", 0x800C26A0U, 0x001160U},
    {ArenaId::BmagicScripts, "bmagic_scripts", 0x800C3800U, 0x010000U},
    {ArenaId::AreaScripts, "area_scripts", 0x800D3800U, 0x010000U},
    {ArenaId::Scenes, "scenes", 0x800E3800U, 0x000800U},
    {ArenaId::Encounter, "encounter", 0x800E4000U, 0x000800U},
    {ArenaId::AreaWork, "area_work", 0x800E4800U, 0x00C000U},
    {ArenaId::BattleScripts, "battle_scripts", 0x800F0800U, 0x004800U},
    {ArenaId::AreaCode, "area_code", 0x800F5000U, 0x00F000U},
    {ArenaId::MapBundle, "map_bundle", 0x80104000U, 0x016000U},
    {ArenaId::SndHeap, "snd_heap", 0x8011A000U, 0x026000U},
}};

class MemoryArenas
{
public:
    MemoryArenas() noexcept = default;

    void Reset() noexcept;
    void BindExternal(std::uint8_t* slab, std::uint8_t* scratchpad) noexcept;

    [[nodiscard]] std::span<std::uint8_t> Region(ArenaId id) noexcept;
    [[nodiscard]] std::span<const std::uint8_t> Region(ArenaId id) const noexcept;

    [[nodiscard]] std::uint8_t* Resolve(std::uint32_t ps1_addr) noexcept;
    [[nodiscard]] const std::uint8_t* Resolve(std::uint32_t ps1_addr) const noexcept;
    [[nodiscard]] std::uint32_t GuestAddress(const void* host) const noexcept;

private:
    struct alignas(arena_align) AlignedBlock
    {
        std::array<std::uint8_t, arena_align> bytes{};
    };

    static constexpr std::size_t arena_block_count = arena_total_bytes / arena_align;

    void EnsureOwnSlab() const;
    [[nodiscard]] std::uint8_t* SlabData() noexcept;
    [[nodiscard]] const std::uint8_t* SlabData() const noexcept;
    [[nodiscard]] std::uint8_t* ScratchpadData() noexcept;
    [[nodiscard]] const std::uint8_t* ScratchpadData() const noexcept;

    mutable std::unique_ptr<AlignedBlock[]> slab_;
    std::uint8_t* external_slab_ = nullptr;
    std::uint8_t* external_scratchpad_ = nullptr;
    alignas(
        arena_align) std::array<std::uint8_t, arena_scratchpad_bytes + arena_align> scratchpad_{};
};

[[nodiscard]] MemoryArenas* ActiveArenas();
MemoryArenas* SetActiveArenas(MemoryArenas* arenas) noexcept;
void BindDefaultArenas(std::uint8_t* slab, std::uint8_t* scratchpad) noexcept;

}
