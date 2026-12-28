#pragma once

// A visual effect's document made into an effect of Maul VFX.

#include "rawframe/vfx/vfx.h"
#include "shades.h"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <maul-vfx/effect.h>

namespace rawframe::particles {

/// What of an effect depends on the view it is in: whether its particles
/// come in the order a view that looks some way draws them in; and which of
/// its emitters are lit as a haze is, a bit each, whose particles then hide
/// the sun and the sky from one another; and which hide nothing, some of those
/// and the surfaces beside them, that take the sky's shade alone. The ways to
/// the sun and the sky are the parameters past the document's own
/// (`coversParameterOf`).
struct Seen {
    bool sorted = false;
    std::uint64_t lit = 0;
    std::uint64_t clear = 0;

    friend auto operator<=>(const Seen&, const Seen&) = default;
};

/// A lit effect's covers: the sun's, the sky's straight above, and a coarser
/// one of the sun's, in the order of a record's (`ParticleRecord::cover`).
inline constexpr std::int32_t kSunsCover = 0;
inline constexpr std::int32_t kSkysCover = 1;
inline constexpr std::int32_t kSunsCoarseCover = 2;
inline constexpr std::size_t kCoverCount = 3;

/// The first of the parameters a lit effect takes the ways to its covers'
/// lights by, one each. While one is nought its cover is not worked out.
[[nodiscard]] std::int32_t coversParameterOf(const vfx::Vfx& effect) noexcept;

/// What the covers of `effect` cost a step at the most, in cells filled, as
/// `seen` lights it: all it may hold alive in one place as the light sees
/// it. It is of the document alone, so what an effect is given does not
/// change with what it happens to hold.
[[nodiscard]] std::uint64_t cellsOf(const vfx::Vfx& effect, const Seen& seen, Shading shading) noexcept;

/// How far the largest of the lit emitters of `effect` reaches from it, in
/// meters: as far as its particles go by their own speed, and as large as
/// they grow. Of the document alone too.
[[nodiscard]] double reachOf(const vfx::Vfx& effect, const Seen& seen) noexcept;

/// What wear leaves of a puff on the mean, one for none and nought for all of
/// it, as leftOf in particle.slang takes it from puffs of any size.
[[nodiscard]] float wornTo(float wear) noexcept;

/// Whether what the air has eaten of an emitter's particles is kept out of
/// the opacity Maul VFX holds: others are born with that color, and take over
/// nothing the air ate. Its body is then shaded as if nothing were eaten.
[[nodiscard]] bool wearsApart(const vfx::Vfx& effect, std::size_t emitter) noexcept;

/// `effect` compiled in `context`; what Maul VFX refuses of it, where it
/// refuses.
[[nodiscard]] mvfxResult createEffect(
    mvfxContext* context, const vfx::Vfx& effect, const Seen& seen, mvfxEffectId& made, mvfxEffectRefusal& refusal);

} // namespace rawframe::particles
