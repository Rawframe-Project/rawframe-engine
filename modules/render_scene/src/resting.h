#pragma once

// Which casters of a punctual light's square stand still to the light, so that
// what they throw into it is drawn once and kept.

#include "lights.h"
#include "rawframe/render_scene/scene.h"
#include "space.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace rawframe::render_scene {

/// Whether what a program's caster throws may change with time: it moves its
/// vertices, cuts holes into it, or lets light through, which its shadow is cut
/// by. What it works out of a color is not in the shadow otherwise.
[[nodiscard]] bool castsWithTime(const material::ProgramMaterial* program) noexcept;

/// A model a square takes: its draw, and which of a list of ranges it casts by.
struct SlotCaster {
    const ShadowCandidate* of = nullptr;
    std::size_t firstRange = 0;
    std::size_t rangeCount = 0;
};

/// What a view's squares held in the frame before. A caster stands still while
/// it keeps its place to the light, not to the World: the table in a coach
/// stands still to its lamp however fast the coach goes, and the rails beneath
/// do not.
///
/// Whatever is new that changes a shadow has to be noticed here or by the
/// device's side, or a kept square goes stale. Noticed here: a caster that comes
/// or goes, its place, turn and size to the lamp, its mesh, pieces and material,
/// the color of one that is cut, the square's cone, near plane and side; a pose
/// and a program that moves, cuts or transmits by time never stand (`castsWithTime`). By
/// the device's side (`KeptSquares`): a mesh or a texture that arrives or is
/// loaded anew, a material's numbers and program, a place in the atlas given to
/// another, the atlas's side, a frame that was not submitted.
class RestingCasters {
public:
    /// A frame begins; the squares that `sort` is not asked for in it are
    /// forgotten at the next.
    void begin();

    /// Sorts what `slot`, the square of `face` of the light of `entity`, takes,
    /// into those that stand still and those that do not, each in the order it
    /// came in, gives how many the first are, and writes into `slot` what they
    /// are known by. Each casts by its share of `ranges`. The materials are
    /// those of `frame`.
    ///
    /// One that leaves the still ones does so at once, or its shadow would stay
    /// behind. One that came to rest may wait to join them, drawn as a moving
    /// one until then: only so many squares a frame are drawn anew for that.
    std::size_t sort(ShadowSlot& slot,
                     world::EntityHandle entity,
                     std::uint32_t face,
                     std::vector<SlotCaster>& casters,
                     std::span<const Range> ranges,
                     const SceneFrame& frame);

private:
    /// A caster, and where the middle and the half sides of its box are to the
    /// light, along the square's axes, as they were last drawn.
    struct Caster {
        world::EntityHandle entity;
        std::uint64_t mesh = 0;
        std::uint64_t material = 0;
        std::uint32_t firstIndex = 0;
        std::uint32_t indexCount = 0;
        /// Made of the ranges it casts by.
        std::uint64_t ranges = 0;
        /// How much of one that is cut is there; one for any other.
        float alpha = 1;
        std::array<Vector, 4> placed{};
        /// How many frames it has kept its place, up to those it needs.
        std::uint32_t rested = 0;

        /// Whether it is the same one, by whatever ranges it casts.
        [[nodiscard]] bool same(const Caster& other) const noexcept;
    };

    struct Square {
        world::EntityHandle entity;
        std::uint32_t face = 0;
        std::uint32_t side = 0;
        float tangent = 0;
        float near = 0;
        std::uint64_t still = 0;
        std::vector<Caster> casters;
    };

    /// What a square's still casters are known by: what they are and where.
    [[nodiscard]] static std::uint64_t knownBy(const Square& square) noexcept;

    /// How many squares were joined in this frame.
    std::uint32_t joined_ = 0;
    std::vector<Square> before_;
    std::vector<Square> now_;
};

} // namespace rawframe::render_scene
