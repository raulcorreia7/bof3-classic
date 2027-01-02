#include "console/bus/address_space.h"

#include "base/endian.h"
#include "base/os.h"
#include "console/bus/arena.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

namespace psx
{
namespace
{
constexpr std::size_t guest_ram_align = 16;
constexpr std::size_t max_resident_regions = 16384U;
constexpr std::uint32_t resident_window_base = 0x40000000U;
constexpr std::uint32_t resident_window_size = 0x40000000U;
constexpr std::uint32_t module_window_base = 0x20000000U;
constexpr std::uint32_t module_window_size = 0x08000000U;
constexpr std::uint32_t static_window_base = 0x30000000U;
constexpr std::uint32_t static_window_half = 0x08000000U;
constexpr std::uint64_t gpu_tag_term_addr = 0x00FFFFFFFFFFFFFFULL;
[[maybe_unused]] constexpr std::uint64_t gpu_tag_guest_bit = 0x0000000100000000ULL;

alignas(guest_ram_align) std::uint8_t static_anchor = 0U;

struct ResidentRegion
{
    std::uintptr_t host_begin = 0U;
    std::size_t size = 0U;
    std::uint32_t guest_base = 0U;
};

alignas(guest_ram_align) std::array<std::uint8_t, ram_size> guest_ram{};

std::array<ResidentRegion, max_resident_regions> resident_regions{};
std::array<ResidentRegion, max_resident_regions> resident_host_index{};
std::size_t resident_region_count = 0U;
std::uint32_t resident_next_offset = 0U;
bool resident_host_index_dirty = false;
std::uintptr_t resident_min = std::numeric_limits<std::uintptr_t>::max();
std::uintptr_t resident_max = 0U;
core::ProcessImageRange module_image{};

void EnsureResidentHostIndex() noexcept
{
    if (!resident_host_index_dirty)
    {
        return;
    }
    std::copy_n(resident_regions.begin(), resident_region_count, resident_host_index.begin());
    std::ranges::sort(std::span(resident_host_index.data(), resident_region_count), {},
                      &ResidentRegion::host_begin);
    resident_host_index_dirty = false;
}

bool InImageRange(core::ProcessImageRange img, std::uintptr_t addr) noexcept
{
    return img.begin < img.end && addr >= img.begin && addr < img.end;
}

std::uint32_t PackStaticAddress(std::uintptr_t addr) noexcept
{
    if (InImageRange(module_image, addr))
    {
        const std::uintptr_t offset = addr - module_image.begin;
        if (offset < module_window_size)
        {
            return module_window_base + static_cast<std::uint32_t>(offset);
        }
    }
    if (!InImageRange(core::MainExecutableImageRange(), addr))
    {
        return 0U;
    }
    const auto delta = static_cast<std::int64_t>(addr) -
                       static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(&static_anchor));
    constexpr auto half_signed = static_cast<std::int64_t>(static_window_half);
    return (delta > -half_signed && delta < half_signed)
               ? (static_window_base + static_cast<std::uint32_t>(delta))
               : 0U;
}

std::uint8_t* UnpackStaticAddress(std::uint32_t address) noexcept
{
    const core::ProcessImageRange img = core::MainExecutableImageRange();
    const auto anchor = reinterpret_cast<std::uintptr_t>(&static_anchor);
    const auto delta =
        static_cast<std::int64_t>(address) - static_cast<std::int64_t>(static_window_base);
    if (delta < 0)
    {
        const auto neg = static_cast<std::uint64_t>(-delta);
        if (neg > static_cast<std::uint64_t>(anchor))
        {
            return nullptr;
        }
        const auto host_addr = anchor - static_cast<std::uintptr_t>(neg);
        return InImageRange(img, host_addr) ? reinterpret_cast<std::uint8_t*>(host_addr) : nullptr;
    }
    const auto pos = static_cast<std::uint64_t>(delta);
    if (pos > static_cast<std::uint64_t>(std::numeric_limits<std::uintptr_t>::max() - anchor))
    {
        return nullptr;
    }
    const auto host_addr = anchor + static_cast<std::uintptr_t>(pos);
    return InImageRange(img, host_addr) ? reinterpret_cast<std::uint8_t*>(host_addr) : nullptr;
}

std::uint8_t* UnpackModuleAddress(std::uint32_t address) noexcept
{
    const std::uintptr_t offset = static_cast<std::uintptr_t>(address - module_window_base);
    return (module_image.begin < module_image.end && offset < module_image.end - module_image.begin)
               ? reinterpret_cast<std::uint8_t*>(module_image.begin + offset)
               : nullptr;
}
}

void RegisterModuleImage(const void* address) noexcept
{
    module_image =
        address != nullptr ? core::ImageRangeForAddress(address) : core::ProcessImageRange{};
}

void ClearResidentRegions() noexcept
{
    resident_region_count = 0U;
    resident_next_offset = 0U;
    resident_host_index_dirty = false;
    resident_min = std::numeric_limits<std::uintptr_t>::max();
    resident_max = 0U;
}

void RegisterResidentRegion(std::uint8_t* host_base, std::size_t size) noexcept
{
    if (host_base == nullptr || size == 0U || resident_region_count >= max_resident_regions)
    {
        return;
    }
    const std::size_t aligned = (size + (guest_ram_align - 1U)) & ~(guest_ram_align - 1U);
    if (aligned > static_cast<std::size_t>(resident_window_size - resident_next_offset))
    {
        return;
    }
    const auto begin = reinterpret_cast<std::uintptr_t>(host_base);
    resident_regions[resident_region_count++] = ResidentRegion{
        .host_begin = begin,
        .size = size,
        .guest_base = resident_window_base + resident_next_offset,
    };
    resident_next_offset += static_cast<std::uint32_t>(aligned);
    resident_host_index_dirty = true;
    resident_min = std::min(resident_min, begin);
    resident_max = std::max(resident_max, begin + size);
}

