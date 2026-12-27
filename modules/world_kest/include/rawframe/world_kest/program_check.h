#pragma once

// Whether a game's program is one its server can start, asked before the
// game is played: the cook refuses a game that is not.

#include "rawframe/kest/program.h"
#include "rawframe/result/result.h"
#include "rawframe/world_kest/game.h"

#include <memory>

namespace rawframe::world_kest {

/// Refused, as the server would refuse it, unless each component's type is
/// in `program` as the description and the engine have it, every door the
/// program reaches is there with the types it declares, each system's
/// function takes what its line says, and an admission rule is one. Nothing of the program runs. A door a
/// mod's program asks for is that mod's to be checked by.
[[nodiscard]] result::Status checkProgram(const GameDescription& game, std::shared_ptr<const kest::Program> program);

} // namespace rawframe::world_kest
