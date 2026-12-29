#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>

#if UINTPTR_MAX == 0xFFFFFFFFu
  #define CORE_PTR32 1
#else
  #define CORE_PTR32 0
#endif

#if defined(_WIN32)
  #define CORE_EXPORT __declspec(dllexport)
#else
  #define CORE_EXPORT __attribute__((visibility("default")))
#endif

namespace core
{

std::FILE* OpenFilePlatform(const std::filesystem::path& file_path, const char* mode);

bool SeekFilePlatform(std::FILE* file, std::int64_t offset) noexcept;

bool ReplaceFileAtomicPlatform(const std::filesystem::path& from, const std::filesystem::path& to,
                               std::string* error_out);

struct ProcessImageRange
{
    std::uintptr_t begin = 0U;
    std::uintptr_t end = 0U;
};

[[nodiscard]] ProcessImageRange MainExecutableImageRange() noexcept;
[[nodiscard]] ProcessImageRange ImageRangeForAddress(const void* address) noexcept;

struct MappedFileView
{
    const std::uint8_t* data = nullptr;
    std::size_t size = 0U;
    void* os_handle = nullptr;
};

[[nodiscard]] bool MapReadOnlyFilePlatform(const std::filesystem::path& file_path,
                                           MappedFileView& out, bool sequential = false) noexcept;

void UnmapReadOnlyFilePlatform(MappedFileView& view) noexcept;

[[nodiscard]] const char* GetEnv(const char* name) noexcept;

} // namespace core