std::uint8_t* HostPointer(std::uint32_t address)
{
    if (address - resident_window_base < resident_next_offset && resident_region_count > 0U)
    {
        const std::span regions(resident_regions.data(), resident_region_count);
        const auto it = std::ranges::upper_bound(regions, address, {}, &ResidentRegion::guest_base);
        if (it != regions.begin())
        {
            const ResidentRegion& r = *(it - 1);
            const std::uint32_t off = address - r.guest_base;
            if (off < r.size)
            {
                return reinterpret_cast<std::uint8_t*>(r.host_begin) + off;
            }
        }
        return nullptr;
    }
    if (address - module_window_base < module_window_size)
    {
        return UnpackModuleAddress(address);
    }
    if (address - (static_window_base - static_window_half) < 2U * static_window_half)
    {
        return UnpackStaticAddress(address);
    }
    if (std::uint8_t* arena_ptr = ActiveArenas()->Resolve(address); arena_ptr != nullptr)
    {
        return arena_ptr;
    }
    return InRam(address) ? (guest_ram.data() + (address - ram_base)) : nullptr;
}

std::uint32_t GuestAddress(const void* host)
{
    if (const std::uint32_t arena_addr = ActiveArenas()->GuestAddress(host); arena_addr != 0U)
    {
        return arena_addr;
    }
    const auto addr = reinterpret_cast<std::uintptr_t>(host);
    const auto host_ram_base = reinterpret_cast<std::uintptr_t>(guest_ram.data());
    return (addr >= host_ram_base && addr - host_ram_base < ram_size)
               ? (ram_base + static_cast<std::uint32_t>(addr - host_ram_base))
               : 0U;
}

std::uint32_t PackableGuestAddress(const void* host)
{
    if (host == nullptr)
    {
        return 0U;
    }
    if (const std::uint32_t guest = GuestAddress(host); guest != 0U)
    {
        return guest;
    }
    const auto addr = reinterpret_cast<std::uintptr_t>(host);
    if (resident_region_count > 0U && addr >= resident_min && addr < resident_max)
    {
        EnsureResidentHostIndex();
        const std::span index(resident_host_index.data(), resident_region_count);
        const auto it = std::ranges::upper_bound(index, addr, {}, &ResidentRegion::host_begin);
        if (it != index.begin())
        {
            const ResidentRegion& e = *(it - 1);
            if (addr >= e.host_begin && addr - e.host_begin < e.size)
            {
                return e.guest_base + static_cast<std::uint32_t>(addr - e.host_begin);
            }
        }
    }
    return PackStaticAddress(addr);
}

std::uint64_t EncodeGpuTagAddress(const void* host) noexcept
{
    const auto raw = reinterpret_cast<std::uintptr_t>(host);
    if (raw == 0U)
    {
        return 0ULL;
    }
    const auto masked = static_cast<std::uint64_t>(raw) & gpu_tag_term_addr;
    if (masked == gpu_tag_term_addr)
    {
        return gpu_tag_term_addr;
    }
    const std::uint32_t guest = PackableGuestAddress(host);
    if constexpr (sizeof(std::uintptr_t) > 4U)
    {
        return guest != 0U ? static_cast<std::uint64_t>(guest) : masked;
    }
    else
    {
        return guest != 0U ? (gpu_tag_guest_bit | static_cast<std::uint64_t>(guest)) : masked;
    }
}

void* DecodeGpuTagAddress(std::uint64_t addr) noexcept
{
    const std::uint64_t masked = addr & gpu_tag_term_addr;
    if (masked == gpu_tag_term_addr || masked == 0ULL)
    {
        return nullptr;
    }
    if constexpr (sizeof(std::uintptr_t) > 4U)
    {
        if ((masked >> 32U) == 0ULL)
        {
            if (std::uint8_t* host = HostPointer(static_cast<std::uint32_t>(masked));
                host != nullptr)
            {
                return host;
            }
        }
    }
    else
    {
        if ((masked & gpu_tag_guest_bit) != 0ULL)
        {
            if (std::uint8_t* host = HostPointer(static_cast<std::uint32_t>(masked));
                host != nullptr)
            {
                return host;
            }
        }
    }
    return reinterpret_cast<void*>(static_cast<std::uintptr_t>(masked));
}

void ResetGuestRam() noexcept
{
    guest_ram.fill(0U);
}

void SeedKernelRam()
{
    constexpr std::uint32_t tcb_table = 0x8000E000U;
    if (std::uint8_t* const dst = HostPointer(0x80000110U); dst != nullptr)
    {
        core::WriteLe32(dst, tcb_table);
    }
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void* bof3_host_ptr(std::uint32_t address)
    {
        return psx::HostPointer(address);
    }

    std::uint32_t bof3_guest_addr(const void* host)
    {
        return psx::PackableGuestAddress(host);
    }

    std::uint64_t bof3_ot_encode_addr(std::uintptr_t addr)
    {
        return psx::EncodeGpuTagAddress(reinterpret_cast<const void*>(addr));
    }

    void* bof3_ot_decode_addr(std::uint64_t addr)
    {
        return psx::DecodeGpuTagAddress(addr);
    }
}
// NOLINTEND(readability-identifier-naming)
