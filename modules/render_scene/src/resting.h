#pragma once

// Which casters of a punctual light's square stand still to the light, so that
// what they throw into it is drawn once and kept.

#include "lights.h"
#include "rawframe/render_scene/scene.h"
#include "space.h"

#include <array>
#include <cstdint>
#include <vector>

namespace rawframe::render_scene {

/// Whether what a program's caster throws changes with time: it moves its
/// vertices, or cuts holes into it. What it works out of a color is not in the
/// shadow.
[[nodiscard]] bool castsWithTime(const material::ProgramMaterial* program) noexcept;

/// What a view's squares held in the frame before. A caster stands still while
/// it keeps its place to the light, not to the World: the table in a coach
/// stands still to its lamp however fast the coach goes, and the rails beneath
/// do not.
class RestingCasters {
public:
    /// A frame begins; the squares that `sort` is not asked for in it are
    /// forgotten at the next.
    void begin();

    /// Sorts what `slot`, the square of `face` of the light of `entity`, takes,
    /// into those that stand still and those that do not, each in the order it
    /// came in, and writes into `slot` how many the first are and what they are
    /// known by. The materials are those of `frame`.
    ///
    /// One that leaves the still ones does so at once, or its shadow would stay
    /// behind. One that came to rest may wait to join them, drawn as a moving
    /// one until then: only so many squares a frame are drawn anew for that.
    void sort(ShadowSlot& slot,
              world::EntityHandle entity,
              std::uint32_t face,
              std::vector<const ShadowCandidate*>& casters,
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
        /// How much of one that is cut is there; one for any other.
        float alpha = 1;
        std::array<Vector, 4> placed{};
        /// How many frames it has kept its place, up to those it needs.
        std::uint32_t rested = 0;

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
