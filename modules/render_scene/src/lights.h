#pragma once

#include "bounded.h"
#include "clusters.h"
#include "rawframe/render_scene/scene.h"
#include "space.h"

#include <array>
#include <span>
#include <vector>

namespace rawframe::render_scene {

/// A model a shadow may take: its draw, of which each level tells the runs, and
/// what holds it relative to the eye, a sphere and a box about the same middle.
/// Along a wide flat model the sphere reaches far past it, and into every lamp
/// above it.
struct ShadowCandidate {
    SceneDraw draw;
    /// Its levels among `Casters::levels`, from the one the eye sees on.
    std::uint32_t firstLevel = 0;
    std::uint32_t levelCount = 0;
    Vector center{};
    float radius = 0;
    /// The box's half sides, at right angles to each other.
    std::array<Vector, 3> half{};

    /// How far it reaches from its middle along `way`, times as long as that is.
    [[nodiscard]] float along(const Vector& way) const noexcept;
    /// Whether some of its box lies within `reach` of `place`.
    [[nodiscard]] bool within(const Vector& place, float reach) const noexcept;
};

/// What a frame's shadows may take.
struct Casters {
    /// A level of a caster: how far it is from the whole of it, in meters, and its
    /// runs.
    struct Level {
        float error = 0;
        std::uint32_t firstRun = 0;
        std::uint32_t runCount = 0;
    };
    /// The indices of a run, and its material's place in the frame.
    struct Indices {
        std::uint32_t first = 0;
        std::uint32_t count = 0;
        std::uint32_t material = 0;
    };
    std::vector<ShadowCandidate> each;
    std::vector<Level> levels;
    std::vector<Indices> runs;

    void clear() noexcept;
    /// `caster` into `draws`, for a map whose texels are `texel` meters wide where
    /// it is: the coarsest of its levels that is off by no more than half of one.
    /// How many draws found no room in `most`.
    std::size_t
    into(const ShadowCandidate& caster, float texel, std::size_t most, std::vector<SceneDraw>& draws) const;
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

/// The punctual lights' shadows, for as many of those that ask as the atlas
/// holds and the budget of lights lasts, by how much of the view they may cover
/// (their range over their distance), ties in their order; the rest are
/// counted. A cover earns a side of squares, the largest from a half, halving
/// as the cover halves. What a light had, `shadowed` says, and it keeps that:
/// it counts a quarter more, and its cover must pass what earns another side by
/// a quarter. What is free goes to those that count most. The squares are
/// placed largest first, each at the next free place in the atlas's Morton
/// order, which leaves nothing between them; each takes the casters within
/// its view. What is granted is written into `shadowed`.
void shadowLights(SceneFrame& frame,
                  std::vector<ShadowAsker>& shadowed,
                  const Casters& casters,
                  const LightShadowSettings& atlas,
                  const SceneLimits& limits);

} // namespace rawframe::render_scene
