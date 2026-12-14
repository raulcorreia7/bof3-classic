#include "platform/window/shared_library.h"

#include "runtime/game_module_loader.h"
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_loadso.h>

#include <string>

namespace host
{
namespace
{

void* OpenSharedLibrary(const char* utf8_path, std::string& error_out)
{
    SDL_SharedObject* obj = SDL_LoadObject(utf8_path);
    if (obj == nullptr)
    {
        const char* err = SDL_GetError();
        error_out = err != nullptr ? err : "SDL_LoadObject failed";
    }
    return obj;
}

void* LookupSharedSymbol(void* handle, const char* name, std::string& error_out)
{
    auto* obj = static_cast<SDL_SharedObject*>(handle);
    SDL_FunctionPointer fn = SDL_LoadFunction(obj, name);
    if (fn == nullptr)
    {
        const char* err = SDL_GetError();
        error_out = err != nullptr ? err : "SDL_LoadFunction failed";
        return nullptr;
    }
    return reinterpret_cast<void*>(fn);
}

void CloseSharedLibrary(void* handle) noexcept
{
    if (handle != nullptr)
    {
        SDL_UnloadObject(static_cast<SDL_SharedObject*>(handle));
    }
}

} // namespace

machine::SharedLibraryOps SdlSharedLibraryOps() noexcept
{
    return {
        .open = &OpenSharedLibrary,
        .symbol = &LookupSharedSymbol,
        .close = &CloseSharedLibrary,
    };
}

} // namespace host
