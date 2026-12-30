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
constexpr std::size_t kGuestRamAlign = 16;
constexpr std::size_t kMaxResidentRegions = 16384U;
constexpr std::uint32_t kResidentWindowBase = 0x40000000U;
constexpr std::uint32_t kResidentWindowSize = 0x40000000U;
constexpr std::uint32_t kModuleWindowBase = 0x20000000U;
constexpr std::uint32_t kModuleWindowSize = 0x08000000U;
constexpr std::uint32_t kStaticWindowBase = 0x30000000U;
constexpr std::uint32_t kStaticWindowHalf = 0x08000000U;
constexpr std::uint64_t kGpuTagTermAddr = 0x00FFFFFFFFFFFFFFULL;
[[maybe_unused]] constexpr std::uint64_t kGpuTagGuestBit = 0x0000000100000000ULL;

alignas(kGuestRamAlign) std::uint8_t s_static_anchor = 0U;

struct ResidentRegion
{
    std::uintptr_t host_begin = 0U;
    std::size_t size = 0U;
    std::uint32_t guest_base = 0U;
};

alignas(kGuestRamAlign) std::array<std::uint8_t, kRamSize> s_guest_ram{};

std::array<ResidentRegion, kMaxResidentRegions> s_resident_regions{};
std::array<ResidentRegion, kMaxResidentRegions> s_resident_host_index{};
std::size_t s_resident_region_count = 0U;
std::uint32_t s_resident_next_offset = 0U;
bool s_resident_host_index_dirty = false;
std::uintptr_t s_resident_min = std::numeric_limits<std::uintptr_t>::max();
std::uintptr_t s_resident_max = 0U;
core::ProcessImageRange s_module_image{};

void EnsureResidentHostIndex() noexcept
{
    if (!s_resident_host_index_dirty)
    {
        return;
    }
    std::copy_n(s_resident_regions.begin(), s_resident_region_count, s_resident_host_index.begin());
    std::ranges::sort(std::span(s_resident_host_index.data(), s_resident_region_count), {},
                      &ResidentRegion::host_begin);
    s_resident_host_index_dirty = false;
}

bool InImageRange(core::ProcessImageRange img, std::uintptr_t addr) noexcept
{
    return img.begin < img.end && addr >= img.begin && addr < img.end;
}

std::uint32_t PackStaticAddress(std::uintptr_t addr) noexcept
{
    if (InImageRange(s_module_image, addr))
    {
        const std::uintptr_t offset = addr - s_module_image.begin;
        if (offset < kModuleWindowSize)
        {
            return kModuleWindowBase + static_cast<std::uint32_t>(offset);
        }
    }
    if (!InImageRange(core::MainExecutableImageRange(), addr))
    {
        return 0U;
    }
    const auto delta =
        static_cast<std::int64_t>(addr) -
        static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(&s_static_anchor));
    constexpr auto kHalfSigned = static_cast<std::int64_t>(kStaticWindowHalf);
    return (delta > -kHalfSigned && delta < kHalfSigned)
               ? (kStaticWindowBase + static_cast<std::uint32_t>(delta))
               : 0U;
}

std::uint8_t* UnpackStaticAddress(std::uint32_t address) noexcept
{
    const core::ProcessImageRange img = core::MainExecutableImageRange();
    const auto anchor = reinterpret_cast<std::uintptr_t>(&s_static_anchor);
    const auto delta =
        static_cast<std::int64_t>(address) - static_cast<std::int64_t>(kStaticWindowBase);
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
    const std::uintptr_t offset = static_cast<std::uintptr_t>(address - kModuleWindowBase);
    return (s_module_image.begin < s_module_image.end &&
            offset < s_module_image.end - s_module_image.begin)
               ? reinterpret_cast<std::uint8_t*>(s_module_image.begin + offset)
               : nullptr;
}
}

void RegisterModuleImage(const void* address) noexcept
{
    s_module_image =
        address != nullptr ? core::ImageRangeForAddress(address) : core::ProcessImageRange{};
}

