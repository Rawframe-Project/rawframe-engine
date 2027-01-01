#pragma once

// A character's part of the step: its stance, its move, and what carries it.

#include "bodies.h"
#include "rawframe/physics2d/components.h"
#include "rawframe/physics2d/physics.h"

#include <maul2d/maul2d.h>

namespace rawframe::physics2d {

struct Walks {
    m2World* physics = nullptr;
    /// The solids the character meets.
    m2QueryFilter filter{};
    float seconds = 0;
    Physics2DStatistics* statistics = nullptr;
};

/// A character's move this tick, as the velocity its kinematic body steps
/// with, after its stance changes as far as it may; one that is not a made
/// kinematic capsule stays Airborne and moves as its body would. What it keeps
/// of the speed of the ground it left is no part of that velocity.
/// Answers what presses it.
m2ShapeId walk(const Walks& walks, Character2D& character, Mapped& entry, float& pressed);

/// After the step: the character carried with what it stood on as the step
/// moved it, swept as its own move is, or in the air by what it keeps of the
/// speed of what it left.
void carry(const Walks& walks, Mapped& entry);

} // namespace rawframe::physics2d
