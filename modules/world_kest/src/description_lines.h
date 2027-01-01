#pragma once

// The kinds of a description's lines that are read by themselves (game.cpp).

#include "rawframe/world_kest/game.h"

#include <optional>
#include <string_view>
#include <vector>

namespace rawframe::world_kest {

/// A `queue <name> <Kest type> lasts <ticks> [holds <count>]` line's words,
/// or nothing when they are not that.
[[nodiscard]] std::optional<GameQueue> queueOf(const std::vector<std::string_view>& words);

/// An `effect <name> predicted|confirmed_only [sound <16 hex digits>]
/// [felt <haptic> <amplitude> <hertz> <milliseconds>]` line's words, or
/// nothing when they are not that.
[[nodiscard]] std::optional<GameEffect> parseEffect(const std::vector<std::string_view>& words);

} // namespace rawframe::world_kest
