#pragma once

// The view stage's reflection probes: which of the
// extracted probes a frame keeps, in the order a point takes them, and the
// clusters each names.

#include "clusters.h"
#include "rawframe/render_scene/scene.h"
#include "space.h"

#include <array>
#include <map>
#include <memory>
#include <span>
#include <vector>

namespace rawframe::render_scene {

/// `rotation` as a turn; one that is none leaves a box along the World's
/// axes.
[[nodiscard]] std::array<float, 4> unitOf(std::array<float, 4> rotation) noexcept;

/// Keeps the usable probes (a positive, finite box and an environment, or a
/// light volume, whose box it has where the probe is none)
/// whose boxes reach the view, the nearest to the eye first, at most the
/// limit, placed relative to the eye and ordered as a point takes them:
/// the highest priority first, then the smaller box, and equals as their
/// entities are; and names each in every cluster the sphere about its box
/// grown by a tenth, across which a point's reflection fades out of it, may
/// reach.
void clusterProbes(SceneFrame& frame,
                   std::span<const ProbeInstance> probes,
                   const std::map<std::uint64_t, std::shared_ptr<const light_volume::Volume>>& volumes,
                   const SceneCamera& camera,
                   const std::array<Vector, 3>& axes,
                   const ViewShape& view,
                   const SceneLimits& limits,
                   std::vector<ClusterName>& named);

/// A view to come: its entity, its eye, the axes it looks along and half of its
/// opening.
struct ComingView {
    world::EntityHandle entity;
    std::array<double, 3> eye{};
    std::array<Vector, 3> axes{};
    float half = 0;
};

/// The rooms' pictures given with a view to come, at most: as many as have a cube
/// at once.
inline constexpr std::size_t kMostComingRooms = 16;

/// Tells `frame`, whose own probes are kept, the pictures of `probes` that `views`
/// would show at its aspect and near plane.
void nameComingRooms(SceneFrame& frame,
                     std::span<const ProbeInstance> probes,
                     std::span<const ComingView> views,
                     float aspect,
                     float near);

} // namespace rawframe::render_scene
