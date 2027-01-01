#pragma once

// The character controller's move (components.h's Character2D), on Maul2D's
// mover kit: private to the module, as Maul2D is.

#include "rawframe/physics/ground.h"
#include "rawframe/physics2d/components.h"

#include <array>
#include <cstdint>
#include <maul2d/maul2d.h>

namespace rawframe::physics2d {

/// A shove a move gives a dynamic body that stopped it: an impulse at a
/// point on the body's surface.
struct CharacterPush {
    m2BodyId body{};
    m2Vec2 impulse{0, 0};
    m2Pos2 point{0, 0};
};

/// Where a character's move took it, what it ended on, and the bodies it
/// pushes.
struct CharacterMove {
    m2Vec2 translation{0, 0};
    physics::Ground ground = physics::Ground::Airborne;
    m2Vec2 normal{0, 0};
    /// What it stands on while Grounded.
    m2ShapeId groundShape{};
    /// Whether it climbed a step, and how far up: the part of the
    /// translation made at once, before the step, rather than as velocity.
    bool climbed = false;
    float lift = 0;
    std::array<CharacterPush, M2_MAX_MOVER_PLANES> pushes{};
    std::int32_t pushCount = 0;
    /// What is deepest in it after its move, and how deep.
    m2ShapeId presses{};
    float pressed = 0;
};

/// An upright capsule of `radius` and `halfHeight` posed somewhere, and the
/// solids `filter` sees: what every query of a character's is about.
struct CharacterShape {
    float radius = 0;
    float halfHeight = 0;
    m2QueryFilter filter{};
};

/// Moves the capsule posed at `from` as far along `wish` (meters) as the
/// solids allow, sliding along what it meets, and says what it stands on
/// after. `wasGrounded` and the character's `snap` step it down to ground it
/// walked off, and its `stepHeight` up onto a step it walked into;
/// `goes` is how fast what carries it goes, which a push adds to its own speed,
/// and `seconds` the tick's length, which that push's impulse is over. Reads
/// the world only.
[[nodiscard]] CharacterMove moveCharacter(const m2World* world,
                                          const CharacterShape& shape,
                                          m2Transform from,
                                          m2Vec2 wish,
                                          const Character2D& character,
                                          bool wasGrounded,
                                          m2Vec2 goes,
                                          float seconds) noexcept;

/// Whether the capsule has room at `at`: nothing it would overlap there,
/// ground a skin under it aside.
[[nodiscard]] bool characterFits(const m2World* world, const CharacterShape& shape, m2Transform at) noexcept;

/// How much of `translation` the capsule at `from` sweeps clear of what it
/// meets, past what it starts inside and past the body it is `carried` by.
[[nodiscard]] m2Vec2 sweepCharacter(
    const m2World* world, const CharacterShape& shape, m2Transform from, m2Vec2 translation, m2BodyId carried) noexcept;

/// How far the capsule at `from` gets in `seconds` at `speed`, as the bodies
/// about it go on at theirs: one that goes along, as the coach it jumped in,
/// is not in its way. What it runs into takes its part of `speed`, down to the
/// speed that itself goes at.
[[nodiscard]] m2Vec2 driftCharacter(
    const m2World* world, const CharacterShape& shape, m2Transform from, m2Vec2& speed, float seconds) noexcept;

} // namespace rawframe::physics2d
