#pragma once

// The gizmo an editor draws on what an author chose, one definition for
// drawing and picking: its parts, the tools that show them, their shapes
// in gizmo units, the World meters a unit spans so the gizmo keeps its
// size on the screen, the part a ray meets, and what dragging a part did:
// the preview's drawing (render_scene) and its picking and drags
// (authoring_session) both take it from here, so what is picked is what is
// drawn and a part moves with the pointer that holds it.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace rawframe::view {

/// A gizmo's parts. An axis's arrow moves along it; a plane's square moves
/// on its two axes; the center moves in the view's plane (Move) or scales
/// alike along every axis (Scale); a ring turns about its axis; a cube
/// scales along its axis.
enum class GizmoPart : std::uint8_t {
    None,
    AxisX,
    AxisY,
    AxisZ,
    PlaneYZ,
    PlaneXZ,
    PlaneXY,
    Center,
    RingX,
    RingY,
    RingZ,
    ScaleX,
    ScaleY,
    ScaleZ
};

/// The tool whose parts a gizmo shows: none (the mark alone, as Select
/// shows it); Move's arrows, planes and center; Rotate's three rings;
/// Scale's cube-ended axes and center.
enum class GizmoTool : std::uint8_t {
    None,
    Move,
    Rotate,
    Scale
};

/// A part's name on the wire: "x", "y", "z", "yz", "xz", "xy", "center",
/// "ring_x", "ring_y", "ring_z", "scale_x", "scale_y", "scale_z"; empty for
/// none.
[[nodiscard]] std::string_view gizmoPartName(GizmoPart part) noexcept;
/// The part named `name`, as `gizmoPartName` names it; none for another
/// name or the empty one.
[[nodiscard]] std::optional<GizmoPart> gizmoPartNamed(std::string_view name) noexcept;
/// A tool's name on the wire: "none", "move", "rotate", "scale".
[[nodiscard]] std::string_view gizmoToolName(GizmoTool tool) noexcept;
[[nodiscard]] std::optional<GizmoTool> gizmoToolNamed(std::string_view name) noexcept;

/// What a preview marks: where, turned how (x, y, z, w; identity is the
/// World's axes), and the tool whose parts it shows.
struct GizmoMark {
    std::array<double, 3> at{};
    std::array<double, 4> turn{0, 0, 0, 1};
    GizmoTool tool = GizmoTool::None;
    friend bool operator==(const GizmoMark&, const GizmoMark&) = default;
};

/// A gizmo where one view sees it: its place, its turn, and the World
/// meters a gizmo unit spans there (`gizmoScale`).
struct GizmoFrame {
    std::array<double, 3> at{};
    std::array<double, 4> turn{0, 0, 0, 1};
    double scale = 1;
};

/// The share of the view's height a gizmo unit spans, an axis's length.
inline constexpr double kGizmoShare = 0.15;

/// The shapes, in gizmo units. Move's arrow: a shaft along its axis
/// from `kGizmoShaftFrom` to `kGizmoConeFrom`, a cone from there to one,
/// `kGizmoConeRadius` across at its base. A plane's square from
/// `kGizmoPlaneFrom` to `kGizmoPlaneTo` along both its axes. The center a
/// box `kGizmoCenterHalf` from it each way. A ring `kGizmoRingRadius`
/// about the center in the plane across its axis, drawn and picked as
/// `kGizmoRingPieces` straight pieces. Scale's axis a shaft from
/// `kGizmoShaftFrom` to its cube, a cube `kGizmoCubeHalf` each way about
/// `kGizmoCubeAt`.
inline constexpr double kGizmoShaftFrom = 0.15;
inline constexpr double kGizmoConeFrom = 0.80;
inline constexpr double kGizmoConeRadius = 0.06;
inline constexpr double kGizmoPlaneFrom = 0.20;
inline constexpr double kGizmoPlaneTo = 0.42;
inline constexpr double kGizmoCenterHalf = 0.08;
inline constexpr double kGizmoRingRadius = 0.95;
inline constexpr std::size_t kGizmoRingPieces = 64;
inline constexpr double kGizmoCubeAt = 0.90;
inline constexpr double kGizmoCubeHalf = 0.055;
/// How far from a part, in gizmo units, a ray still picks it.
inline constexpr double kGizmoReach = 0.07;
/// An arrow or a cube is hidden while its axis lies within this cosine of
/// the line of sight (about ten degrees), and a plane's square while it
/// is seen within this of edge-on (about seven degrees): each would be a
/// sliver under the others.
inline constexpr double kGizmoAlongSight = 0.985;
inline constexpr double kGizmoEdgeOn = 0.12;

