#pragma once

#include "console/bus/arena.h"
#include "console/cdrom/cd.h"
#include "console/cdrom/movie.h"
#include "console/cdrom/xa_decoder.h"
#include "console/kernel/vsync.h"
#include "console/memcard.h"
#include "console/spu/spu.h"

namespace psx
{

struct Console
{
    Console();

    void Shutdown();

    Spu spu{};
    XaDecoder xa{};
    CdDrive cd{};
    LogoMovie logo{};
    MemoryCards memcards{};
    EventKernel events{};
    MemoryArenas arenas{};
};

[[nodiscard]] bool HasActiveConsole() noexcept;
[[nodiscard]] Console* ActiveConsole();
Console* SetActiveConsole(Console* console) noexcept;

}
