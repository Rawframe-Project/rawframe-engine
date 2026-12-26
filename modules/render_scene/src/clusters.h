#pragma once

#include "rawframe/render_scene/scene.h"
#include "space.h"

#include <array>
#include <cstdint>
#include <vector>

namespace rawframe::render_scene {

/// The view's lens as the view stage made it: whether it sees at all, half
/// its height's angle, its width over its height, and its near plane.
struct ViewShape {
    bool sees = false;
    float half = 0.5F;
    float aspect = 1;
    float near = 0.1F;
};

/// The cluster item classes: punctual lights, decals,
/// and reflection probes, in the order a cluster holds them.
enum class ClusterItem : std::uint32_t {
    Light = 0,
    Decal = 1,
    Probe = 2
};

/// An item a cluster names: the cluster, the item's class, and its place
/// among the frame's items of that class.
struct ClusterName {
    std::uint32_t cluster = 0;
    ClusterItem item = ClusterItem::Light;
    std::uint32_t index = 0;
};

/// Whether a sphere `radius` meters about `center` (relative to the eye)
/// lies wholly behind the near plane or past a side of the view.
[[nodiscard]] bool
outsideView(const std::array<Vector, 3>& axes, const ViewShape& view, const Vector& center, float radius) noexcept;

/// What an item reaches: a ball of `radius` meters about `center` (relative to
/// the eye), and of it only the cone about the unit way `along` whose half
/// angle's cosine is `cosine`; minus one for the whole ball.
struct ClusterReach {
    Vector center{};
    float radius = 0;
    Vector along{};
    float cosine = -1;
};

/// Names `index` of class `item` in every cluster `reach` may touch: of each
/// slice its depth spans and each row there, the tiles that what is left of the
/// ball lies in, but for those outside the cone.
void nameReach(const SceneClusters& clusters,
               const std::array<Vector, 3>& axes,
               const ViewShape& view,
               const ClusterReach& reach,
               ClusterItem item,
               std::uint32_t index,
               std::vector<ClusterName>& named);

/// The clusters' ranges and indices from `named`: each cluster's
/// lights, then its decals, then its probes, each in the order they were
/// named, at most the limit of each class; the rest are counted in
/// `frame.clusterOverflow`.
void packClusters(SceneFrame& frame, std::vector<ClusterName>& named, const SceneLimits& limits);

} // namespace rawframe::render_scene
