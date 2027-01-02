#include "base/os.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>

#if defined(_WIN32)
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
// clang-format off
#include <windows.h>
#include <psapi.h>
// clang-format on
#elif defined(__linux__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__) || \
    defined(__DragonFly__)
  #include <elf.h>
  #include <link.h>
#elif defined(__APPLE__) && defined(__MACH__)
  #include <mach-o/dyld.h>
  #include <mach-o/loader.h>

  #include <string_view>
#endif

namespace core
{
namespace
{
#if defined(__linux__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__) ||   \
    defined(__DragonFly__)
struct ModuleSearch
{
    std::uintptr_t target_address = 0U;
    std::uintptr_t module_base = 0U;
    std::uintptr_t module_end = 0U;
    bool found = false;
};

int FindModuleCallback(dl_phdr_info* info, [[maybe_unused]] std::size_t size, void* data)
{
    auto* out = static_cast<ModuleSearch*>(data);
    if (info == nullptr || info->dlpi_phdr == nullptr || out == nullptr)
    {
        return 0;
    }
    std::uintptr_t min_vaddr = std::numeric_limits<std::uintptr_t>::max();
    std::uintptr_t max_vaddr = 0U;
    bool has_load = false;
    bool contains_target = out->target_address == 0U;
    const auto bias = static_cast<std::uintptr_t>(info->dlpi_addr);
    for (decltype(info->dlpi_phnum) i = 0; i < info->dlpi_phnum; ++i)
    {
        const auto& ph = info->dlpi_phdr[i];
        if (ph.p_type != PT_LOAD)
        {
            continue;
        }
        const auto vaddr = static_cast<std::uintptr_t>(ph.p_vaddr);
        const auto seg_begin = bias + vaddr;
        const auto seg_end = seg_begin + static_cast<std::uintptr_t>(ph.p_memsz);
        min_vaddr = std::min(min_vaddr, vaddr);
        max_vaddr = std::max(max_vaddr, vaddr + static_cast<std::uintptr_t>(ph.p_memsz));
        if (out->target_address >= seg_begin && out->target_address < seg_end)
        {
            contains_target = true;
        }
        has_load = true;
    }
    if (has_load && contains_target)
    {
        out->module_base = bias + min_vaddr;
        out->module_end = bias + max_vaddr;
        out->found = true;
        return 1;
    }
    return out->target_address == 0U ? 1 : 0;
}
#elif defined(__APPLE__) && defined(__MACH__)
  #if defined(__LP64__)
using MachHeader = mach_header_64;
using SegmentCommand = segment_command_64;
constexpr std::uint32_t mach_magic = MH_MAGIC_64;
constexpr std::uint32_t lc_segment = LC_SEGMENT_64;
  #else
using MachHeader = mach_header;
using SegmentCommand = segment_command;
constexpr std::uint32_t mach_magic = MH_MAGIC;
constexpr std::uint32_t lc_segment = LC_SEGMENT;
  #endif

ProcessImageRange ScanMachOImage(const MachHeader* header, std::uintptr_t slide,
                                 const void* address) noexcept
{
    const auto target = reinterpret_cast<std::uintptr_t>(address);
    const auto* cmd = reinterpret_cast<const load_command*>(header + 1);
    std::uintptr_t min_addr = std::numeric_limits<std::uintptr_t>::max();
    std::uintptr_t max_addr = 0U;
    bool contains_target = address == nullptr;
    for (std::uint32_t i = 0U; i < header->ncmds; ++i)
    {
        if (cmd->cmd == lc_segment)
        {
            const auto* seg = reinterpret_cast<const SegmentCommand*>(cmd);
            if (seg->vmsize > 0U && std::string_view(seg->segname) != "__PAGEZERO")
            {
                const auto seg_begin = slide + static_cast<std::uintptr_t>(seg->vmaddr);
                const auto seg_end = seg_begin + static_cast<std::uintptr_t>(seg->vmsize);
                min_addr = std::min(min_addr, seg_begin);
                max_addr = std::max(max_addr, seg_end);
                contains_target = contains_target || (target >= seg_begin && target < seg_end);
            }
        }
        cmd = reinterpret_cast<const load_command*>(reinterpret_cast<const std::uint8_t*>(cmd) +
                                                    cmd->cmdsize);
    }
    return (contains_target && min_addr < max_addr)
               ? ProcessImageRange{.begin = min_addr, .end = max_addr}
               : ProcessImageRange{};
}
#endif

ProcessImageRange ComputeImageRange(const void* address) noexcept
{
#if defined(__linux__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__) ||   \
    defined(__DragonFly__)
    ModuleSearch search{.target_address = reinterpret_cast<std::uintptr_t>(address)};
    dl_iterate_phdr(&FindModuleCallback, &search);
    if (search.found && search.module_base < search.module_end)
    {
        return {.begin = search.module_base, .end = search.module_end};
    }
#elif defined(_WIN32)
    HMODULE mod_handle = nullptr;
    if (address == nullptr)
    {
        mod_handle = GetModuleHandleW(nullptr);
    }
    else
    {
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCWSTR>(address), &mod_handle);
    }
    MODULEINFO mod{};
    if (mod_handle != nullptr &&
        GetModuleInformation(GetCurrentProcess(), mod_handle, &mod, sizeof(mod)) != 0)
    {
        const auto base = reinterpret_cast<std::uintptr_t>(mod.lpBaseOfDll);
        return {.begin = base, .end = base + static_cast<std::uintptr_t>(mod.SizeOfImage)};
    }
#elif defined(__APPLE__) && defined(__MACH__)
    const std::uint32_t count = _dyld_image_count();
    for (std::uint32_t idx = 0U; idx < count; ++idx)
    {
        if (address == nullptr && idx > 0U)
        {
            break;
        }
        const auto* header = reinterpret_cast<const MachHeader*>(_dyld_get_image_header(idx));
        if (header == nullptr || header->magic != mach_magic)
        {
            continue;
        }
        const auto slide = static_cast<std::uintptr_t>(_dyld_get_image_vmaddr_slide(idx));
        if (const ProcessImageRange range = ScanMachOImage(header, slide, address);
            range.begin < range.end)
        {
            return range;
        }
    }
#else
    (void)address;
#endif
    return {};
}

ProcessImageRange ComputeMainExecutableImageRange() noexcept
{
#if defined(__ANDROID__)
    // Android apps run inside a shared library, not the main executable.
    return ComputeImageRange(reinterpret_cast<const void*>(&ComputeMainExecutableImageRange));
#else
    return ComputeImageRange(nullptr);
#endif
}
}

ProcessImageRange MainExecutableImageRange() noexcept
{
    static const ProcessImageRange range = ComputeMainExecutableImageRange();
    return range;
}

ProcessImageRange ImageRangeForAddress(const void* address) noexcept
{
    return address != nullptr ? ComputeImageRange(address) : MainExecutableImageRange();
}

const char* GetEnv(const char* name) noexcept
{
    return name != nullptr ? std::getenv(name) : nullptr;
}

}
