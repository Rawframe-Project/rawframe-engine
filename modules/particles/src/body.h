#pragma once

// Many soft particles lit as the one body they make: a plume, a cloud of
// dust. A particle alone knows only its own disc, and a heap of lit discs
// reads as a heap; what makes a body of them is where each sits across it,
// and how much of the rest stands between it and the light. The first is
// found here, the second is Maul VFX's covers (effect.cpp).

#include <array>
#include <span>
#include <vector>

namespace rawframe::particles {

/// The farthest across its body a particle is taken to be, one that strays
/// from it too.
inline constexpr float kFarthestAcross = 1.25F;

/// A particle of a body: where it is, half its size, its opacity, and its
/// age, in any unit all of a body's share.
struct BodyPoint {
    std::array<float, 3> place{};
    float radius = 0;
    float opacity = 0;
    float age = 0;
};

/// Where each of `points` is across the one body they make, in their order:
/// nought at its middle and one at its edge, out along that way. Moving a
/// particle a little changes the answer for any but a little.
void placeInBody(std::span<const BodyPoint> points, std::vector<std::array<float, 3>>& made);

} // namespace rawframe::particles
