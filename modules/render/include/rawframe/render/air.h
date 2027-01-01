#pragma once

#include <array>
#include <cstddef>

namespace rawframe::render {

/// A room the air is lit apart in, as `air.slang` reads it (std140): a box,
/// where the eye is in it along its axes; its half sides, with how much light a
/// way sees more or less at the most where it and those before it had the air of
/// the rooms they stand in; how it is turned (a quaternion); and the light its air
/// scatters. The rooms are in the order a place takes them. Which of those before
/// it take its air is in the fourth of `eye`, a bit for each of the first sixteen,
/// and in that of `light` for the rest, whose last says that some of those share air
/// among them: whole numbers a float holds.
struct AirRoom {
    std::array<float, 4> eye{};
    std::array<float, 4> extent{};
    std::array<float, 4> turn{0, 0, 0, 1};
    std::array<float, 4> light{};
};

/// The most rooms a frame's air has, and how often at the most a way through it
/// asks where it goes into one: once each, and again where they share air. Past
/// that the smallest rooms are left out, one the eye is in last, so that no picture
/// holds a slow device for long.
inline constexpr std::size_t kMostAirRooms = 32;
inline constexpr std::size_t kMostAirAsked = 64;

/// The air between the eye and what it sees, as every shader that draws at
/// a distance reads it (std140, `air.slang`): the sky's and the ground's
/// light it scatters, with one where there is any air; the sun's, with how
/// much of it goes on ahead; the way to the sun, with how far from the eye
/// the air begins; its two layers' extinction each meter at their height,
/// with one over the meters each thins to 1/e across; where the eye is
/// above that height, how many rooms there are, and the row its shade begins at in
/// its buffer; the light it scatters where the
/// sun does not reach it, with how much of the sun there is to miss; those rooms; and the ball
/// round each, its middle relative to the eye with its radius's square.
struct AirBlock {
    std::array<float, 4> around{};
    std::array<float, 4> sun{};
    std::array<float, 4> toSun{0, 1, 0, 0};
    std::array<float, 4> layers{};
    std::array<float, 4> eye{};
    std::array<float, 4> shade{};
    std::array<AirRoom, kMostAirRooms> rooms{};
    std::array<std::array<float, 4>, kMostAirRooms> balls{};
};
static_assert(sizeof(AirBlock) == 2656, "the shaders read the air as 2656 bytes");

} // namespace rawframe::render
