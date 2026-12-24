#pragma once

#include "clusters.h"
#include "rawframe/render_scene/scene.h"
#include "space.h"

#include <span>
#include <vector>

namespace rawframe::render_scene {

/// A model a punctual light's shadow may take: its draw, and its
/// bounding sphere relative to the eye.
struct ShadowCandidate {
    SceneDraw draw;
    Vector center{};
    float radius = 0;
};

/// A light a frame keeps, by whose it is: whether it asks for shadows, and the
/// side of the squares it had in the frame before, nought for none.
struct ShadowAsker {
    world::EntityHandle entity;
    bool spot = false;
    bool asks = false;
    std::uint32_t side = 0;
};

/// The view stage's lights: each punctual light that
/// lights something and reaches the view, in the order of its entity, into
/// `frame.lights3d`, and into `named` for every cluster its sphere may
/// reach; the rest counted. `shadowed` says which kept light asks for
/// shadows, with the squares it had when it was last said.
void clusterLights(SceneFrame& frame,
                   std::span<const LightInstance> punctual,
                   const SceneCamera& camera,
                   const std::array<Vector, 3>& axes,
                   const ViewShape& view,
                   const SceneLimits& limits,
                   std::vector<ShadowAsker>& shadowed,
                   std::vector<ClusterName>& named);

/// The punctual lights' shadows. Those that ask, by how much of the
/// view they may cover (their range over their distance, at most one),
/// ties in their order, each granted squares of the side that cover earns
/// (the largest from a half, halving as the cover halves) or smaller where
/// the atlas is fuller, while the budget of lights lasts; the rest are
/// counted. One that had squares counts a quarter more, and keeps their side
/// until its cover is a quarter past what earns another, so that an eye that
/// moves a little changes neither. What is granted is written into `shadowed`. The squares are placed largest first,
/// each at the next free place in the atlas's Morton order, which leaves nothing between them; each takes the
/// candidates within its view.
void shadowLights(SceneFrame& frame,
                  std::vector<ShadowAsker>& shadowed,
                  std::span<const ShadowCandidate> candidates,
                  const LightShadowSettings& atlas,
                  const SceneLimits& limits);

} // namespace rawframe::render_scene
