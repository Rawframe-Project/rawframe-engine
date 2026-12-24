#pragma once

// Which casters of a punctual light's square stand still to the light, so that
// what they throw into it is drawn once and kept.

#include "lights.h"
#include "rawframe/render_scene/scene.h"
#include "space.h"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace rawframe::render_scene {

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
    /// known by. `materials` are the identities of the frame's.
    void sort(ShadowSlot& slot,
              world::EntityHandle entity,
              std::uint32_t face,
              std::vector<const ShadowCandidate*>& casters,
              std::span<const std::uint64_t> materials);

    /// Every square is drawn anew: a mesh or a material may be another one.
    void forget() noexcept;

private:
    /// A caster, and where the middle and the half sides of its box are to the
    /// light, along the square's axes, as they were last drawn.
    struct Caster {
        world::EntityHandle entity;
        std::uint64_t mesh = 0;
        std::uint64_t material = 0;
        std::uint32_t firstIndex = 0;
        std::uint32_t indexCount = 0;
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

    std::vector<Square> before_;
    std::vector<Square> now_;
    /// The last a square's still casters were known by.
    std::uint64_t given_ = 0;
};

} // namespace rawframe::render_scene
