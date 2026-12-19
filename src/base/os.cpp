#include "base/os.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>

#if CORE_PLATFORM_LINUX
  #include <fcntl.h>
  #include <link.h>
  #include <sys/mman.h>
  #include <sys/stat.h>
  #include <sys/types.h>
  #include <unistd.h>
#elif CORE_PLATFORM_MACOS
  #include <mach-o/dyld.h>
  #include <mach-o/loader.h>

  #include <fcntl.h>
  #include <stdio.h> // NOLINT(modernize-deprecated-headers)
  #include <sys/mman.h>
  #include <sys/stat.h>
  #include <sys/types.h>
  #include <unistd.h>
#elif CORE_PLATFORM_WINDOWS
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
#else
  #include <fcntl.h>
  #include <stdio.h> // NOLINT(modernize-deprecated-headers)
  #include <sys/mman.h>
  #include <sys/stat.h>
  #include <unistd.h>
#endif

namespace core
{

std::FILE* OpenFilePlatform(const std::filesystem::path& file_path, const char* mode)
{
    if (mode == nullptr)
    {
        return nullptr;
    }
#if CORE_PLATFORM_WINDOWS
    std::wstring wmode;
    for (const char* p = mode; *p != '\0'; ++p)
    {
        wmode.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*p)));
    }
    return _wfopen(file_path.c_str(), wmode.c_str());
#else
    return std::fopen(file_path.c_str(), mode);
#endif
}

bool SeekFilePlatform(std::FILE* file, std::int64_t offset) noexcept
{
    if (file == nullptr || offset < 0)
    {
        return false;
    }
#if CORE_PLATFORM_WINDOWS
    return _fseeki64(file, offset, SEEK_SET) == 0;
#else
    return fseeko(file, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
}

bool ReplaceFileAtomicPlatform(const std::filesystem::path& from, const std::filesystem::path& to,
                               std::string* error_out)
{
#if CORE_PLATFORM_WINDOWS
    if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ==
        0)
    {
        if (error_out != nullptr)
        {
            *error_out = "cannot rename \"" + from.string() + "\" to \"" + to.string() + "\"";
        }
        return false;
    }
    return true;
#else
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    if (ec)
    {
        if (error_out != nullptr)
        {
            *error_out = "cannot rename \"" + from.string() + "\" to \"" + to.string() +
                         "\": " + ec.message();
        }
        return false;
    }
    return true;
#endif
}

namespace
{
#if CORE_PLATFORM_WINDOWS
bool MapReadOnlyImpl(const std::filesystem::path& file_path, MappedFileView& out,
                     bool sequential) noexcept
{
    const DWORD flags =
        FILE_ATTRIBUTE_NORMAL | (sequential ? FILE_FLAG_SEQUENTIAL_SCAN : FILE_FLAG_RANDOM_ACCESS);
    HANDLE file = CreateFileW(file_path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, flags, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        return false;
    }
    LARGE_INTEGER file_size{};
    if (GetFileSizeEx(file, &file_size) == 0 || file_size.QuadPart <= 0)
    {
        CloseHandle(file);
        return false;
    }
    HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    CloseHandle(file);
    if (mapping == nullptr)
    {
        return false;
    }
    const void* base = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    if (base == nullptr)
    {
        CloseHandle(mapping);
        return false;
    }
    out.data = static_cast<const std::uint8_t*>(base);
    out.size = static_cast<std::size_t>(file_size.QuadPart);
    out.os_handle = mapping;
    return true;
}
#else
bool MapReadOnlyImpl(const std::filesystem::path& file_path, MappedFileView& out,
                     bool sequential) noexcept
{
    const int fd = ::open(file_path.c_str(), O_RDONLY);
    if (fd < 0)
    {
        return false;
    }
    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0)
    {
        ::close(fd);
        return false;
    }
    const auto size = static_cast<std::size_t>(st.st_size);
    void* base = ::mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
    ::close(fd);
    if (base == MAP_FAILED)
    {
        return false;
    }
    (void)::madvise(base, size, sequential ? MADV_SEQUENTIAL : MADV_RANDOM);
    out.data = static_cast<const std::uint8_t*>(base);
    out.size = size;
    return true;
}
#endif
}

