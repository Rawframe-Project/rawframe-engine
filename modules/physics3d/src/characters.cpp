// SPDX-FileCopyrightText: 2026 Sirac Ozmen
// SPDX-FileCopyrightText: 2022 Erin Catto
// SPDX-FileCopyrightText: 2021 Jorrit Rouwe
// SPDX-License-Identifier: LicenseRef-Rawframe-Source-Available AND MIT
//
// `slide` takes the steps of the mover in Box2D's character sample (SolveMove),
// and `climb` with what `moveCharacter` asks before and after it, in part,
// those of Jolt Physics' CharacterVirtual (ExtendedUpdate, WalkStairs and
// StickToFloor).

#include "characters.h"

#include "casts.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace rawframe::physics3d {

namespace {

/// Trace and slide passes a move may take: each gathers the planes where it
/// stands, solves for the wish, and sweeps as far as that goes.
constexpr int kPasses = 5;
/// A sweep stops this short of what it meets, and is made with a capsule
/// this much thinner, so the next pass starts clear rather than touching.
constexpr float kSkin = 0.005F;
/// How far around the capsule planes are gathered.
constexpr float kCollar = 4 * kSkin;
/// A pass that moves less than this ends the move.
constexpr float kStill = 1.0e-4F;
/// A plane this near after the move is one the character is on.
constexpr float kTouching = 4 * kSkin;
/// The nearest shapes looked at along a sweep that begins inside some.
constexpr std::int32_t kMet = 32;
/// A surface whose normal is less upward than this is a wall or a ceiling,
/// not a slope to slide down.
constexpr float kSlope = 0.05F;
/// Planes gathered before those the filter does not see are left out.
constexpr std::int32_t kGathered = 64;

[[nodiscard]] float lengthOf(m3Vec3 vector) noexcept {
    return std::sqrt((vector.x * vector.x) + (vector.y * vector.y) + (vector.z * vector.z));
}

[[nodiscard]] float dot(m3Vec3 left, m3Vec3 right) noexcept {
    return (left.x * right.x) + (left.y * right.y) + (left.z * right.z);
}

[[nodiscard]] m3Vec3 scaled(m3Vec3 vector, float by) noexcept {
    return m3Vec3{vector.x * by, vector.y * by, vector.z * by};
}

void shift(m3Pos3& at, m3Vec3 by) noexcept {
    at.x += static_cast<double>(by.x);
    at.y += static_cast<double>(by.y);
    at.z += static_cast<double>(by.z);
}

/// Whether a query with `filter` sees a shape: Maul3D's own rule, applied
/// to the mover's planes, which it gathers from every shape.
[[nodiscard]] bool sees(const m3World* world, m3ShapeId shape, m3QueryFilter filter) noexcept {
    std::uint64_t category = 0;
    std::uint64_t mask = 0;
    std::int32_t group = 0;
    m3Shape_GetFilter(world, shape, &category, &mask, &group);
    return (filter.categoryBits & mask) != 0 && (category & filter.maskBits) != 0;
}

using Planes = std::array<m3MoverPlane, M3_MAX_MOVER_PLANES>;

/// The planes around the capsule at `at` that its filter sees, in Maul3D's
/// order; at most M3_MAX_MOVER_PLANES.
std::int32_t collide(const m3World* world, const CharacterShape& shape, m3Pos3 at, Planes& planes) noexcept {
    std::array<m3MoverPlane, kGathered> gathered{};
    const std::int32_t kCount =
        m3World_CollideMover(world, at, shape.halfHeight, shape.radius, kCollar, gathered.data(), kGathered);
    std::int32_t kept = 0;
    for (std::int32_t index = 0; index < kCount && kept < M3_MAX_MOVER_PLANES; ++index) {
        if (sees(world, gathered[static_cast<std::size_t>(index)].shapeId, shape.filter)) {
            planes[static_cast<std::size_t>(kept++)] = gathered[static_cast<std::size_t>(index)];
        }
    }
    return kept;
}

/// The radius of the thinner capsule the sweeps are made with.
[[nodiscard]] float thinnerOf(const CharacterShape& shape) noexcept {
    return std::max(shape.radius - kSkin, shape.radius / 2);
}

/// The closest hit of the thinner capsule at `at` swept along `translation`.
[[nodiscard]] CastResult
cast(const m3World* world, const CharacterShape& shape, m3Pos3 at, m3Vec3 translation) noexcept {
    m3CastHit hit{};
    const bool kHit = m3World_CastCapsuleClosest(world,
                                                 at,
                                                 m3Vec3{0, -shape.halfHeight, 0},
                                                 m3Vec3{0, shape.halfHeight, 0},
                                                 thinnerOf(shape),
                                                 translation,
                                                 shape.filter,
                                                 &hit);
    return castResult(kHit, hit);
}

/// Whether a sweep goes on past what it met: something it began inside, or
/// a shape of the body it is `carried` by, if any.
[[nodiscard]] bool passes(const m3World* world, m3ShapeId shape, m3Vec3 normal, m3BodyId carried) noexcept {
    if (normal.x == 0 && normal.y == 0 && normal.z == 0) {
        return true;
    }
    if (carried.index1 == 0) {
        return false;
    }
    const m3BodyId kOf = m3Shape_GetBody(world, shape);
    return kOf.index1 == carried.index1 && kOf.generation == carried.generation;
}

/// The sweep of the thinner capsule from `at` along `translation`: the part
/// of it that is clear, from 0 to 1. What it begins inside is left to the
/// planes, which push out of it; all else stops it still, or a character
/// pressed into a wall would fall through the floor. The body it is
/// `carried` by has moved already and never stops it: a fast lift is above
/// its rider by then.
[[nodiscard]] float clearPart(
    const m3World* world, const CharacterShape& shape, m3Pos3 at, m3Vec3 translation, m3BodyId carried = {}) noexcept {
    const float kLength = lengthOf(translation);
    if (!(kLength > 0)) {
        return 0;
    }
    const CastResult kHit = cast(world, shape, at, translation);
    if (!kHit.hit) {
        return 1;
    }
    if (!passes(world, kHit.shapeId, kHit.normal, carried)) {
        return std::max(0.0F, kHit.fraction - (kSkin / kLength));
    }
    std::array<m3CastHit, kMet> hits{};
    const std::int32_t kCount = m3World_CastCapsuleAll(world,
                                                       at,
                                                       m3Vec3{0, -shape.halfHeight, 0},
                                                       m3Vec3{0, shape.halfHeight, 0},
                                                       thinnerOf(shape),
                                                       translation,
                                                       shape.filter,
                                                       hits.data(),
                                                       kMet);
    const auto kEnd = hits.begin() + std::min(kCount, kMet);
    const auto kStop = std::find_if(hits.begin(), kEnd, [&](const m3CastHit& hit) {
        return !passes(world, hit.shapeId, hit.normal, carried);
    });
    return kStop == kEnd ? 1 : std::max(0.0F, kStop->fraction - (kSkin / kLength));
}

/// Trace and slide from `at` along `wish`: moves `at`, and says how far. A
/// surface too steep to stand on is a wall: sliding along it never turns a
/// wish that does not rise into one that does, or a character would walk
/// up a cliff.
[[nodiscard]] m3Vec3
slide(const m3World* world, const CharacterShape& shape, float groundNormal, m3Pos3& at, m3Vec3 wish) noexcept {
    Planes planes{};
    m3Vec3 moved{0, 0, 0};
    for (int pass = 0; pass < kPasses; ++pass) {
        const std::int32_t kCount = collide(world, shape, at, planes);
        const m3Vec3 kLeft{wish.x - moved.x, wish.y - moved.y, wish.z - moved.z};
        m3MoverMove solved = m3SolveMover(kLeft, planes.data(), kCount);
        if (wish.y <= 0 && solved.translation.y > 0) {
            for (std::int32_t index = 0; index < kCount; ++index) {
                if ((solved.pressed & (std::uint32_t{1} << static_cast<std::uint32_t>(index))) != 0 &&
                    planes[static_cast<std::size_t>(index)].normal.y < groundNormal) {
                    solved.translation.y = 0;
                    break;
                }
            }
        }
        const float kPart = clearPart(world, shape, at, solved.translation);
        const m3Vec3 kStep = scaled(solved.translation, kPart);
        shift(at, kStep);
        moved.x += kStep.x;
        moved.y += kStep.y;
        moved.z += kStep.z;
        if ((kPart == 1 && solved.pressed == 0) || lengthOf(kStep) < kStill) {
            break;
        }
    }
    return moved;
}

/// How far a move went along the horizontal direction `toward` (a unit
/// vector).
[[nodiscard]] float progressOf(m3Vec3 moved, m3Vec3 toward) noexcept {
    return (moved.x * toward.x) + (moved.z * toward.z);
}

/// Whether a riser stands before the character at `at`, `toward` where it
/// walks: something too steep to walk on.
[[nodiscard]] bool walled(const m3World* world,
                          const CharacterShape& shape,
                          const Character3D& character,
                          m3Pos3 at,
                          m3Vec3 toward) noexcept {
    Planes planes{};
    const std::int32_t kCount = collide(world, shape, at, planes);
    return std::any_of(planes.begin(), planes.begin() + kCount, [&](const m3MoverPlane& plane) {
        return plane.separation <= kTouching && plane.normal.y < character.groundNormal &&
               dot(plane.normal, toward) < 0;
    });
}

/// The step a character climbs: no higher than it is tall.
[[nodiscard]] float stepOf(const CharacterShape& shape, const Character3D& character) noexcept {
    return std::min(character.stepHeight, 2 * (shape.halfHeight + shape.radius));
}

/// The tread of a step the character stands on the edge of, where its own
/// contact is the edge's slanted normal: what a ray down just past the
/// capsule's front meets, if that is walkable ground no lower than its feet
/// at `at` and no higher than the step above where they were at `from`. A
/// steep ramp's face is what the ray meets there, so a ramp is never climbed
/// a step at a time, and the top of a wall is too high.
[[nodiscard]] CastResult treadAt(const m3World* world,
                                 const CharacterShape& shape,
                                 const Character3D& character,
                                 m3Pos3 at,
                                 m3Vec3 toward,
                                 m3Pos3 from) noexcept {
    const float kProbe = shape.radius + kTouching;
    const m3Pos3 kOrigin{
        at.x + static_cast<double>(toward.x * kProbe), at.y, at.z + static_cast<double>(toward.z * kProbe)};
    const float kDepth = shape.halfHeight + shape.radius + kTouching;
    CastResult floor = closestRay(world, kOrigin, m3Vec3{0, -kDepth, 0}, shape.filter);
    const double kBelow = static_cast<double>(shape.halfHeight + shape.radius);
    floor.hit = floor.hit && floor.normal.y >= character.groundNormal &&
                floor.point.y >= at.y - kBelow - static_cast<double>(2 * kTouching) &&
                floor.point.y <= from.y - kBelow + static_cast<double>(stepOf(shape, character) + kSkin);
    return floor;
}

/// Walked into something with its `stepHeight` to climb: up, along the
/// horizontal wish, and back down onto ground. Where it lands, if it lands
/// on such a tread and gets further than `progress` did. A slow walk that
/// `stopped` at a riser gets over its edge by less than a sweep feels: there
/// it goes on at the height it had, until the edge is felt.
[[nodiscard]] bool climb(const m3World* world,
                         const CharacterShape& shape,
                         const Character3D& character,
                         m3Pos3 from,
                         m3Vec3 wish,
                         float progress,
                         m3Pos3 stopped,
                         m3Pos3& landed,
                         CastResult& tread) noexcept {
    const float kAcross = std::sqrt((wish.x * wish.x) + (wish.z * wish.z));
    const m3Vec3 kToward{wish.x / kAcross, 0, wish.z / kAcross};
    const float kStep = stepOf(shape, character);
    m3Pos3 at = from;
    const m3Vec3 kUp{0, kStep, 0};
    const float kLift = kStep * clearPart(world, shape, at, kUp);
    shift(at, m3Vec3{0, kLift, 0});
    const m3Vec3 kAhead = slide(world, shape, character.groundNormal, at, m3Vec3{wish.x, 0, wish.z});
    if (!(progressOf(kAhead, kToward) > progress + kStill)) {
        return false;
    }
    const float kReach = kLift + kSkin;
    const CastResult kLand = cast(world, shape, at, m3Vec3{0, -kReach, 0});
    if (kLand.hit) {
        if (kLand.normal.x == 0 && kLand.normal.y == 0 && kLand.normal.z == 0) {
            return false;
        }
        shift(at, m3Vec3{0, -std::max(0.0F, (kLand.fraction * kReach) - kSkin), 0});
    } else if (walled(world, shape, character, stopped, kToward)) {
        at.y = from.y;
    } else {
        return false;
    }
    tread = treadAt(world, shape, character, at, kToward, from);
    if (!tread.hit) {
        return false;
    }
    landed = at;
    return true;
}

/// What a character at `at` stands on: of the planes it touches, the most
/// upward.
[[nodiscard]] CharacterMove classify(const m3World* world,
                                     const CharacterShape& shape,
                                     const Character3D& character,
                                     m3Pos3 at,
                                     Planes& planes,
                                     std::int32_t& count) noexcept {
    count = collide(world, shape, at, planes);
    CharacterMove found;
    for (std::int32_t index = 0; index < count; ++index) {
        const m3MoverPlane& plane = planes[static_cast<std::size_t>(index)];
        if (plane.separation <= kTouching && plane.normal.y > kSlope &&
            (found.ground == physics::Ground::Airborne || plane.normal.y > found.normal.y)) {
            found.normal = plane.normal;
            found.groundShape = plane.shapeId;
            found.ground =
                plane.normal.y >= character.groundNormal ? physics::Ground::Grounded : physics::Ground::Sliding;
        }
    }
    if (found.ground != physics::Ground::Grounded) {
        found.groundShape = {};
    }
    return found;
}

/// The dynamic bodies among `planes` that stopped the move short of
/// `wish` and that the character may push, each once, by the most it was
/// stopped short against any of its planes.
void push(const m3World* world,
          const CharacterShape& shape,
          const Character3D& character,
          m3Pos3 at,
          m3Vec3 shortBy,
          float seconds,
          const Planes& planes,
          std::int32_t count,
          CharacterMove& move) noexcept {
    if (!(character.mass > 0) || !(character.pushRatio > 0) || !(seconds > 0)) {
        return;
    }
    std::array<float, M3_MAX_MOVER_PLANES> stopped{};
    for (std::int32_t index = 0; index < count; ++index) {
        const m3MoverPlane& plane = planes[static_cast<std::size_t>(index)];
        // Ground is stood on, not pushed.
        const float kInto = -dot(shortBy, plane.normal);
        if (plane.separation > kTouching || plane.normal.y >= character.groundNormal || !(kInto > 0)) {
            continue;
        }
        const m3BodyId kBody = m3Shape_GetBody(world, plane.shapeId);
        if (m3Body_GetType(world, kBody) != m3_dynamicBody) {
            continue;
        }
        const float kWeight = m3Body_GetMass(world, kBody);
        if (!(kWeight > 0) || kWeight > character.pushRatio * character.mass) {
            continue;
        }
        // The point of the capsule's side nearest the plane, level with its
        // center.
        const float kOut = shape.radius + std::max(0.0F, plane.separation);
        const m3Pos3 kPoint{at.x - static_cast<double>(plane.normal.x * kOut),
                            at.y - static_cast<double>(plane.normal.y * kOut),
                            at.z - static_cast<double>(plane.normal.z * kOut)};
        std::int32_t slot = 0;
        while (slot < move.pushCount &&
               !(move.pushes[static_cast<std::size_t>(slot)].body.index1 == kBody.index1 &&
                 move.pushes[static_cast<std::size_t>(slot)].body.generation == kBody.generation)) {
            ++slot;
        }
        if (slot < move.pushCount && !(kInto > stopped[static_cast<std::size_t>(slot)])) {
            continue;
        }
        // A body no heavier than the character takes the speed it was
        // stopped short by; a heavier one, as much less as it is heavier.
        const float kSpeed = kInto / seconds;
        const float kImpulse = std::min(character.mass, kWeight) * kSpeed;
        if (slot == move.pushCount) {
            ++move.pushCount;
        }
        stopped[static_cast<std::size_t>(slot)] = kInto;
        move.pushes[static_cast<std::size_t>(slot)] =
            CharacterPush{.body = kBody, .impulse = scaled(plane.normal, -kImpulse), .point = kPoint};
    }
}

} // namespace

