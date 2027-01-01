#pragma once

// A game's animators as the World plays them: each graph compiled
// against the clips it names and their one skeleton, and its parameters
// bound, by name, to the fields of the component its line names.

#include "rawframe/kest/program.h"
#include "rawframe/result/result.h"
#include "rawframe/world_animation/animation.h"
#include "rawframe/world_kest/game.h"
#include "rawframe/world_kest/game_files.h"

#include <optional>
#include <span>

namespace rawframe::world_kest {

/// None for a game without animators. `layouts` are the game's components'
/// Kest layouts, in the order of `files.description().components`. Refused
/// (`bad_game_line`, with the animator's graph as context) for a document
/// that does not read, a graph whose clips animate no skeleton or more than
/// one, one that does not compile against them, and a parameter its
/// component has no field of its type for.
[[nodiscard]] result::Result<std::optional<world_animation::AnimationSettings>>
animationSettings(const GameFiles& files, std::span<const kest::TypeLayout> layouts);

/// Where a graph's parameters come from in the component an animator reads them from.
struct ParameterFields {
    std::vector<world_animation::ParameterField> fields;
    /// The states and shots that an enum which sends their node has no case for.
    std::vector<std::pair<std::uint64_t, std::string>> unsaid;
};

/// The field of `layout` for each of `graph`'s parameters. Refused, with `path` as the
/// graph's, for a parameter without one of its type, and an enum's case that names no
/// state or shot of the node it sends.
[[nodiscard]] result::Result<ParameterFields>
parameterFields(const kest::TypeLayout& layout, const animation::Graph& graph, std::string_view path);

} // namespace rawframe::world_kest
