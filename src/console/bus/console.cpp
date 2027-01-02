#include "console/bus/console.h"

#include "console/bus/arena.h"

namespace psx
{
namespace
{
Console* active_console = nullptr;

Console& DefaultConsole()
{
    static Console default_console;
    return default_console;
}
}

Console::Console()
{
    cd.SetXaDecoder(&xa);
}

void Console::Shutdown()
{
    memcards.FlushDirty();
    xa.Reset();
    cd.Reset();
    logo.Reset();
    events.Reset();
}

bool HasActiveConsole() noexcept
{
    return active_console != nullptr;
}

Console* ActiveConsole()
{
    if (active_console == nullptr)
    {
        active_console = &DefaultConsole();
        SetActiveArenas(&active_console->arenas);
    }
    return active_console;
}

Console* SetActiveConsole(Console* console) noexcept
{
    Console* prev = active_console;
    active_console = console;
    SetActiveArenas(console != nullptr ? &console->arenas : nullptr);
    return prev;
}

}