/// The World meters a gizmo unit spans at `at` seen from `eye` through a
/// perspective `fieldOfView` degrees high: `kGizmoShare` of the view's
/// height at `at`'s distance, so the gizmo keeps its size on the screen.
/// Nought for a field of view outside nought to 180 degrees or an eye at
/// `at`.
[[nodiscard]] double
gizmoScale(const std::array<double, 3>& at, const std::array<double, 3>& eye, double fieldOfView) noexcept;

/// The parts `tool` shows, in their order here.
[[nodiscard]] bool gizmoShows(GizmoTool tool, GizmoPart part) noexcept;

/// `part`'s axis in the World, a unit long, turned with the gizmo: an
/// arrow's, a ring's, or a cube's axis, or a plane's normal (the axis it
/// does not span). Nought for the center and none.
[[nodiscard]] std::array<double, 3> gizmoAxis(GizmoPart part, const GizmoFrame& frame) noexcept;

/// Where a point `local` in gizmo units, along the gizmo's own axes, is in
/// the World: turned with the gizmo, scaled, and moved to its place.
[[nodiscard]] std::array<double, 3> gizmoPlace(const GizmoFrame& frame, const std::array<double, 3>& local) noexcept;

/// Whether `part` is drawn and picked where the line of sight from the eye
/// to the gizmo's center runs along `sight` (any length but nought): an
/// arrow, its shaft and cone, or a cube, its shaft and cube, unless its
/// axis lies along the sight; a plane's square unless it is seen edge-on;
/// every other part.
[[nodiscard]] bool gizmoSeen(GizmoPart part, const GizmoFrame& frame, const std::array<double, 3>& sight) noexcept;

/// The part of `tool`'s gizmo that a ray from `origin` along `toward` (any
/// length but nought) picks, ahead of `origin`: of the parts it passes
/// within `kGizmoReach` units and seen from `origin` (`gizmoSeen`), a
/// cone or a cube first, then a plane's
/// square, the center, a shaft, and a ring last, the nearest of the first
/// kind it passes. None where it passes none, or for a frame of no scale.
[[nodiscard]] GizmoPart gizmoPick(GizmoTool tool,
                                  const GizmoFrame& frame,
                                  const std::array<double, 3>& origin,
                                  const std::array<double, 3>& toward) noexcept;

/// A ray from `from` along `toward` (any length but nought), as a view
/// casts one through the pointer.
struct GizmoRay {
    std::array<double, 3> from{};
    std::array<double, 3> toward{};
};

/// What a drag on a part did between the press and now: how far it moved
/// the gizmo, in World meters; how it turned it about its center, a unit
/// quaternion x, y, z, w in the World; and how it scaled it along its own
/// axes. Each is nought, identity or one where the part does none of it.
struct GizmoDragged {
    std::array<double, 3> by{};
    std::array<double, 4> turn{0, 0, 0, 1};
    std::array<double, 3> scale{1, 1, 1};
    friend bool operator==(const GizmoDragged&, const GizmoDragged&) = default;
};

/// How much a gizmo unit of a drag to the view's right scales with
/// Scale's center: twice as large one unit right, half one unit left.
inline constexpr double kGizmoScaleByUnit = 2;

/// What dragging `part` of `tool`'s gizmo did, the gizmo in `frame` as it
/// was at the press, the pointer's ray `pressed` at the press and `now`
/// since: each part keeps the point of it under the pointer there.
/// - An arrow moves along its axis by how far the nearest point of the
///   axis to the ray went.
/// - A plane's square moves on its plane by how far the ray's crossing of
///   it went.
/// - Move's center moves in the plane through the gizmo's center across
///   the pressed ray, by how far the ray's crossing of it went.
/// - A ring turns about its axis by the angle the ray's crossing of the
///   ring's plane went about the center.
/// - A cube scales along its axis by how much nearer or farther from the
///   center the axis's nearest point to the ray went.
/// - Scale's center scales alike along every axis by `kGizmoScaleByUnit`
///   for each gizmo unit the ray's crossing of the center's plane went to
///   the view's right (across the pressed ray and the World's up).
/// None for a part `tool` does not show, a frame of no scale, a ray of no
/// length or not finite, a ray running along the axis or the plane it
/// would meet, one meeting it behind its start, a ring crossed at its
/// center, or a cube that would scale through nought.
[[nodiscard]] std::optional<GizmoDragged> gizmoDrag(
    GizmoTool tool, GizmoPart part, const GizmoFrame& frame, const GizmoRay& pressed, const GizmoRay& now) noexcept;

} // namespace rawframe::view
