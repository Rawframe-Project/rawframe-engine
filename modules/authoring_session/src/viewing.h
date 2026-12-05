#pragma once

// A scene's view moved as an editor's viewport is: the wheel brings
// the eye nearer its target or farther, and a drag with the right button
// carries it round the target; with Shift, freelook's, the drag
// turns the view about its eye and the wheel flies it along. Editor state, never the scene's data.

#include "rawframe/authoring/authored_scene.h"
#include "rawframe/authoring/operations.h"
#include "rawframe/authoring/session.h"
#include "rawframe/document/json.h"

#include <array>
#include <optional>
#include <span>
#include <vector>

namespace rawframe::authoring_session {

/// `view` with its eye `detents` wheel turns farther from its target
/// (toward the author positive, away nearer), each a sixth again, held
/// between half a meter and ten kilometers; and turned round the target
/// `across` pixels about the upright (a pixel a two hundredth of a
/// radian, rightward carrying the eye left) and `up` pixels over it (down
/// raising the eye), its height held short of straight over or under.
[[nodiscard]] authoring::SceneView
movedView(const authoring::SceneView& view, double detents, double across, double up) noexcept;

/// `view` turned about its eye, freelook's: its target carried
/// round the eye `across` pixels about the upright and `up` pixels over it
/// (down looking down), a pixel a two hundredth of a radian, its height
/// held short of straight over or under; the eye where it was.
[[nodiscard]] authoring::SceneView lookedView(const authoring::SceneView& view, double across, double up) noexcept;

/// `view` flown along itself, eye and target together, `detents` wheel
/// turns back (toward the author positive, away forward), each a sixth of
/// the eye's distance from the target.
[[nodiscard]] authoring::SceneView flownView(const authoring::SceneView& view, double detents) noexcept;

/// `view` turned on `points`: its target their middle, its eye
/// back along the way it looked from (from above and behind for a view
/// with none) and far enough that a ball a meter wider than they spread
/// fills its field of view, held between three meters and ten
/// kilometers; `view` as it was for no points.
[[nodiscard]] authoring::SceneView framedView(const authoring::SceneView& view,
                                              std::span<const std::array<double, 3>> points) noexcept;

/// Where `entity` of `scene` stands, by its 3D or 2D pose (a 2D one at
/// nought depth): the scene's own entity's, an instance's entity's as its
/// patch sets or adds it; none for one without, or not in the scene.
[[nodiscard]] std::optional<std::array<double, 3>> standingOf(const scene::Scene& scene, base::Bits128 entity);

/// Half the sides of a box about what `entity` of `scene` fills,
/// from its 3D or 2D body by its fields' names: a sphere's or a circle's
/// radius every way, a box's half sides, a capsule's or a cylinder's
/// radius across and its half height (a capsule's with its ends) along y;
/// half a meter every way for an entity with no such body of its own (an
/// instance's, a mesh's, a tilemap's), a 2D one at nought depth.
[[nodiscard]] std::array<double, 3> halfOf(const scene::Scene& scene, base::Bits128 entity);

/// An entity a drag holds, and where it holds it.
struct HeldAt {
    base::Bits128 entity;
    std::array<double, 3> at{};
};

/// `outline`'s answer for `scene`: for each author's outline its
/// color and a box about each entity of theirs that stands somewhere, at
/// its pose, `halfOf` it, or where `held` has it; boxes as
/// `tooling.outlines` takes them.
[[nodiscard]] document::Value outlinesOf(const scene::Scene& scene,
                                         std::span<const authoring::SessionOutline> asked,
                                         const std::optional<HeldAt>& held = std::nullopt);

/// The paths `scene`'s splines make, as `catalog` says which of its
/// components are a spline and a point on one: each spline's own points,
/// ordered by their index, then their id, standing where their poses put
/// them, walked as the game walks them; at most 64 paths and 4,096 points in all, a spline with fewer
/// than two points none. Points an instance brings are its source's to
/// draw.
[[nodiscard]] std::vector<std::vector<std::array<double, 3>>> pathsOf(const scene::Scene& scene,
                                                                      const authoring::ComponentCatalog& catalog);

/// Whether `view` is a 2D one: its eye straight over its target
/// along +Z, looking down at the plane a 2D game draws in.
[[nodiscard]] bool flat(const authoring::SceneView& view) noexcept;

/// A 2D view carried `across` pixels left and `up` pixels down over its
/// plane, as a drag moves it, eye and target together.
[[nodiscard]] authoring::SceneView pannedView(const authoring::SceneView& view, double across, double up) noexcept;

/// The views a preview split `views` ways shows beside `view`:
/// from straight over its target, then before it along +Z, then beside it
/// along +X, each as far from it as `view`'s eye and as wide; none for one.
[[nodiscard]] std::vector<authoring::SceneView> othersOf(const authoring::SceneView& view, std::size_t views);

/// `view` as a record gives it: its eye, target, and field of view.
[[nodiscard]] document::Value viewValue(const authoring::SceneView& view);

/// What a preview's wheel and drags with the right button came to:
/// as totals `tooling.clicked` answers, or their change since a
/// reading.
struct ViewMotion {
    double wheel = 0;
    std::array<double, 2> orbit{};
    double fly = 0;
    std::array<double, 2> look{};
    friend bool operator==(const ViewMotion&, const ViewMotion&) = default;
};

/// The totals a `tooling.clicked` answer gives, nought for any it lacks.
[[nodiscard]] ViewMotion motionOf(const document::Value& clicked);

/// What moved from `read` to `now`.
[[nodiscard]] ViewMotion motionSince(const ViewMotion& now, const ViewMotion& read) noexcept;

/// `view` moved by `change`: orbited and zoomed, then turned about its eye
/// and flown.
[[nodiscard]] authoring::SceneView movedBy(const authoring::SceneView& view, const ViewMotion& change) noexcept;

} // namespace rawframe::authoring_session