bool MapReadOnlyFilePlatform(const std::filesystem::path& file_path, MappedFileView& out,
                             bool sequential) noexcept
{
    out = {};
    return MapReadOnlyImpl(file_path, out, sequential);
}

void UnmapReadOnlyFilePlatform(MappedFileView& view) noexcept
{
    if (view.data != nullptr)
    {
#if CORE_PLATFORM_WINDOWS
        UnmapViewOfFile(view.data);
        if (view.os_handle != nullptr)
        {
            CloseHandle(static_cast<HANDLE>(view.os_handle));
        }
#else
        ::munmap(const_cast<std::uint8_t*>(view.data), view.size);
#endif
    }
    view = {};
}

namespace
{
#if CORE_PLATFORM_LINUX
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
    for (ElfW(Half) i = 0; i < info->dlpi_phnum; ++i)
    {
        const ElfW(Phdr) & ph = info->dlpi_phdr[i];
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
#endif

ProcessImageRange ComputeImageRange(const void* address) noexcept
{
#if CORE_PLATFORM_LINUX
    ModuleSearch search{.target_address = reinterpret_cast<std::uintptr_t>(address)};
    dl_iterate_phdr(&FindModuleCallback, &search);
    if (search.found && search.module_base < search.module_end)
    {
        return {.begin = search.module_base, .end = search.module_end};
    }
#elif CORE_PLATFORM_WINDOWS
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
#elif CORE_PLATFORM_MACOS
    const std::uint32_t count = _dyld_image_count();
    const auto target = reinterpret_cast<std::uintptr_t>(address);
    for (std::uint32_t idx = 0U; idx < count; ++idx)
    {
        if (address == nullptr && idx > 0U)
        {
            break;
        }
        const auto* header = reinterpret_cast<const mach_header_64*>(_dyld_get_image_header(idx));
        if (header == nullptr || header->magic != MH_MAGIC_64)
        {
            continue;
        }
        const auto slide = static_cast<std::uintptr_t>(_dyld_get_image_vmaddr_slide(idx));
        const auto* cmd = reinterpret_cast<const load_command*>(header + 1);
        std::uintptr_t min_addr = std::numeric_limits<std::uintptr_t>::max();
        std::uintptr_t max_addr = 0U;
        bool contains_target = address == nullptr;
        for (std::uint32_t i = 0U; i < header->ncmds; ++i)
        {
            if (cmd->cmd == LC_SEGMENT_64)
            {
                const auto* seg = reinterpret_cast<const segment_command_64*>(cmd);
                if (seg->vmsize > 0U && std::string_view(seg->segname) != "__PAGEZERO")
                {
                    const auto seg_begin = slide + static_cast<std::uintptr_t>(seg->vmaddr);
                    const auto seg_end = seg_begin + static_cast<std::uintptr_t>(seg->vmsize);
                    min_addr = std::min(min_addr, seg_begin);
                    max_addr = std::max(max_addr, seg_end);
                    if (target >= seg_begin && target < seg_end)
                    {
                        contains_target = true;
                    }
                }
            }
            cmd = reinterpret_cast<const load_command*>(reinterpret_cast<const std::uint8_t*>(cmd) +
                                                        cmd->cmdsize);
        }
        if (contains_target && min_addr < max_addr)
        {
            return {.begin = min_addr, .end = max_addr};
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
    static const ProcessImageRange s_range = ComputeMainExecutableImageRange();
    return s_range;
}

ProcessImageRange ImageRangeForAddress(const void* address) noexcept
{
    return address != nullptr ? ComputeImageRange(address) : MainExecutableImageRange();
}

std::string SharedLibraryFilename(std::string_view stem)
{
#if CORE_PLATFORM_WINDOWS
    constexpr std::string_view kSuffix = ".dll";
#elif CORE_PLATFORM_MACOS
    constexpr std::string_view kSuffix = ".dylib";
#else
    constexpr std::string_view kSuffix = ".so";
#endif
    std::string name;
    name.reserve(stem.size() + kSuffix.size());
    name.append(stem);
    name.append(kSuffix);
    return name;
}

const char* GetEnv(const char* name) noexcept
{
    return name != nullptr ? std::getenv(name) : nullptr;
}

}
