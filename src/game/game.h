#pragma once

#include "runtime/game.h"

namespace bof3
{

[[nodiscard]] const machine::Game& GameDescriptor();
[[nodiscard]] bool IsLoadingTitle() noexcept;

}
