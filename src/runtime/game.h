#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace psx
{
class IDiscSource;
}

namespace machine
{
class OverlayRegistry;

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

struct Game
{
    std::string_view title{};
    std::string_view serial{};
    std::string_view boot_exe{};
    std::string_view config_name{};
    bool is_pal = false;
    std::string_view logo_exe_path{};
    std::string_view logo_movie_path{};
    std::uint32_t logo_movie_sectors = 0;

    std::span<const ProgramImage> overlays{};
    bool (*on_boot)(psx::IDiscSource& disc, OverlayRegistry& overlays) = nullptr;
    void (*main)() = nullptr;
};

} // namespace machine
