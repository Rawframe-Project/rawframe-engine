#pragma once

#include <array>
#include <cstddef>

namespace rawframe::render {

/// A room the air is lit apart in, as `air.slang` reads it (std140): a box,
/// where the eye is in it along its axes, with the row it is of; its half
/// sides, with how much light a way sees more or less at the most where it and
/// those before it had the air of the rooms they stand in; how it is turned (a
/// quaternion); and the light its air scatters.
/// The rooms are in the order a place takes them, and those that follow one
/// another with one light are a row.
struct AirRoom {
    std::array<float, 4> eye{};
    std::array<float, 4> extent{};
    std::array<float, 4> turn{0, 0, 0, 1};
    std::array<float, 4> light{};
};

/// The most rooms a frame's air has.
inline constexpr std::size_t kMostAirRooms = 32;

/// The air between the eye and what it sees, as every shader that draws at
/// a distance reads it (std140, `air.slang`): the sky's and the ground's
/// light it scatters, with what the haze takes of red over what it takes of
/// green, over a half where there is any air; the sun's, with how
/// much of it goes on ahead; the way to the sun, with how far from the eye
/// the air begins; its two layers' extinction each meter at their height,
/// with one over the meters each thins to 1/e across; where the eye is
/// above that height, how many rooms there are, which holds the eye, the first
/// where several do, counted from one, and what the haze takes of blue over what
/// it takes of green; those rooms; and the ball round each, its middle relative to the eye with its radius's square.
struct AirBlock {
    std::array<float, 4> around{};
    std::array<float, 4> sun{};
    std::array<float, 4> toSun{0, 1, 0, 0};
    std::array<float, 4> layers{};
    std::array<float, 4> eye{0, 0, 0, 1};
    std::array<AirRoom, kMostAirRooms> rooms{};
    std::array<std::array<float, 4>, kMostAirRooms> balls{};
};
static_assert(sizeof(AirBlock) == 2640, "the shaders read the air as 2640 bytes");

} // namespace rawframe::render
