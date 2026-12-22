#pragma once

// Many soft particles lit as the one body they make: a plume, a cloud of
// dust. A particle alone knows only its own disc, and a heap of lit discs
// reads as a heap; what makes a body of them is where each sits across it,
// and how much of the rest stands between it and the light.

#include <array>
#include <cstdint>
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

/// What a particle is of its body: where it is across the body, nought at
/// its middle and one at its edge, out along that way; and the share of the
/// sun's light, and of the light from above, that reaches it through the
/// rest.
struct BodyLight {
    std::array<float, 3> across{};
    float sun = 1;
    float sky = 1;
};

/// Lights bodies, one after another, keeping its memory from one to the
/// next.
class BodyLighter {
public:
    /// The light of each of `points`, in their order: one body, with the sun
    /// that way, a unit direction. Moving a particle a little changes the
    /// light of any but a little.
    void light(std::span<const BodyPoint> points, const std::array<float, 3>& toSun, std::vector<BodyLight>& made);

private:
    void spine(std::span<const BodyPoint> points, std::vector<BodyLight>& made);
    /// The share of light from `way` that reaches each point.
    void passing(std::span<const BodyPoint> points, const std::array<float, 3>& way, std::vector<float>& made);

    std::vector<float> cells_;
    std::vector<float> passed_;
};

} // namespace rawframe::particles
