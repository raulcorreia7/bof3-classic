#pragma once

#include <cstddef>
#include <cstdint>

namespace machine
{

struct StateRegion
{
    void* ptr = nullptr;
    std::size_t size = 0;

    [[nodiscard]] void* ResolvedPtr() const noexcept { return ptr; }

    [[nodiscard]] std::size_t ResolvedSize() const noexcept { return size; }
};

struct ProgramImage
{
    const char* name = nullptr;
    std::uint32_t destination = 0;
    std::uint32_t first_word = 0;
    std::uint32_t code_begin = 0;
    std::uint32_t code_end = 0;
    bool is_resident = false;

    [[nodiscard]] bool HasCodeRange() const { return code_end > code_begin; }

    [[nodiscard]] bool IsActivatable() const { return HasCodeRange(); }
};

} // namespace machine
