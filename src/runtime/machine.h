#pragma once

#include "console/bus/console.h"
#include "console/gpu/video.h"
#include "runtime/game.h"
#include "runtime/overlay_registry.h"

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace psx
{
class DiscSource;
}

namespace machine
{

struct Pads
{
    std::uint16_t port1 = 0;
};

struct VBlankStep
{
    std::uint64_t vsync = 0;
    std::int64_t frame = 0;
    bool presented = false;
    bool running = false;
};

class Machine
{
public:
    static std::unique_ptr<Machine> Create(psx::DiscSource& disc, const Game& game,
                                           psx::Video& video);

    Machine(const Machine&) = delete;
    Machine& operator=(const Machine&) = delete;
    ~Machine();

    VBlankStep RunVBlank(const Pads& pads);

    [[nodiscard]] std::span<const std::int16_t> Audio() const noexcept { return audio_; }

    [[nodiscard]] static bool PlayLogoMovie();

private:
    Machine(const Game& game, psx::Video& video);
    [[nodiscard]] bool PlayLogoMovieImpl();
    static void RunGameTrampoline();

    psx::Console console_;
    psx::Console* prev_console_ = nullptr;
    const Game& game_;
    psx::Video& video_;
    psx::Video* prev_video_ = nullptr;
    OverlayRegistry overlays_;
    std::vector<std::int16_t> audio_;
    std::uint64_t vsync_ = 0;
    std::int64_t frame_ = 0;
    bool running_ = true;
};

}
