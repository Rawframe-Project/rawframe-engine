#pragma once

// What a client's game asks of the mouse cursor over its window. A client
// host lends one as `rawframe.view.cursor`: the presentation writes the
// game's wish into it (its present systems' `cursor` doors), with the
// image read from the game's textures, and the host carries it out each
// frame it changes. While the UI holds focus the host shows the cursor
// free and plain whatever the game wished, so it never stays captured
// over a menu, and puts the wish back when focus goes.

#include "rawframe/composition/participant.h"

#include <cstdint>
#include <vector>

namespace rawframe::view {

enum class CursorMode : std::uint8_t {
    Visible,
    Hidden,
    /// Locked in place and hidden, its motion read as the pointer's raw
    /// deltas: mouse look. On the web the browser's pointer lock, which it
    /// grants only in answer to a press.
    Captured,
    /// Kept inside the window.
    Confined,
    ConfinedHidden
};

/// The system's cursor images.
enum class CursorShape : std::uint8_t {
    Default,
    Text,
    Pointer,
    Crosshair,
    Move,
    ResizeEastWest,
    ResizeNorthSouth,
    ResizeNortheastSouthwest,
    ResizeNorthwestSoutheast,
    NotAllowed,
    Wait,
    Progress
};

/// One image of a cursor: RGBA with straight alpha, 8 bits a channel, rows
/// from the top.
struct CursorImage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> pixels;
};

struct Cursor {
    CursorMode mode = CursorMode::Visible;
    CursorShape shape = CursorShape::Default;
    /// An image in place of the shape: the cursor at scale 1 first, then
    /// larger ones; empty for the shape.
    std::vector<CursorImage> images;
    /// The image's hotspot, in the first image's pixels from its top left.
    std::uint32_t hotspotX = 0;
    std::uint32_t hotspotY = 0;
    /// Moved on by each change, so the host carries out only what changed.
    std::uint64_t revision = 0;
};

inline constexpr composition::Capability<Cursor> kCursor{"rawframe.view.cursor"};

} // namespace rawframe::view
