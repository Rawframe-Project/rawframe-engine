#pragma once

// What the simulations of a view give its frame to draw, before it is put
// in order.

#include "rawframe/particles/particles.h"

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

} // namespace rawframe::particles
