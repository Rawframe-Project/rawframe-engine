#pragma once

// A view's mirror: the flat surface that fills most of the picture, and the
// view it shows, seen from as far behind the surface as the eye is before
// it. The scene is queued once more for that view (`Scene::State::reflect`),
// into a frame of its own beside the view's.

#include "clusters.h"
#include "rawframe/render_scene/scene.h"
#include "space.h"

#include <array>
#include <optional>

namespace rawframe::render_scene {

/// A flat side in the World: a place on it, which way it faces, and its
/// corners in order round it.
struct FlatSide {
    std::array<double, 3> place{};
    Vector normal{0, 1, 0};
    std::array<std::array<double, 3>, 4> corners{};
};

/// Where a side is on the picture: how much of it it fills, nought to one,
/// and the rectangle about it, left, bottom, right, and top, from minus one to
/// one.
struct OnPicture {
    float share = 0;
    std::array<float, 4> bounds{};
};

/// `side` on the picture seen from `eye` along `axes`: its rectangle cut to
/// the view. Nowhere from behind it.
[[nodiscard]] OnPicture onPicture(const FlatSide& side,
                                  const std::array<double, 3>& eye,
                                  const std::array<Vector, 3>& axes,
                                  const ViewShape& view) noexcept;

/// `camera` as `side` shows it: its eye as far behind the side, and its axes
/// turned over, the right one twice, so it stays a turn and no model is
/// drawn inside out. The picture it makes is the mirror's, right and left
/// exchanged, and a point on the side is found in it by projecting it. What
/// is the view's own and not the scene's (its metering, its effects, its
/// grading) is left out.
[[nodiscard]] SceneCamera mirrored(const SceneCamera& camera, const FlatSide& side);

/// `projection` with its near plane laid on the plane of `normal` and
/// `offset` (a place relative to the eye is before it where their product and
/// the offset add to more than nought), for an eye behind that plane:
/// nothing behind it is drawn, and depth still falls from one there toward
/// nought. Only the depth's row differs, so where a point is on the picture
/// and how far ahead it is stay as they were. As it is where the view does
/// not meet the plane.
[[nodiscard]] Matrix
clippedAt(const Matrix& projection, const Matrix& view, const Vector& normal, float offset) noexcept;

} // namespace rawframe::render_scene
