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
MemoryArenas* s_active_arenas = nullptr;
#if CORE_PTR32
constexpr std::uint32_t kScratchPtrDelta1 = 0U;
constexpr std::uint32_t kScratchPtrDelta2 = 0U;
#else
constexpr std::uint32_t kScratchPtrDelta1 = 4U;
constexpr std::uint32_t kScratchPtrDelta2 = 8U;
#endif

std::uint32_t AdjustScratchOffset(std::uint32_t off, bool external, bool to_host) noexcept
{
    if (!external || (to_host && off == kArenaScratchpadBytes))
    {
        return off;
    }
    constexpr std::uint32_t kAfterArea = 0x14U;
    constexpr std::uint32_t kAfterSelf = 0x48U;
    if (to_host)
    {
        return off >= kAfterSelf ? off + kScratchPtrDelta2
                                 : (off >= kAfterArea ? off + kScratchPtrDelta1 : off);
    }
    return off >= kAfterSelf + kScratchPtrDelta2
               ? off - kScratchPtrDelta2
               : (off >= kAfterArea + kScratchPtrDelta1 ? off - kScratchPtrDelta1 : off);
}

}

MemoryArenas& DefaultArenas()
{
    static MemoryArenas s_default_arenas;
    return s_default_arenas;
}

void MemoryArenas::BindExternal(std::uint8_t* slab, std::uint8_t* scratchpad) noexcept
{
    m_external_slab = slab;
    m_external_scratchpad = scratchpad;
    if (slab != nullptr)
    {
        m_slab.reset();
    }
}

void BindDefaultArenas(std::uint8_t* slab, std::uint8_t* scratchpad) noexcept
{
    DefaultArenas().BindExternal(slab, scratchpad);
    if (s_active_arenas != nullptr && s_active_arenas != &DefaultArenas())
    {
        s_active_arenas->BindExternal(slab, scratchpad);
    }
}

static_assert(kArenaTotalBytes % kArenaAlign == 0U);
static_assert(kArenaScratchpadBytes % kArenaAlign == 0U);

void MemoryArenas::EnsureOwnSlab() const
{
    if (m_external_slab == nullptr && !m_slab)
    {
        m_slab = std::make_unique<AlignedBlock[]>(kArenaBlockCount);
    }
}

const std::uint8_t* MemoryArenas::SlabData() const noexcept
{
    EnsureOwnSlab();
    return m_external_slab != nullptr ? m_external_slab : m_slab[0].bytes.data();
}

std::uint8_t* MemoryArenas::SlabData() noexcept
{
    return const_cast<std::uint8_t*>(std::as_const(*this).SlabData());
}

const std::uint8_t* MemoryArenas::ScratchpadData() const noexcept
{
    return m_external_scratchpad != nullptr ? m_external_scratchpad : m_scratchpad.data();
}

std::uint8_t* MemoryArenas::ScratchpadData() noexcept
{
    return const_cast<std::uint8_t*>(std::as_const(*this).ScratchpadData());
}

void MemoryArenas::Reset() noexcept
{
    if (m_external_slab != nullptr || m_slab != nullptr)
    {
        std::memset(SlabData(), 0, kArenaTotalBytes);
    }
    std::memset(ScratchpadData(), 0, kArenaScratchpadBytes + kArenaAlign);
}

std::span<std::uint8_t> MemoryArenas::Region(ArenaId id) noexcept
{
    const auto view = std::as_const(*this).Region(id);
    return {const_cast<std::uint8_t*>(view.data()), view.size()};
}

std::span<const std::uint8_t> MemoryArenas::Region(ArenaId id) const noexcept
{
    const auto idx = static_cast<std::size_t>(id);
    if (idx >= kArenaCount)
    {
        return {};
    }
    const ArenaDesc& desc = kArenaTable[idx];
    return {SlabData() + (desc.ps1_base - kArenaRangeBase), desc.size};
}

std::span<std::uint8_t> MemoryArenas::Scratchpad() noexcept
{
    return {ScratchpadData(), kArenaScratchpadBytes};
}

std::span<const std::uint8_t> MemoryArenas::Scratchpad() const noexcept
{
    return {ScratchpadData(), kArenaScratchpadBytes};
}

std::uint8_t* MemoryArenas::Resolve(std::uint32_t ps1_addr) noexcept
{
    return const_cast<std::uint8_t*>(std::as_const(*this).Resolve(ps1_addr));
}

const std::uint8_t* MemoryArenas::Resolve(std::uint32_t ps1_addr) const noexcept
{
    if (ps1_addr >= kArenaRangeBase && ps1_addr < kArenaRangeEnd)
    {
        return SlabData() + (ps1_addr - kArenaRangeBase);
    }
    if (ps1_addr >= kArenaScratchpadBase &&
        ps1_addr - kArenaScratchpadBase <= kArenaScratchpadBytes)
    {
        return ScratchpadData() + AdjustScratchOffset(ps1_addr - kArenaScratchpadBase,
                                                      m_external_scratchpad != nullptr, true);
    }
    return nullptr;
}

std::uint32_t MemoryArenas::GuestAddress(const void* host) const noexcept
{
    const auto addr = reinterpret_cast<std::uintptr_t>(host);
    if (m_external_slab != nullptr || m_slab != nullptr)
    {
        const auto slab_base = reinterpret_cast<std::uintptr_t>(SlabData());
        if (addr >= slab_base && addr - slab_base < kArenaTotalBytes)
        {
            return kArenaRangeBase + static_cast<std::uint32_t>(addr - slab_base);
        }
    }
    const auto sp_base = reinterpret_cast<std::uintptr_t>(ScratchpadData());
    const bool external = m_external_scratchpad != nullptr;
    const std::size_t sp_limit =
        external ? (kArenaScratchpadBytes + kScratchPtrDelta2) : kArenaScratchpadBytes;
    if (addr >= sp_base && addr - sp_base <= sp_limit)
    {
        const auto host_off = static_cast<std::uint32_t>(addr - sp_base);
        return kArenaScratchpadBase + AdjustScratchOffset(host_off, external, false);
    }
    return 0U;
}

MemoryArenas* ActiveArenas()
{
    if (s_active_arenas == nullptr)
    {
        s_active_arenas = &DefaultArenas();
    }
    return s_active_arenas;
}

MemoryArenas* SetActiveArenas(MemoryArenas* arenas) noexcept
{
    return std::exchange(s_active_arenas, arenas);
}

}
