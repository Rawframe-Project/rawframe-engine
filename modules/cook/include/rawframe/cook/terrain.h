#pragma once

// The terrain importer (`rawframe.terrain`): a terrain document cooked into
// a mesh resource in the terrain's own representation (terrain/ground.h),
// its edges held to those of the terrains beside it, so a game's mesh line
// places it as it does a glTF and a body of shape Mesh collides with it. It
// takes no settings.

#include "rawframe/cook/cook.h"

namespace rawframe::cook {

[[nodiscard]] Importer terrainImporter() noexcept;

} // namespace rawframe::cook
