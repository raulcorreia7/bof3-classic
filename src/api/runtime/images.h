#pragma once

#include <cstddef>
#include <cstdint>

namespace machine
{

struct StateRegion
{
    void* ptr = nullptr;
    std::size_t size = 0;
    void* const* ptr_slot = nullptr;
    const std::size_t* size_slot = nullptr;

    [[nodiscard]] void* ResolvedPtr() const noexcept
    {
        return ptr != nullptr ? ptr : (ptr_slot != nullptr ? *ptr_slot : nullptr);
    }

    [[nodiscard]] std::size_t ResolvedSize() const noexcept
    {
        return size_slot != nullptr ? *size_slot : size;
    }
};

struct StatePointerSpan
{
    std::uint32_t region_index = 0;
    std::uint32_t base_offset = 0;
    std::uint32_t stride = 0;
    std::uint32_t count = 1;
};

struct ProgramImage
{
    const char* name = nullptr;
    const char* disc_id = nullptr;
    std::uint32_t destination = 0;
    std::uint32_t first_word = 0;
    std::uint32_t code_begin = 0;
    std::uint32_t code_end = 0;
    std::int32_t emi_slot = -1;
    std::int32_t emi_entry = -1;
    bool is_resident = false;

    [[nodiscard]] bool HasCodeRange() const { return code_end > code_begin; }

    [[nodiscard]] bool IsActivatable() const { return HasCodeRange(); }
};

}
