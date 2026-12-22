#pragma once

// What the simulations of a view give its frame to draw, before it is put
// in order.

#include "rawframe/particles/particles.h"

namespace rawframe::particles {

/// An emitter to draw and how far from the eye it is, by which the emitters
/// of effects and those of the entities' own are put in one order.
struct Placed {
    float distance = 0;
    EmitterDraw draw;
};

} // namespace rawframe::particles
