#include "console/bus/arena.h"

#include "base/os.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <utility>

namespace psx
{
namespace
{
MemoryArenas* active_arenas = nullptr;
#if CORE_PTR32
constexpr std::uint32_t scratch_ptr_delta1 = 0U;
constexpr std::uint32_t scratch_ptr_delta2 = 0U;
#else
constexpr std::uint32_t scratch_ptr_delta1 = 4U;
constexpr std::uint32_t scratch_ptr_delta2 = 8U;
#endif

std::uint32_t AdjustScratchOffset(std::uint32_t off, bool external, bool to_host) noexcept
{
    if (!external || (to_host && off == arena_scratchpad_bytes))
    {
        return off;
    }
    constexpr std::uint32_t after_area = 0x14U;
    constexpr std::uint32_t after_self = 0x48U;
    if (to_host)
    {
        return off >= after_self ? off + scratch_ptr_delta2
                                 : (off >= after_area ? off + scratch_ptr_delta1 : off);
    }
    return off >= after_self + scratch_ptr_delta2
               ? off - scratch_ptr_delta2
               : (off >= after_area + scratch_ptr_delta1 ? off - scratch_ptr_delta1 : off);
}

}

MemoryArenas& DefaultArenas()
{
    static MemoryArenas default_arenas;
    return default_arenas;
}

void MemoryArenas::BindExternal(std::uint8_t* slab, std::uint8_t* scratchpad) noexcept
{
    external_slab_ = slab;
    external_scratchpad_ = scratchpad;
    if (slab != nullptr)
    {
        slab_.reset();
    }
}

void BindDefaultArenas(std::uint8_t* slab, std::uint8_t* scratchpad) noexcept
{
    DefaultArenas().BindExternal(slab, scratchpad);
    if (active_arenas != nullptr && active_arenas != &DefaultArenas())
    {
        active_arenas->BindExternal(slab, scratchpad);
    }
}

static_assert(arena_total_bytes % arena_align == 0U);
static_assert(arena_scratchpad_bytes % arena_align == 0U);

void MemoryArenas::EnsureOwnSlab() const
{
    if (external_slab_ == nullptr && !slab_)
    {
        slab_ = std::make_unique<AlignedBlock[]>(arena_block_count);
    }
}

const std::uint8_t* MemoryArenas::SlabData() const noexcept
{
    EnsureOwnSlab();
    return external_slab_ != nullptr ? external_slab_ : slab_[0].bytes.data();
}

std::uint8_t* MemoryArenas::SlabData() noexcept
{
    return const_cast<std::uint8_t*>(std::as_const(*this).SlabData());
}

const std::uint8_t* MemoryArenas::ScratchpadData() const noexcept
{
    return external_scratchpad_ != nullptr ? external_scratchpad_ : scratchpad_.data();
}

std::uint8_t* MemoryArenas::ScratchpadData() noexcept
{
    return const_cast<std::uint8_t*>(std::as_const(*this).ScratchpadData());
}

void MemoryArenas::Reset() noexcept
{
    if (external_slab_ != nullptr || slab_ != nullptr)
    {
        std::memset(SlabData(), 0, arena_total_bytes);
    }
    std::memset(ScratchpadData(), 0, arena_scratchpad_bytes + arena_align);
}

std::span<std::uint8_t> MemoryArenas::Region(ArenaId id) noexcept
{
    const auto view = std::as_const(*this).Region(id);
    return {const_cast<std::uint8_t*>(view.data()), view.size()};
}

std::span<const std::uint8_t> MemoryArenas::Region(ArenaId id) const noexcept
{
    const auto idx = static_cast<std::size_t>(id);
    if (idx >= arena_count)
    {
        return {};
    }
    const ArenaDesc& desc = arena_table[idx];
    return {SlabData() + (desc.ps1_base - arena_range_base), desc.size};
}

std::uint8_t* MemoryArenas::Resolve(std::uint32_t ps1_addr) noexcept
{
    return const_cast<std::uint8_t*>(std::as_const(*this).Resolve(ps1_addr));
}

const std::uint8_t* MemoryArenas::Resolve(std::uint32_t ps1_addr) const noexcept
{
    if (ps1_addr >= arena_range_base && ps1_addr < arena_range_end)
    {
        return SlabData() + (ps1_addr - arena_range_base);
    }
    if (ps1_addr >= arena_scratchpad_base &&
        ps1_addr - arena_scratchpad_base <= arena_scratchpad_bytes)
    {
        return ScratchpadData() + AdjustScratchOffset(ps1_addr - arena_scratchpad_base,
                                                      external_scratchpad_ != nullptr, true);
    }
    return nullptr;
}

std::uint32_t MemoryArenas::GuestAddress(const void* host) const noexcept
{
    const auto addr = reinterpret_cast<std::uintptr_t>(host);
    if (external_slab_ != nullptr || slab_ != nullptr)
    {
        const auto slab_base = reinterpret_cast<std::uintptr_t>(SlabData());
        if (addr >= slab_base && addr - slab_base < arena_total_bytes)
        {
            return arena_range_base + static_cast<std::uint32_t>(addr - slab_base);
        }
    }
    const auto sp_base = reinterpret_cast<std::uintptr_t>(ScratchpadData());
    const bool external = external_scratchpad_ != nullptr;
    const std::size_t sp_limit =
        external ? (arena_scratchpad_bytes + scratch_ptr_delta2) : arena_scratchpad_bytes;
    if (addr >= sp_base && addr - sp_base <= sp_limit)
    {
        const auto host_off = static_cast<std::uint32_t>(addr - sp_base);
        return arena_scratchpad_base + AdjustScratchOffset(host_off, external, false);
    }
    return 0U;
}

MemoryArenas* ActiveArenas()
{
    if (active_arenas == nullptr)
    {
        active_arenas = &DefaultArenas();
    }
    return active_arenas;
}

MemoryArenas* SetActiveArenas(MemoryArenas* arenas) noexcept
{
    return std::exchange(active_arenas, arenas);
}

}
