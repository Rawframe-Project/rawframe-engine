#pragma once

// What the particles' shader reads of an emitter.

#include "rawframe/particles/particles.h"

#include <array>

namespace rawframe::particles_gpu {

/// An emitter as the shader reads it (std140): the acceleration its
/// particles have, and their drag; and the seconds of a particle's past its
/// streak shows, the fewest seconds one lives, and its flipbook's columns
/// and rows; one where light falls on it, and up to one more by how much of its large
/// ones is drawn at half the side, and the share of its life after
/// which the air eats more of it, or for a surface that it eats nothing of how thick
/// a puff of the smoke about it is, and its body's channel, and nought for a
/// haze, or one and the share of its light that a surface lets through; and
/// what the air eats: at birth, by how much more at death, cubes of the
/// billows' noise a meter (nought where it eats none), and how thick a
/// whole puff is (nought for a picture, which hides as its opacity says); and
/// where the eye is in those cubes, and how far the smaller billows have gone
/// on; and its body's
/// square toward the sun.
struct EmitterBlock {
    std::array<float, 4> acceleration{};
    std::array<float, 4> shown{};
    std::array<float, 4> lit{};
    std::array<float, 4> wear{};
    std::array<float, 4> billows{};
    std::array<float, 4> sunken{};
};
static_assert(sizeof(EmitterBlock) == 96, "the particles' shader reads an emitter as 96 bytes");

/// An emitter's block; how much of its large particles is drawn at half the side is
/// known only once its body is.
[[nodiscard]] EmitterBlock blockOf(const particles::EmitterDraw& emitter) noexcept;

} // namespace rawframe::particles_gpu
