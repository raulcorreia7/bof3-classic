#pragma once

#include "machine/game_module_loader.h"

namespace host
{

[[nodiscard]] machine::SharedLibraryOps SdlSharedLibraryOps() noexcept;

} // namespace host
