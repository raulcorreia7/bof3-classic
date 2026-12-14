/* SPDX-License-Identifier: MIT */
#include "core/memory.h"

#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstring>

namespace
{
constexpr std::size_t kMaxFormattedLength = 128;
} // namespace

namespace core
{

int AbsInt(int x)
{
    return x < 0 ? -x : x;
}

void* MemoryCopy(void* dst, const void* src, std::size_t n)
{
    return n > 0U ? std::memcpy(dst, src, n) : dst;
}

void* MemoryMove(void* dst, const void* src, std::size_t n)
{
    return n > 0U ? std::memmove(dst, src, n) : dst;
}

void* MemorySet(void* dst, int c, std::size_t n)
{
    return n > 0U ? std::memset(dst, c, n) : dst;
}

std::size_t StringLength(const char* s)
{
    return s != nullptr ? std::strlen(s) : 0U;
}

char* StringCopy(char* dst, const char* src)
{
    return std::strcpy(dst, src != nullptr ? src : "");
}

char* StringCopyN(char* dst, const char* src, std::size_t n)
{
    return n > 0U ? std::strncpy(dst, src != nullptr ? src : "", n) : dst;
}

char* StringAppend(char* dst, const char* src)
{
    return std::strcat(dst, src != nullptr ? src : "");
}

int StringCompare(const char* a, const char* b)
{
    return std::strcmp(a != nullptr ? a : "", b != nullptr ? b : "");
}

int StringCompareN(const char* a, const char* b, std::size_t n)
{
    if (n == 0)
    {
        return 0;
    }
    return std::strncmp(a != nullptr ? a : "", b != nullptr ? b : "", n);
}

} // namespace core

extern "C" int CoreWriteFormatted(char* dst, const char* fmt, ...)
{
    if (dst == nullptr || fmt == nullptr)
    {
        if (dst != nullptr)
        {
            dst[0] = '\0';
        }
        return -1;
    }
    va_list ap;
    va_start(ap, fmt);
    const int n = std::vsnprintf(dst, kMaxFormattedLength + 1U, fmt, ap);
    va_end(ap);
    if (n < 0)
    {
        dst[0] = '\0';
        return -1;
    }
    return n > static_cast<int>(kMaxFormattedLength) ? static_cast<int>(kMaxFormattedLength) : n;
}

extern "C" void* CoreMemoryCopy(void* dst, const void* src, std::size_t n)
{
    return core::MemoryCopy(dst, src, n);
}

extern "C" void* CoreMemoryMove(void* dst, const void* src, std::size_t n)
{
    return core::MemoryMove(dst, src, n);
}

extern "C" void* CoreMemorySet(void* dst, int c, std::size_t n)
{
    return core::MemorySet(dst, c, n);
}
