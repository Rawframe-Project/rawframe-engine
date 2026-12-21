#pragma once

// The handles of a preview's mark: the gizmo of the author's tool
// (`view/gizmo.h`) drawn where the author chose something, at its size on
// the screen of the view that shows it; the part a ray from that view
// picks, which the pointer lights and a press grabs, picked on the same
// shapes, place and size the preview draws; where a drag of the part
// grabbed moves what it holds; and the records the session tells them by.

#include "rawframe/document/json.h"
#include "rawframe/view/gizmo.h"

#include <array>
#include <optional>
#include <string>

namespace rawframe::authoring_session {

using Point = std::array<double, 3>;

/// The view a pointer's rays were made in, as the preview tells it with
/// them: its eye, and its field of view in degrees.
struct Seen {
    Point eye{};
    double fieldOfView = 60;
};

/// The mark at `mark`'s gizmo as `seen` draws it: there, along the World's
/// axes, sized to keep its size on the screen (`view::gizmoScale`).
[[nodiscard]] view::GizmoFrame gizmoFrameOf(const Point& mark, const Seen& seen) noexcept;

/// The part of `tool`'s gizmo on the mark at `mark` that a ray from
/// `origin`, as far and which way as `toward`, picks in the view `seen`
/// (`view::gizmoPick`); none where it picks none.
[[nodiscard]] view::GizmoPart
partUnder(const Point& mark, view::GizmoTool tool, const Seen& seen, const Point& origin, const Point& toward) noexcept;

/// A part a press grabbed: which, the gizmo as it was drawn when it was
/// grabbed, and the press's ray.
struct Handle {
    view::GizmoPart part = view::GizmoPart::None;
    view::GizmoFrame frame;
    Point origin{};
    Point toward{};
};

/// The part of the mark's gizmo a press's ray grabs, as `partUnder` picks
/// it; none where it picks none, or one no drag moves (`movedRecord`): the
/// press then meets what stands behind the gizmo, which a drag moves
/// freely.
[[nodiscard]] std::optional<Handle> grabbedHandle(
    const Point& mark, view::GizmoTool tool, const Seen& seen, const Point& origin, const Point& toward) noexcept;

/// `tooling.mark` for a point, or none, `tool`'s gizmo there, its part
/// `lit` drawn lit.
[[nodiscard]] document::Value markRecord(const std::optional<Point>& at, view::GizmoTool tool, view::GizmoPart lit);

/// The `moved` an authoring pick answers for a handle `grabbed`, let go
/// along a ray: a move along an axis, X or Z, or a height along Y, as far
/// as the release points along the axis's line from where it was grabbed;
/// a turn about Y from where the press met the level plane through the
/// mark to where the release meets it. Null where the release points along
/// the line or meets no plane, and for another part, which no press grabs.
[[nodiscard]] document::Value movedRecord(const std::string& scene,
                                          const std::string& source,
                                          const Handle& grabbed,
                                          const Point& origin,
                                          const Point& toward);

} // namespace rawframe::authoring_session
