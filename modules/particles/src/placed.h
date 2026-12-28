#pragma once

// What the simulations of a view give its frame to draw, before it is put
// in order.

#include "rawframe/particles/particles.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace rawframe::particles {

/// An emitter to draw and how far from the eye it is, by which the emitters
/// of effects and those of the entities' own are put in one order.
struct Placed {
    float distance = 0;
    /// What it is a part of: an entity's effect is one body, lit as one,
    /// and an emitter alone another.
    std::uint64_t body = 0;
    /// Whether it does not reach the view.
    bool unseen = false;
    EmitterDraw draw;
};

/// The seconds a frame is played for at the most: past twice the longest life
/// every particle is one born since.
[[nodiscard]] inline double mostSeconds(const Limits& limits) noexcept {
    return (2 * double{limits.maximumParticleLifetime}) + 1;
}

/// Puts `from`, where what emits was a frame of `elapsed` seconds ago, on its
/// way `to` where it is now: of a frame longer than it is played for it goes the
/// end of the way, as fast as it went it all.
inline void
goLast(std::array<double, 3>& from, const std::array<double, 3>& to, double elapsed, const Limits& limits) noexcept {
    const double kPlayed = mostSeconds(limits);
    for (std::size_t axis = 0; axis < 3 && elapsed > kPlayed; ++axis) {
        from.at(axis) = std::lerp(to.at(axis), from.at(axis), kPlayed / elapsed);
    }
}

} // namespace rawframe::particles
