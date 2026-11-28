#pragma once

// The doors rawframe.cursor's Kest module asks for: what a client's present
// systems ask of the mouse cursor, which the presentation provides as
// `rawframe.world_kest.presented_cursor` for what draws the player's UI to
// carry to the window. Every table a program importing rawframe.cursor may
// run against offers them, the simulations' and the sample's doing nothing.

#include "rawframe/composition/participant.h"
#include "rawframe/kest/doors.h"

#include <cstdint>

namespace rawframe::world_kest {

/// The cursor a client's present systems asked for: the mode and shape in
/// rawframe.cursor's numbering, and an image by the game's texture
/// identity (nought for the shape) with its hotspot.
struct PresentedCursor {
    std::uint8_t mode = 0;
    std::uint8_t shape = 0;
    std::uint64_t texture = 0;
    std::uint32_t hotspotX = 0;
    std::uint32_t hotspotY = 0;
    /// Moved on by each change, so a reader carries out only what changed.
    std::uint64_t revision = 0;
};

inline constexpr composition::Capability<PresentedCursor> kPresentedCursor{"rawframe.world_kest.presented_cursor"};

/// The last mode and shape rawframe.cursor numbers.
inline constexpr std::uint32_t kLastCursorMode = 4;
inline constexpr std::uint32_t kLastCursorShape = 11;

/// Where the doors write: the presentation's cursor, none for a table that
/// only simulates.
struct CursorDoorContext {
    PresentedCursor* cursor = nullptr;
};

/// Adds `Cursor.mode`, `Cursor.shape` and `Cursor.image`, which write into
/// `context`'s cursor (a mode or shape past rawframe.cursor's changes
/// nothing), or do nothing for a null `context` or cursor: no simulation
/// has a cursor. They reach the player's own window, outside the World, so
/// untrusted programs may not call them. `context` outlives every machine
/// started with the table.
[[nodiscard]] result::Status addCursorDoors(kest::DoorTable& doors, const CursorDoorContext* context);

} // namespace rawframe::world_kest
