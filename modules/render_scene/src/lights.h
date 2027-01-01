#pragma once

#include "clusters.h"
#include "pieces.h"
#include "probes.h"
#include "rawframe/render_scene/scene.h"
#include "space.h"

#include <array>
#include <span>
#include <vector>

namespace rawframe::render_scene {

class RestingCasters;

/// A model a shadow may take: its draw, and what holds it relative to the eye,
/// a sphere and a box about the same middle. Along a wide flat model the sphere
/// reaches far past it, and into every lamp above it.
struct ShadowCandidate {
    /// What it draws, kept apart: most are left out by where they are alone.
    const SceneDraw* draw = nullptr;
    Vector center{};
    float radius = 0;
    /// The box's half sides, at right angles to each other.
    std::array<Vector, 3> half{};
    /// Whether it may change where it stands: posed, or by its material.
    bool moves = false;
    /// Whether it is near enough to cast into the sun's cascades.
    bool sunlit = false;
    /// Those that stand for it, of a mesh that is cut, which is `scale` times
    /// as large here, in a view that shows what is off by more than `shown`
    /// meters a meter ahead.
    std::span<const mesh::Piece> pieces{};
    float scale = 1;
    float shown = 0;

    /// Calls `take` with each run of indices it casts by into a map that takes
    /// nothing from what is `outside(center, radius)`, and is no finer there
    /// than `fine(center, radius)` meters. It is no finer than the view draws
    /// it either: a surface would lie in the shadow of its own finer self.
    template <typename Fine, typename Outside, typename Take>
    void cast(const Fine& fine, const Outside& outside, const Take& take) const {
        if (pieces.empty()) {
            take(Range{.firstIndex = draw->firstIndex, .indexCount = draw->indexCount});
            return;
        }
        choosePieces(
            pieces,
            draw->model,
            scale,
            outside,
            [&](const Vector& middle, float wide) {
                return std::max(fine(middle, wide), shownOff(middle, wide, shown));
            },
            take);
    }

    /// How far it reaches from its middle along `way`, times as long as that is.
    [[nodiscard]] float along(const Vector& way) const noexcept;
    /// Whether some of its box lies within `reach` of `place`.
    [[nodiscard]] bool within(const Vector& place, float reach) const noexcept;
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
/// reach; the rest counted. One in a room of `rooms` lights that alone, and is
/// not kept where the view sees none of it. `shadowed` says which kept light
/// asks for shadows, with the squares it had when it was last said.
void clusterLights(SceneFrame& frame,
                   std::span<const LightInstance> punctual,
                   const SceneCamera& camera,
                   const std::array<Vector, 3>& axes,
                   const ViewShape& view,
                   const SceneLimits& limits,
                   std::span<const ClosedRoom> rooms,
                   std::vector<ShadowAsker>& shadowed,
                   std::vector<ClusterName>& named);

/// The punctual lights' shadows, for as many of those that ask as the atlas
/// holds and the budget of lights lasts, by how much of the view they may cover
/// (their range over their distance), ties in their order; the rest are
/// counted. A cover earns a side of squares, the largest from a half, halving
/// as the cover halves. What a light had, `shadowed` says, and it keeps that:
/// it counts a quarter more, and its cover must pass what earns another side by
/// a quarter. What is free goes to those that count most. The squares are
/// placed largest first, those of one side by their lights' order, each at the
/// next free place in the atlas's Morton order, which leaves nothing between
/// them; so a square stays where it is until a side changes. Each takes the
/// candidates within its view, those that stand still by `resting` first. What
/// is granted is written into `shadowed`.
void shadowLights(SceneFrame& frame,
                  std::vector<ShadowAsker>& shadowed,
                  std::span<const ShadowCandidate> candidates,
                  const LightShadowSettings& atlas,
                  const SceneLimits& limits,
                  RestingCasters& resting);

} // namespace rawframe::render_scene
