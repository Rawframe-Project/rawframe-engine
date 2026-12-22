#pragma once

#include <array>

namespace rawframe::render {

/// The air between the eye and what it sees, as every shader that draws at
/// a distance reads it (std140, `air.slang`): the sky's and the ground's
/// light it scatters, with one where there is any air; the sun's, with how
/// much of it goes on ahead; the way to the sun, with how far from the eye
/// the air begins; its two layers' extinction each meter at their height,
/// with one over the meters each thins to 1/e across; and where the eye is
/// above that height, with one over the meters the air comes in over.
struct AirBlock {
    std::array<float, 4> around{};
    std::array<float, 4> sun{};
    std::array<float, 4> toSun{0, 1, 0, 0};
    std::array<float, 4> layers{};
    std::array<float, 4> eye{};
};
static_assert(sizeof(AirBlock) == 80, "the shaders read the air as 80 bytes");

} // namespace rawframe::render
