#pragma once

// The preview's gizmo as the overlay draws it: the parts `view/gizmo.h`
// defines, where its picking finds them, made into lines and triangles
// about the eye each frame, at their size on the screen.

#include "rawframe/render_scene/scene.h"
#include "rawframe/view/gizmo.h"

#include <array>

namespace rawframe::render_scene {

/// The gizmo's colors in linear light: each axis's, the center's, and a
/// part's under the pointer.
inline constexpr std::array<std::array<float, 3>, 3> kGizmoAxisColors = {std::array<float, 3>{0.82F, 0.06F, 0.06F},
                                                                         std::array<float, 3>{0.20F, 0.70F, 0.04F},
                                                                         std::array<float, 3>{0.06F, 0.22F, 0.92F}};
inline constexpr std::array<float, 3> kGizmoCenterColor = {0.80F, 0.80F, 0.80F};
inline constexpr std::array<float, 3> kGizmoLitColor = {1.00F, 0.78F, 0.08F};

/// The widths in pixels of a shaft or a ring, of one under the pointer,
/// and of a plane's square's edge.
inline constexpr float kGizmoLineWidth = 2.5F;
inline constexpr float kGizmoLitWidth = 3.5F;
inline constexpr float kGizmoEdgeWidth = 1.5F;

/// The share of its alpha a ring's half beyond the gizmo's center keeps,
/// enough to see and grab it, as its near half is; and the alpha of a
/// plane's square.
inline constexpr float kGizmoFarRing = 0.6F;
inline constexpr float kGizmoSquareAlpha = 0.30F;

/// `mark`'s gizmo added to `frame`'s overlay as seen from `eye` through a
/// perspective `fovY` radians high, `lit` drawn as the part under the
/// pointer: the parts its tool shows and the eye sees (`view::gizmoSeen`),
/// farthest first, so each is drawn over those behind it; a solid's faces
/// turned from the eye left out, and the rest shaded by how squarely they
/// face it. Nothing past `kMostOverlayPieces`, and nothing for a gizmo of
/// no size.
void addGizmo(
    SceneFrame& frame, const view::GizmoMark& mark, view::GizmoPart lit, const std::array<double, 3>& eye, float fovY);

} // namespace rawframe::render_scene