void ClearResidentRegions() noexcept
{
    s_resident_region_count = 0U;
    s_resident_next_offset = 0U;
    s_resident_host_index_dirty = false;
    s_resident_min = std::numeric_limits<std::uintptr_t>::max();
    s_resident_max = 0U;
}

void RegisterResidentRegion(std::uint8_t* host_base, std::size_t size) noexcept
{
    if (host_base == nullptr || size == 0U || s_resident_region_count >= kMaxResidentRegions)
    {
        return;
    }
    const std::size_t aligned = (size + (kGuestRamAlign - 1U)) & ~(kGuestRamAlign - 1U);
    if (aligned > static_cast<std::size_t>(kResidentWindowSize - s_resident_next_offset))
    {
        return;
    }
    const auto begin = reinterpret_cast<std::uintptr_t>(host_base);
    s_resident_regions[s_resident_region_count++] = ResidentRegion{
        .host_begin = begin,
        .size = size,
        .guest_base = kResidentWindowBase + s_resident_next_offset,
    };
    s_resident_next_offset += static_cast<std::uint32_t>(aligned);
    s_resident_host_index_dirty = true;
    s_resident_min = std::min(s_resident_min, begin);
    s_resident_max = std::max(s_resident_max, begin + size);
}

std::uint8_t* HostPointer(std::uint32_t address)
{
    if (address - kResidentWindowBase < s_resident_next_offset && s_resident_region_count > 0U)
    {
        const std::span regions(s_resident_regions.data(), s_resident_region_count);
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
    if (address - kModuleWindowBase < kModuleWindowSize)
    {
        return UnpackModuleAddress(address);
    }
    if (address - (kStaticWindowBase - kStaticWindowHalf) < 2U * kStaticWindowHalf)
    {
        return UnpackStaticAddress(address);
    }
    if (std::uint8_t* arena_ptr = ActiveArenas()->Resolve(address); arena_ptr != nullptr)
    {
        return arena_ptr;
    }
    return InRam(address) ? (s_guest_ram.data() + (address - kRamBase)) : nullptr;
}

std::uint32_t GuestAddress(const void* host)
{
    if (const std::uint32_t arena_addr = ActiveArenas()->GuestAddress(host); arena_addr != 0U)
    {
        return arena_addr;
    }
    const auto addr = reinterpret_cast<std::uintptr_t>(host);
    const auto ram_base = reinterpret_cast<std::uintptr_t>(s_guest_ram.data());
    return (addr >= ram_base && addr - ram_base < kRamSize)
               ? (kRamBase + static_cast<std::uint32_t>(addr - ram_base))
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
    if (s_resident_region_count > 0U && addr >= s_resident_min && addr < s_resident_max)
    {
        EnsureResidentHostIndex();
        const std::span index(s_resident_host_index.data(), s_resident_region_count);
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
    const auto masked = static_cast<std::uint64_t>(raw) & kGpuTagTermAddr;
    if (masked == kGpuTagTermAddr)
    {
        return kGpuTagTermAddr;
    }
    const std::uint32_t guest = PackableGuestAddress(host);
    if constexpr (sizeof(std::uintptr_t) > 4U)
    {
        return guest != 0U ? static_cast<std::uint64_t>(guest) : masked;
    }
    else
    {
        return guest != 0U ? (kGpuTagGuestBit | static_cast<std::uint64_t>(guest)) : masked;
    }
}

void* DecodeGpuTagAddress(std::uint64_t addr) noexcept
{
    const std::uint64_t masked = addr & kGpuTagTermAddr;
    if (masked == kGpuTagTermAddr || masked == 0ULL)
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
        if ((masked & kGpuTagGuestBit) != 0ULL)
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
    s_guest_ram.fill(0U);
}

void SeedKernelRam()
{
    constexpr std::uint32_t kTcbTable = 0x8000E000U;
    if (std::uint8_t* const dst = HostPointer(0x80000110U); dst != nullptr)
    {
        core::WriteLe32(dst, kTcbTable);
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
