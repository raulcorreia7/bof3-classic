#pragma once

#include "console/cdrom/disc.h"

#include "runtime/images.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace machine
{
class OverlayRegistry;

struct Game
{
    std::string_view title{};
    std::string_view short_name{};
    std::string_view serial{};
    std::string_view region{};
    std::string_view boot_exe{};
    psx::DiscCatalog catalog{};
    std::string_view config_name{};
    bool is_pal = false;
    std::string_view logo_exe_path{};
    std::string_view logo_movie_path{};
    std::uint32_t logo_movie_sectors = 0;
    std::string_view battle_image_prefix{};
    std::string_view boss_image_prefix{};
    std::string_view area_image_prefix{};

    std::span<const ProgramImage> overlays{};
    std::span<const StateRegion> resident_state{};
    std::span<const StatePointerSpan> resident_pointers{};
    bool (*on_boot)(psx::IDiscSource& disc, OverlayRegistry& overlays) = nullptr;
    void (*main)() = nullptr;
};

}
