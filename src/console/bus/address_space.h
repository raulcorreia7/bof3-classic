#pragma once

#include <cstddef>
#include <cstdint>

namespace psx
{
inline constexpr std::uint32_t ram_base = 0x80000000u;
inline constexpr std::uint32_t ram_size = 0x00200000u;
inline constexpr std::uint32_t scratchpad_base = 0x1F800000u;
inline constexpr std::uint32_t scratchpad_size = 0x00000400u;

void ResetGuestRam() noexcept;
void SeedKernelRam();
void ClearResidentRegions() noexcept;
void RegisterResidentRegion(std::uint8_t* host_base, std::size_t size) noexcept;
void RegisterModuleImage(const void* address) noexcept;

inline bool InRam(std::uint32_t address)
{
    return address - ram_base < ram_size;
}

inline bool InScratchpad(std::uint32_t address)
{
    return address - scratchpad_base < scratchpad_size;
}

std::uint8_t* HostPointer(std::uint32_t address);
std::uint32_t GuestAddress(const void* host);
std::uint32_t PackableGuestAddress(const void* host);
std::uint64_t EncodeGpuTagAddress(const void* host) noexcept;
void* DecodeGpuTagAddress(std::uint64_t addr) noexcept;

}
