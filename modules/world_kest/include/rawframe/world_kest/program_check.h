#pragma once

// Whether a game's program is one its server can start, asked before the
// game is played: the cook refuses a game that is not.

#include "rawframe/animation/graph.h"
#include "rawframe/kest/program.h"
#include "rawframe/result/result.h"
#include "rawframe/world_kest/game.h"

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace rawframe::world_kest {

/// Refused, as the server would refuse it, unless each component's type is
/// in `program` as the description and the engine have it, every door the
/// program reaches is there with the types it declares, each system's
/// function takes what its line says, and an admission rule is one. Nothing of the program runs. A door a
/// mod's program asks for is that mod's to be checked by.
[[nodiscard]] result::Status checkProgram(const GameDescription& game, std::shared_ptr<const kest::Program> program);

/// Refused, as the game would be at its start, unless the component `animator` reads its
/// parameters from has a field in `program` for each of `graph`'s, and each case of an
/// enum among them names a state or a shot (`animation::caseNumbers`). Else those that no
/// case names, each by its node and its name: no fault, as a program need not know them all.
[[nodiscard]] result::Result<std::vector<std::pair<std::uint64_t, std::string>>>
checkAnimator(const GameDescription& game,
              const kest::Program& program,
              const GameAnimator& animator,
              const animation::Graph& graph);

} // namespace rawframe::world_kest
