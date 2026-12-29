#pragma once

#include <cstdint>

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

struct ProcessImageRange
{
    std::uintptr_t begin = 0U;
    std::uintptr_t end = 0U;
};

[[nodiscard]] ProcessImageRange MainExecutableImageRange() noexcept;
[[nodiscard]] ProcessImageRange ImageRangeForAddress(const void* address) noexcept;
[[nodiscard]] const char* GetEnv(const char* name) noexcept;

} // namespace core
