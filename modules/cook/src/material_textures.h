#pragma once

// Which of a game's textures its materials sample, found from their documents.

#include "rawframe/cook/cook.h"

#include <cstdint>
#include <set>
#include <string_view>

namespace rawframe::cook {

/// The textures the material at `path`, relative to what `reads` reads from,
/// samples at any quality once it is cooked by `importer`. An instance samples its
/// base's but for those it overrides. Refused where its document does not read or
/// compile, which its own cook says.
[[nodiscard]] result::Result<std::set<std::uint64_t>>
texturesOf(std::string_view path, std::string_view importer, Reads& reads);

} // namespace rawframe::cook