CharacterMove moveCharacter(const m3World* world,
                            const CharacterShape& shape,
                            m3Pos3 from,
                            m3Vec3 wish,
                            const Character3D& character,
                            bool wasGrounded,
                            float seconds) noexcept {
    m3Pos3 at = from;
    m3Vec3 moved = slide(world, shape, character.groundNormal, at, wish);

    // Grounded, not rising, and stopped short across: a step it may climb.
    bool climbed = false;
    CastResult tread{};
    const float kAcross = std::sqrt((wish.x * wish.x) + (wish.z * wish.z));
    const bool kMayClimb = wasGrounded && character.stepHeight > 0 && wish.y <= 0 && kAcross > kStill;
    if (kMayClimb) {
        const m3Vec3 kToward{wish.x / kAcross, 0, wish.z / kAcross};
        const float kProgress = progressOf(moved, kToward);
        m3Pos3 landed{};
        if (kProgress < kAcross - kStill && climb(world, shape, character, from, wish, kProgress, at, landed, tread)) {
            at = landed;
            moved = m3Vec3{static_cast<float>(at.x - from.x),
                           static_cast<float>(at.y - from.y),
                           static_cast<float>(at.z - from.z)};
            climbed = true;
        }
    }
    const float kLift = climbed ? moved.y : 0;

    Planes planes{};
    std::int32_t count = 0;
    CharacterMove on = classify(world, shape, character, at, planes, count);
    // Up a step it may rest on the step's edge, whose slanted normal is no
    // ground: what it stands on is the tread the climb found, or on its way
    // over the edge since, the tread still before it.
    if (!climbed && kMayClimb && on.ground == physics::Ground::Sliding &&
        (on.normal.x * wish.x) + (on.normal.z * wish.z) < 0) {
        tread = treadAt(world, shape, character, at, m3Vec3{wish.x / kAcross, 0, wish.z / kAcross}, at);
    }
    if (tread.hit && on.ground != physics::Ground::Grounded) {
        on.ground = physics::Ground::Grounded;
        on.normal = tread.normal;
        on.groundShape = tread.shapeId;
    }

    // Walked off ground it stood on, and not rising: down to ground within
    // the snap below, if there is any.
    if (on.ground != physics::Ground::Grounded && wasGrounded && character.snap > 0 && wish.y <= 0) {
        const float kReach = character.snap + kSkin;
        const CastResult kHit = cast(world, shape, at, m3Vec3{0, -kReach, 0});
        if (kHit.hit && kHit.normal.y >= character.groundNormal) {
            const float kDrop = std::max(0.0F, (kHit.fraction * kReach) - kSkin);
            shift(at, m3Vec3{0, -kDrop, 0});
            moved.y -= kDrop;
            on = classify(world, shape, character, at, planes, count);
        }
    }
    on.translation = moved;
    on.lift = kLift;
    on.climbed = climbed;
    if (!climbed) {
        push(world,
             shape,
             character,
             at,
             m3Vec3{wish.x - moved.x, wish.y - moved.y, wish.z - moved.z},
             seconds,
             planes,
             count,
             on);
    }
    return on;
}

bool characterFits(const m3World* world, const CharacterShape& shape, m3Pos3 at) noexcept {
    // The thinner capsule, so ground it stands a skin above is no overlap.
    std::array<m3ShapeId, 1> overlapped{};
    return m3World_OverlapCapsule(world,
                                  at,
                                  m3Vec3{0, -shape.halfHeight, 0},
                                  m3Vec3{0, shape.halfHeight, 0},
                                  thinnerOf(shape),
                                  shape.filter,
                                  overlapped.data(),
                                  static_cast<std::int32_t>(overlapped.size())) == 0;
}

m3Vec3 sweepCharacter(
    const m3World* world, const CharacterShape& shape, m3Pos3 from, m3Vec3 translation, m3BodyId carried) noexcept {
    return scaled(translation, clearPart(world, shape, from, translation, carried));
}

} // namespace rawframe::physics3d
