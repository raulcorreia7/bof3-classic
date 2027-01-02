#include "console/bus/console.h"

#include "console/bus/arena.h"

namespace psx
{
namespace
{
Console* s_active_console = nullptr;

Console& DefaultConsole()
{
    static Console s_default_console;
    return s_default_console;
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
    return s_active_console != nullptr;
}

Console* ActiveConsole()
{
    if (s_active_console == nullptr)
    {
        s_active_console = &DefaultConsole();
        SetActiveArenas(&s_active_console->arenas);
    }
    return s_active_console;
}

Console* SetActiveConsole(Console* console) noexcept
{
    Console* prev = s_active_console;
    s_active_console = console;
    SetActiveArenas(console != nullptr ? &console->arenas : nullptr);
    return prev;
}

}
