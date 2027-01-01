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
#include <limits>

namespace rawframe::physics3d {

namespace {

/// Trace and slide passes a move may take: each gathers the planes where it
/// stands, solves for the wish, and sweeps as far as that goes.
constexpr int kPasses = 5;
/// What a character may run into in one tick by the speed it keeps of ground it
/// left.
constexpr int kDrifts = 3;
/// The greatest force a character pushes with where its component names none, in
/// newtons: about a person's.
constexpr float kPush = 500;
/// A sweep stops this short of what it meets, and is made with a capsule
/// this much thinner, so the next pass starts clear rather than touching.
constexpr float kSkin = 0.005F;
/// How far around the capsule planes are gathered.
constexpr float kCollar = 4 * kSkin;
/// How many times as far as it lies in something it may be pushed out of it.
constexpr float kFurthest = 4;
/// A pass that moves less than this ends the move.
constexpr float kStill = 1.0e-4F;
/// One that gets on by less than this part of a fall is held up.
constexpr float kHeldUp = 0.1F;
/// A plane this near after the move is one the character is on.
constexpr float kTouching = 4 * kSkin;
/// How far down the ground is looked for that a character is near enough to: from
/// the thinner capsule, straight down onto a slope.
constexpr float kSettle = 2 * (kTouching + kSkin);
/// How far down a character that only touches what is too steep to stand on is
/// tried to go, to learn whether it is held there.
constexpr float kFall = 4 * kTouching;
/// Bodies whose speeds differ by less, in meters a second, go together.
constexpr float kTogether = 0.05F;
/// The core of a capsule, as a part of its radius: what a sweep that begins
/// inside something still keeps out of everything else.
constexpr float kCore = 0.25F;
/// How far into what it meets a sweep of Maul3D ends.
constexpr float kSlop = 0.005F;
/// How far short of what stops it the core ends.
constexpr float kCoreShort = 2 * kSkin;
/// A way goes into a plane that it leads toward by more than this part of itself.
constexpr float kInward = 1.0e-3F;
/// The nearest shapes looked at along a sweep that begins inside some.
constexpr std::int32_t kMet = 32;
/// A surface whose normal is less upward than this is a wall or a ceiling,
/// not a slope to slide down.
constexpr float kSlope = 0.05F;
/// Ground whose normal is more upward than this is level.
constexpr float kLevelGround = 0.9999F;
/// A way out whose normal is more upward or downward than this is up or down.
constexpr float kUpright = 0.5F;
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

/// `plane` as it is told, or from the side the character is on. What came past
/// the middle of its head, as a lift that comes down on it, is told as something
/// under it whose far side is the nearer one, and would lift it out on top.
[[nodiscard]] m3MoverPlane
righted(const m3World* world, const CharacterShape& shape, m3Pos3 at, m3MoverPlane plane) noexcept {
    if (plane.separation > -shape.radius || std::abs(plane.normal.y) < kUpright) {
        return plane;
    }
    // Against the way out it is told to take, from its own middle.
    const float kEnd = plane.normal.y > 0 ? shape.halfHeight : -shape.halfHeight;
    const float kReach = plane.normal.y > 0 ? shape.radius : -shape.radius;
    const m3Vec3 kToward{0, kEnd + kReach, 0};
    m3CastHit hit{};
    if (!m3World_CastRayClosest(world, at, kToward, shape.filter, &hit) || hit.shapeId.index1 != plane.shapeId.index1 ||
        !(hit.normal.y * plane.normal.y < 0)) {
        return plane;
    }
    const m3Vec3 kFrom{static_cast<float>(at.x - hit.point.x),
                       static_cast<float>(at.y - hit.point.y) + kEnd,
                       static_cast<float>(at.z - hit.point.z)};
    plane.normal = hit.normal;
    plane.separation = dot(kFrom, hit.normal) - shape.radius;
    return plane;
}

/// The planes around the capsule at `at` that its filter sees, in Maul3D's
/// order; at most M3_MAX_MOVER_PLANES.
std::int32_t collide(const m3World* world, const CharacterShape& shape, m3Pos3 at, Planes& planes) noexcept {
    std::array<m3MoverPlane, kGathered> gathered{};
    const std::int32_t kCount =
        m3World_CollideMover(world, at, shape.halfHeight, shape.radius, kCollar, gathered.data(), kGathered);
    std::int32_t kept = 0;
    for (std::int32_t index = 0; index < kCount && kept < M3_MAX_MOVER_PLANES; ++index) {
        if (sees(world, gathered[static_cast<std::size_t>(index)].shapeId, shape.filter)) {
            planes[static_cast<std::size_t>(kept++)] =
                righted(world, shape, at, gathered[static_cast<std::size_t>(index)]);
        }
    }
    return kept;
}

/// The radius of the thinner capsule the sweeps are made with.
[[nodiscard]] float thinnerOf(const CharacterShape& shape) noexcept {
    return std::max(shape.radius - kSkin, shape.radius / 2);
}

/// How far short of what stops it that capsule ends, so that the whole one stays
/// a skin from it: touched, the step would pass the character's speed on to it.
[[nodiscard]] float shortOf(const CharacterShape& shape) noexcept {
    return kSkin + kSlop + shape.radius - thinnerOf(shape);
}

/// The closest hit of the capsule of `radius` at `at` swept along
/// `translation`; the thinner one's unless another is given.
[[nodiscard]] CastResult
cast(const m3World* world, const CharacterShape& shape, m3Pos3 at, m3Vec3 translation, float radius) noexcept {
    m3CastHit hit{};
    const bool kHit = m3World_CastCapsuleClosest(world,
                                                 at,
                                                 m3Vec3{0, -shape.halfHeight, 0},
                                                 m3Vec3{0, shape.halfHeight, 0},
                                                 radius,
                                                 translation,
                                                 shape.filter,
                                                 &hit);
    return castResult(kHit, hit);
}

[[nodiscard]] CastResult
cast(const m3World* world, const CharacterShape& shape, m3Pos3 at, m3Vec3 translation) noexcept {
    return cast(world, shape, at, translation, thinnerOf(shape));
}

/// Whether `shape` is of the body a character is `carried` by, if any, or of one
/// that goes along with that body at `point`.
[[nodiscard]] bool goesAlong(const m3World* world, m3ShapeId shape, m3Pos3 point, m3BodyId carried) noexcept {
    if (carried.index1 == 0) {
        return false;
    }
    const m3BodyId kOf = m3Shape_GetBody(world, shape);
    if (kOf.index1 == carried.index1 && kOf.generation == carried.generation) {
        return true;
    }
    if (m3Body_GetType(world, kOf) == m3_staticBody) {
        return false;
    }
    const m3Vec3 kIts = m3Body_GetWorldPointVelocity(world, kOf, point);
    const m3Vec3 kOurs = m3Body_GetWorldPointVelocity(world, carried, point);
    return lengthOf(m3Vec3{kIts.x - kOurs.x, kIts.y - kOurs.y, kIts.z - kOurs.z}) < kTogether;
}

/// Whether a sweep goes on past what it met: something it began inside, or what
/// `goesAlong`.
[[nodiscard]] bool passes(const m3World* world, const CastResult& met, m3BodyId carried) noexcept {
    return (met.normal.x == 0 && met.normal.y == 0 && met.normal.z == 0) ||
           goesAlong(world, met.shapeId, met.point, carried);
}

/// The part of the sweep of a capsule of `radius` from `at` along
/// `translation` that is clear, from 0 to 1, but for what it `passes`, ending
/// `short` of what stops it; and whether it `began` inside something.
[[nodiscard]] float clearPartOf(const m3World* world,
                                const CharacterShape& shape,
                                float radius,
                                m3Pos3 at,
                                m3Vec3 translation,
                                float shortBy,
                                m3BodyId carried,
                                bool& began) noexcept {
    // As much further as it stops short, or it would come to touch what is just
    // past its way, at full speed, and the step would pass that speed on.
    const float kSpare = shortBy / lengthOf(translation);
    const m3Vec3 kSweep = scaled(translation, 1 + kSpare);
    const auto kPart = [&](float fraction) {
        return std::clamp((fraction * (1 + kSpare)) - kSpare, 0.0F, 1.0F);
    };
    const CastResult kHit = cast(world, shape, at, kSweep, radius);
    if (!kHit.hit) {
        return 1;
    }
    if (!passes(world, kHit, carried)) {
        return kPart(kHit.fraction);
    }
    std::array<m3CastHit, kMet> hits{};
    const std::int32_t kCount = m3World_CastCapsuleAll(world,
                                                       at,
                                                       m3Vec3{0, -shape.halfHeight, 0},
                                                       m3Vec3{0, shape.halfHeight, 0},
                                                       radius,
                                                       kSweep,
                                                       shape.filter,
                                                       hits.data(),
                                                       kMet);
    const auto kEnd = hits.begin() + std::min(kCount, kMet);
    for (auto hit = hits.begin(); hit != kEnd; ++hit) {
        const CastResult kMetHere = castResult(true, *hit);
        began = began || (hit->normal.x == 0 && hit->normal.y == 0 && hit->normal.z == 0);
        if (!passes(world, kMetHere, carried)) {
            return kPart(hit->fraction);
        }
    }
    return 1;
}

/// The sweep of the thinner capsule from `at` along `translation`: the part
/// of it that is clear, from 0 to 1. What it begins inside is left to the
/// planes, which push out of it; all else stops it still, or a character
/// pressed into a wall would fall through the floor. One that begins inside
/// something is swept by its core too, which does not: pressed by one thing
/// into another it never comes out on the other's far side. The body it is
/// `carried` by has moved already and never stops it: a fast lift is above
/// its rider by then.
[[nodiscard]] float clearPart(
    const m3World* world, const CharacterShape& shape, m3Pos3 at, m3Vec3 translation, m3BodyId carried = {}) noexcept {
    if (!(lengthOf(translation) > 0)) {
        return 0;
    }
    bool began = false;
    const float kClear = clearPartOf(world, shape, thinnerOf(shape), at, translation, shortOf(shape), carried, began);
    if (!began) {
        return kClear;
    }
    // A skin more than what the library calls touching.
    return std::min(kClear,
                    clearPartOf(world, shape, shape.radius * kCore, at, translation, kCoreShort, carried, began));
}

/// How far up a move across by `x` and `z` goes on walkable ground that is no edge, out of
/// what it is in included, and no more than it takes to stay a skin above what it
/// only comes near.
[[nodiscard]] float riseOn(const m3MoverPlane& plane, float groundNormal, float x, float z) noexcept {
    if (plane.separation > kTouching || plane.normal.y < groundNormal || !(plane.normal.y > 0)) {
        return 0;
    }
    const float kApart = plane.separation < 0 ? plane.separation : std::max(0.0F, plane.separation - kSkin);
    return std::max(0.0F, -((x * plane.normal.x) + (z * plane.normal.z) + kApart) / plane.normal.y);
}

/// How high over the feet of a character at `at` each of `planes` ends, where it
/// is not a slope that goes on but the edge of something its round end touches:
/// what a ray down just past it meets is no higher. Asked only of those a move by
/// `wish` rises on.
using Tops = std::array<float, M3_MAX_MOVER_PLANES>;
[[nodiscard]] Tops topsOf(const m3World* world,
                          const CharacterShape& shape,
                          m3Pos3 at,
                          const Planes& planes,
                          std::int32_t count,
                          float groundNormal,
                          m3Vec3 wish) noexcept {
    Tops tops{};
    tops.fill(std::numeric_limits<float>::infinity());
    for (std::int32_t index = 0; index < count; ++index) {
        const auto slot = static_cast<std::size_t>(index);
        const m3MoverPlane& plane = planes[slot];
        // Level ground ends nowhere, and out of what it is in it goes all the way.
        if (plane.normal.y > kLevelGround || plane.separation < -kSkin ||
            !(riseOn(plane, groundNormal, wish.x, wish.z) > kSkin)) {
            continue;
        }
        const float kLevel = std::sqrt((plane.normal.x * plane.normal.x) + (plane.normal.z * plane.normal.z));
        const float kSteep = kLevel / plane.normal.y;
        const float kOut = shape.radius + plane.separation;
        const m3Pos3 kPoint{at.x - static_cast<double>(plane.normal.x * kOut),
                            at.y - static_cast<double>(shape.halfHeight + (plane.normal.y * kOut)),
                            at.z - static_cast<double>(plane.normal.z * kOut)};
        m3Pos3 ahead = kPoint;
        const float kAbove = (kSteep * kTouching) + kSkin;
        shift(ahead, m3Vec3{-plane.normal.x / kLevel * kTouching, kAbove, -plane.normal.z / kLevel * kTouching});
        const CastResult kBeyond = closestRay(world, ahead, m3Vec3{0, -(kAbove + kTouching), 0}, shape.filter);
        if (kBeyond.hit && kBeyond.normal.y > 0 &&
            kBeyond.point.y - kPoint.y < static_cast<double>(kSteep * kTouching / 2)) {
            tops[slot] = static_cast<float>(kPoint.y - at.y) + shape.halfHeight + shape.radius;
        }
    }
    return tops;
}

/// How far up a move across by `x` and `z` goes on the walkable ground among `planes`,
/// over edges no higher than their `tops`: nought on the level and downhill.
[[nodiscard]] float
riseOf(const Planes& planes, const Tops& tops, std::int32_t count, float groundNormal, float x, float z) noexcept {
    float rise = 0;
    for (std::int32_t index = 0; index < count; ++index) {
        const auto slot = static_cast<std::size_t>(index);
        rise = std::max(rise, std::min(riseOn(planes[slot], groundNormal, x, z), std::max(0.0F, tops[slot])));
    }
    return rise;
}

/// The part of a move by `wish` after which it is over the nearest edge among
/// `planes`, and goes on across.
[[nodiscard]] float
partToEdge(const Planes& planes, const Tops& tops, std::int32_t count, float groundNormal, m3Vec3 wish) noexcept {
    float part = 1;
    for (std::int32_t index = 0; index < count; ++index) {
        const auto slot = static_cast<std::size_t>(index);
        const float kRise = riseOn(planes[slot], groundNormal, wish.x, wish.z);
        if (tops[slot] > kSkin && tops[slot] < kRise) {
            part = std::min(part, tops[slot] / kRise);
        }
    }
    return part;
}

/// `translation` without what of it goes deeper into any of `planes` that is as
/// deep in the capsule as its core lies: a sweep ends short of what is before it
/// and not of what is beside it, so along a ceiling it would come nearer still.
/// What `goesAlong` with what it is `carried` by does not hold it.
[[nodiscard]] m3Vec3 keptOut(const m3World* world,
                             const Planes& planes,
                             std::int32_t count,
                             const CharacterShape& shape,
                             m3Pos3 at,
                             m3Vec3 translation,
                             m3BodyId carried = {}) noexcept {
    const auto kBars = [&](const m3MoverPlane& plane) {
        return plane.separation <= -shape.radius * (1 - kCore) + kCoreShort &&
               !goesAlong(world, plane.shapeId, at, carried);
    };
    // Twice, since what one takes off may lead into another.
    for (int pass = 0; pass < 2; ++pass) {
        for (std::int32_t index = 0; index < count; ++index) {
            const m3MoverPlane& plane = planes[static_cast<std::size_t>(index)];
            const float kInto = dot(translation, plane.normal);
            if (kInto < 0 && kBars(plane)) {
                translation = m3Vec3{translation.x - (plane.normal.x * kInto),
                                     translation.y - (plane.normal.y * kInto),
                                     translation.z - (plane.normal.z * kInto)};
            }
        }
    }
    // Two that still lead into each other, as a floor and a box that leans over it,
    // leave the way along the edge they meet at, and a third leaves none.
    const auto kLeads = [&](m3Vec3 way, const m3MoverPlane& plane) {
        return dot(way, plane.normal) < -kInward * lengthOf(way) && kBars(plane);
    };
    const auto kEnd = planes.begin() + count;
    const auto kInto = std::find_if(planes.begin(), kEnd, [&](const m3MoverPlane& plane) {
        return kLeads(translation, plane);
    });
    if (kInto == kEnd) {
        return translation;
    }
    for (auto other = planes.begin(); other != kEnd; ++other) {
        const m3Vec3 kEdge = m3Cross3(kInto->normal, other->normal);
        const float kLong = dot(kEdge, kEdge);
        if (!(kLong > kInward * kInward) || !kBars(*other)) {
            continue;
        }
        const m3Vec3 kWay = scaled(kEdge, dot(translation, kEdge) / kLong);
        if (std::none_of(planes.begin(), kEnd, [&](const m3MoverPlane& plane) {
                return kLeads(kWay, plane);
            })) {
            return kWay;
        }
    }
    return m3Vec3{0, 0, 0};
}

/// `left` as those of `planes` that `pressed` it and are too steep to stand on
/// would let it go if they stood upright: along them, and down.
[[nodiscard]] m3Vec3
alongWalls(const Planes& planes, std::int32_t count, std::uint32_t pressed, float groundNormal, m3Vec3 left) noexcept {
    for (std::int32_t index = 0; index < count; ++index) {
        const m3Vec3& normal = planes[static_cast<std::size_t>(index)].normal;
        const float kLevel = (normal.x * normal.x) + (normal.z * normal.z);
        const float kInto = (left.x * normal.x) + (left.z * normal.z);
        if ((pressed & (std::uint32_t{1} << static_cast<std::uint32_t>(index))) != 0 && normal.y < groundNormal &&
            kLevel > 0 && kInto < 0) {
            left.x -= normal.x * kInto / kLevel;
            left.z -= normal.z * kInto / kLevel;
        }
    }
    return left;
}

/// Whether two upright walls among `planes` leave less than half of its width
/// between them: one sunk in a floor of boxes where two of them meet, which no
/// plane holds up, or squeezed from both sides.
[[nodiscard]] bool pinched(const Planes& planes, std::int32_t count, float radius) noexcept {
    const auto kEnd = planes.begin() + count;
    const auto kStands = [](const m3MoverPlane& plane) {
        return std::abs(plane.normal.y) < kSlope;
    };
    return std::any_of(planes.begin(), kEnd, [&](const m3MoverPlane& one) {
        return kStands(one) && std::any_of(planes.begin(), kEnd, [&](const m3MoverPlane& other) {
                   return kStands(other) && dot(one.normal, other.normal) < -0.95F &&
                          one.separation + other.separation < -radius;
               });
    });
}

/// The move nearest to `left` that `planes` leave. Those that all but contradict
/// each other, as the sides of two boxes of a floor it is sunk in, meet far away,
/// maybe under that floor: a way out many times as long as the deepest of them lies
/// in it is none. It goes where it means to then, and no further down.
[[nodiscard]] m3MoverMove solve(const Planes& planes, std::int32_t count, m3Vec3 left) noexcept {
    // One that falls comes as near to a side as a sweep ends before it, or it would
    // be led straight at the side, stopped there by the sweep, and hang.
    Planes near = planes;
    for (std::int32_t index = 0; index < count && left.y < 0; ++index) {
        m3MoverPlane& plane = near[static_cast<std::size_t>(index)];
        if (plane.separation > 0) {
            plane.separation = std::max(0.0F, plane.separation - kSkin);
        }
    }
    m3MoverMove solved = m3SolveMover(left, near.data(), count);
    float deepest = 0;
    for (std::int32_t index = 0; index < count; ++index) {
        deepest = std::max(deepest, -planes[static_cast<std::size_t>(index)].separation);
    }
    const m3Vec3 kOut{solved.translation.x - left.x, solved.translation.y - left.y, solved.translation.z - left.z};
    if (lengthOf(kOut) > lengthOf(left) + (kFurthest * deepest) + kTouching) {
        solved.translation = m3Vec3{left.x, std::max(left.y, 0.0F), left.z};
    }
    return solved;
}

/// One stretch of a walk.
struct Stride {
    m3Vec3 translation{};
    /// How much of it is clear, and how much of the wish it is: up to an edge.
    float part = 0;
    float toEdge = 1;
    /// How far up the ground leads it, beside what was wished.
    float risen = 0;
    bool stopped = false;
};

/// The stretch by `left` on the ground among `planes`, out of what it is in.
[[nodiscard]] Stride strideOf(const m3World* world,
                              const CharacterShape& shape,
                              float groundNormal,
                              m3Pos3 at,
                              const Planes& planes,
                              std::int32_t count,
                              m3Vec3 left) noexcept {
    Stride stride;
    const Tops kTops = topsOf(world, shape, at, planes, count, groundNormal, left);
    stride.toEdge = partToEdge(planes, kTops, count, groundNormal, left);
    left = scaled(left, stride.toEdge);
    const float kRise = riseOf(planes, kTops, count, groundNormal, left.x, left.z);
    stride.risen = std::max(0.0F, kRise - left.y);
    left.y = std::max(left.y, kRise);
    const m3MoverMove kSolved = solve(planes, count, left);
    stride.stopped = kSolved.pressed != 0;
    stride.translation = kSolved.translation;
    // No higher than the ground is where it gets to: a wall on a slope stops the
    // walk, and does not turn it into a climb.
    stride.translation.y = std::min(
        stride.translation.y, riseOf(planes, kTops, count, groundNormal, stride.translation.x, stride.translation.z));
    stride.translation = keptOut(world, planes, count, shape, at, stride.translation);
    stride.part = clearPart(world, shape, at, stride.translation);
    return stride;
}

/// The same where there may be no room to come out of the ground or the ceiling it
/// is in, as on a lift under a ceiling: then it goes along as deep as it is.
[[nodiscard]] Stride walkOn(const m3World* world,
                            const CharacterShape& shape,
                            float groundNormal,
                            m3Pos3 at,
                            const Planes& planes,
                            std::int32_t count,
                            m3Vec3 left) noexcept {
    const Stride kOut = strideOf(world, shape, groundNormal, at, planes, count, left);
    if (kOut.part == 1 && !kOut.stopped) {
        return kOut;
    }
    Planes level = planes;
    float up = 0;
    float down = 0;
    for (std::int32_t index = 0; index < count; ++index) {
        m3MoverPlane& plane = level[static_cast<std::size_t>(index)];
        if (std::abs(plane.normal.y) >= std::max(groundNormal, kUpright) && plane.separation < 0) {
            float& way = plane.normal.y > 0 ? up : down;
            way = std::max(way, plane.separation / -std::abs(plane.normal.y));
            plane.separation = 0;
        }
    }
    const bool kHeld = (up > kSkin && clearPart(world, shape, at, m3Vec3{0, up, 0}) < 1) ||
                       (down > kSkin && clearPart(world, shape, at, m3Vec3{0, -down, 0}) < 1);
    if (!kHeld) {
        return kOut;
    }
    const Stride kAlong = strideOf(world, shape, groundNormal, at, level, count, left);
    const auto kFar = [](const Stride& stride) {
        const m3Vec3& by = stride.translation;
        return std::sqrt((by.x * by.x) + (by.z * by.z)) * stride.part;
    };
    return kFar(kAlong) > kFar(kOut) ? kAlong : kOut;
}

/// Trace and slide from `at` along `wish`: moves `at`, and says how far. A
/// surface too steep to stand on is a wall: sliding along it never turns a
/// wish that does not rise into one that does, or a character would walk
/// up a cliff. One that `walks` keeps its speed across on ground, up a slope
/// as on the level. One that falls goes on across where ground stops it, along
/// that ground: its fall never carries it down a slope it can stand on.
[[nodiscard]] m3Vec3 slide(const m3World* world,
                           const CharacterShape& shape,
                           float groundNormal,
                           m3Pos3& at,
                           m3Vec3 wish,
                           bool walks = false) noexcept {
    Planes planes{};
    m3Vec3 moved{0, 0, 0};
    // How far up the ground has led it.
    float risen = 0;
    for (int pass = 0; pass < kPasses; ++pass) {
        const std::int32_t kCount = collide(world, shape, at, planes);
        m3Vec3 left{wish.x - moved.x, wish.y + risen - moved.y, wish.z - moved.z};
        if (!walks && left.y < 0) {
            const auto kPlane = std::find_if(planes.begin(), planes.begin() + kCount, [&](const m3MoverPlane& plane) {
                return plane.separation <= kSkin && plane.normal.y >= groundNormal && dot(left, plane.normal) < 0;
            });
            if (kPlane != planes.begin() + kCount) {
                left.y = -((left.x * kPlane->normal.x) + (left.z * kPlane->normal.z)) / kPlane->normal.y;
            }
        }
        if (left.y < 0 && pinched(planes, kCount, shape.radius)) {
            left.y = 0;
        }
        if (walks) {
            const Stride kStride = walkOn(world, shape, groundNormal, at, planes, kCount, left);
            const m3Vec3 kStep = scaled(kStride.translation, kStride.part);
            risen += kStride.risen;
            shift(at, kStep);
            moved.x += kStep.x;
            moved.y += kStep.y;
            moved.z += kStep.z;
            if ((kStride.part == 1 && kStride.toEdge == 1 && !kStride.stopped) || lengthOf(kStep) < kStill) {
                break;
            }
            continue;
        }
        m3MoverMove solved = solve(planes, kCount, left);
        // Nor does a side too steep to stand on hold it up as it presses against it,
        // but for one that the ground itself leads up.
        if (wish.y <= 0 && solved.translation.y > -kStill) {
            const auto kPresses = [&](bool ground) {
                return std::any_of(planes.begin(), planes.begin() + kCount, [&](const m3MoverPlane& plane) {
                    const auto kIndex = static_cast<std::uint32_t>(&plane - planes.data());
                    return (solved.pressed & (std::uint32_t{1} << kIndex)) != 0 &&
                           (plane.normal.y >= groundNormal) == ground;
                });
            };
            if (kPresses(false) && !kPresses(true)) {
                left = alongWalls(planes, kCount, solved.pressed, groundNormal, left);
                left.y = std::min(left.y, 0.0F);
                solved = solve(planes, kCount, left);
                solved.translation.y = std::min(solved.translation.y, 0.0F);
            }
        }
        solved.translation = keptOut(world, planes, kCount, shape, at, solved.translation);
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

/// How far `way` leads over the ground toward a side with that `normal`.
[[nodiscard]] float towardSide(m3Vec3 way, m3Vec3 normal) noexcept {
    const float kAcross = std::sqrt((normal.x * normal.x) + (normal.z * normal.z));
    return kAcross > 0 ? -((way.x * normal.x) + (way.z * normal.z)) / kAcross : 0;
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

/// How far over the surface that `tread` lies in a character at `at` is.
[[nodiscard]] double overTread(const CharacterShape& shape, m3Pos3 at, const CastResult& tread) noexcept {
    return ((at.x - tread.point.x) * static_cast<double>(tread.normal.x)) +
           ((at.y - static_cast<double>(shape.halfHeight) - tread.point.y) * static_cast<double>(tread.normal.y)) +
           ((at.z - tread.point.z) * static_cast<double>(tread.normal.z)) - static_cast<double>(shape.radius);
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
    if (!(progressOf(kAhead, kToward) > std::max(progress, 0.0F) + kStill)) {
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
    // Higher than its feet were, or it is no step: a ray that begins inside a
    // crate meets the floor under it.
    if (!tread.hit ||
        !(tread.point.y > from.y - static_cast<double>(shape.halfHeight + shape.radius) + static_cast<double>(kSkin))) {
        return false;
    }
    // On the tread or its edge, it is nowhere over it: held up over a slope by a wall
    // that leans back, it climbed nothing.
    if (overTread(shape, at, tread) > static_cast<double>(kTouching)) {
        return false;
    }
    landed = at;
    return true;
}

/// What a character at `at` stands on, or slides along: of the planes it
/// touches, the most upward, and how far it is from it.
[[nodiscard]] CharacterMove classify(const m3World* world,
                                     const CharacterShape& shape,
                                     const Character3D& character,
                                     m3Pos3 at,
                                     Planes& planes,
                                     std::int32_t& count,
                                     float& apart) noexcept {
    count = collide(world, shape, at, planes);
    CharacterMove found;
    apart = 0;
    for (std::int32_t index = 0; index < count; ++index) {
        const m3MoverPlane& plane = planes[static_cast<std::size_t>(index)];
        if (plane.separation <= kTouching && plane.normal.y > kSlope &&
            (found.ground == physics::Ground::Airborne || plane.normal.y > found.normal.y)) {
            found.normal = plane.normal;
            found.groundShape = plane.shapeId;
            apart = plane.separation;
            found.ground =
                plane.normal.y >= character.groundNormal ? physics::Ground::Grounded : physics::Ground::Sliding;
        }
    }
    return found;
}

/// The step under a character at `at` whose capsule rests on its `edge` with its
/// middle past it: walkable ground within its snap under its middle, and the
/// edge that of ground to walk on too, not the face of something steep.
[[nodiscard]] CastResult stepUnder(const m3World* world,
                                   const CharacterShape& shape,
                                   const Character3D& character,
                                   m3Pos3 at,
                                   const CastResult& edge) noexcept {
    CastResult under =
        closestRay(world, at, m3Vec3{0, -(shape.halfHeight + shape.radius + character.snap), 0}, shape.filter);
    const float kAcross = std::sqrt((edge.normal.x * edge.normal.x) + (edge.normal.z * edge.normal.z));
    if (!under.hit || under.normal.y < character.groundNormal || !(edge.normal.y > kSlope) || !(kAcross > 0)) {
        under.hit = false;
        return under;
    }
    // From the middle of its lower cap to the edge, a little above it and behind.
    const float kOut = thinnerOf(shape) + (kTouching / kAcross);
    m3Pos3 behind = at;
    shift(behind,
          m3Vec3{-edge.normal.x * kOut,
                 (2 * kSkin) - shape.halfHeight - (edge.normal.y * thinnerOf(shape)),
                 -edge.normal.z * kOut});
    const CastResult kTop = closestRay(world, behind, m3Vec3{0, -kTouching, 0}, shape.filter);
    under.hit = kTop.hit && kTop.normal.y >= character.groundNormal;
    return under;
}

/// Whether a character at `at` that touches nothing walkable is held there all
/// the same, by two slopes that face each other or a gap it does not fit
/// through: it finds no way down.
[[nodiscard]] bool
held(const m3World* world, const CharacterShape& shape, const Character3D& character, m3Pos3 at) noexcept {
    return lengthOf(slide(world, shape, character.groundNormal, at, m3Vec3{0, -kFall, 0})) < kSkin;
}

/// What of `planes` is deepest in a character that has no room, deeper than a
/// skin: of what moves, or else of what stands.
void press(const m3World* world, const Planes& planes, std::int32_t count, CharacterMove& move) noexcept {
    bool moves = false;
    for (std::int32_t index = 0; index < count; ++index) {
        const m3MoverPlane& plane = planes[static_cast<std::size_t>(index)];
        const bool kMoves = m3Body_GetType(world, m3Shape_GetBody(world, plane.shapeId)) != m3_staticBody;
        if (plane.separation < -kSkin && (kMoves != moves ? kMoves : -plane.separation > move.pressed)) {
            moves = kMoves;
            move.presses = plane.shapeId;
            move.pressed = -plane.separation;
        }
    }
}

/// The dynamic bodies among `planes` that stopped the move `shortBy` of its
/// `wish` and that the character may push, each once, by the plane it was
/// stopped short against the most.
void push(const m3World* world,
          const CharacterShape& shape,
          const Character3D& character,
          m3Pos3 at,
          m3Vec3 wish,
          m3Vec3 shortBy,
          m3Vec3 goes,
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
        // center; on an upright face as near the body's own center as the
        // character reaches, so what stands on the ground slides and does not
        // tip over.
        const float kOut = shape.radius + std::max(0.0F, plane.separation);
        m3Pos3 point{at.x - static_cast<double>(plane.normal.x * kOut),
                     at.y - static_cast<double>(plane.normal.y * kOut),
                     at.z - static_cast<double>(plane.normal.z * kOut)};
        if (std::abs(plane.normal.y) < kSlope) {
            const auto kReach = static_cast<double>(shape.halfHeight + shape.radius);
            point.y = std::clamp(m3Body_GetWorldCenterOfMass(world, kBody).y, at.y - kReach, at.y + kReach);
        }
        std::int32_t slot = 0;
        while (slot < move.pushCount &&
               !(move.pushes[static_cast<std::size_t>(slot)].body.index1 == kBody.index1 &&
                 move.pushes[static_cast<std::size_t>(slot)].body.generation == kBody.generation)) {
            ++slot;
        }
        if (slot < move.pushCount && !(kInto > stopped[static_cast<std::size_t>(slot)])) {
            continue;
        }
        // A body no heavier than the character takes the speed it lacks to go as
        // fast as the character means to on what carries it; a heavier one, as
        // much less as it is heavier, and neither more than its force gives in a
        // tick.
        const float kSpeed = dot(m3Body_GetWorldPointVelocity(world, kBody, point), plane.normal) -
                             dot(goes, plane.normal) - (dot(wish, plane.normal) / seconds);
        if (!(kSpeed > 0)) {
            continue;
        }
        const float kForce = character.pushForce > 0 ? character.pushForce : kPush;
        const float kImpulse = std::min(std::min(character.mass, kWeight) * kSpeed, kForce * seconds);
        if (slot == move.pushCount) {
            ++move.pushCount;
        }
        stopped[static_cast<std::size_t>(slot)] = kInto;
        move.pushes[static_cast<std::size_t>(slot)] =
            CharacterPush{.body = kBody, .impulse = scaled(plane.normal, -kImpulse), .point = point};
    }
}

} // namespace

CharacterMove moveCharacter(const m3World* world,
                            const CharacterShape& shape,
                            m3Pos3 from,
                            m3Vec3 wish,
                            const Character3D& character,
                            bool wasGrounded,
                            m3Vec3 goes,
                            float seconds) noexcept {
    m3Pos3 at = from;
    const float kAcross = std::sqrt((wish.x * wish.x) + (wish.z * wish.z));
    const bool kWalks = wasGrounded && wish.y <= 0 && kAcross > kStill;
    m3Vec3 moved = slide(world, shape, character.groundNormal, at, wish, kWalks);
    // What it presses against holds nobody up.
    if (!kWalks && wish.y < 0 && kAcross > 0 && lengthOf(moved) < kStill) {
        at = from;
        moved = slide(world, shape, character.groundNormal, at, m3Vec3{0, wish.y, 0});
    }

    // Grounded, not rising, and stopped short across: a step it may climb.
    bool climbed = false;
    CastResult tread{};
    const bool kMayClimb = kWalks && character.stepHeight > 0;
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
    float apart = 0;
    CharacterMove on = classify(world, shape, character, at, planes, count, apart);
    // Neither higher nor further over it, it only hangs at the step's side.
    if (climbed && on.ground == physics::Ground::Sliding && moved.y < kStill && towardSide(moved, on.normal) < kStill) {
        climbed = false;
    }
    // Up a step it may rest on the step's edge, whose slanted normal is no
    // ground: what it stands on is the tread the climb found, or on its way
    // over the edge since, the tread still before it.
    if (!climbed) {
        tread = {};
    }
    if (!climbed && kMayClimb && moved.y > -kStill && on.ground == physics::Ground::Sliding &&
        (on.normal.x * wish.x) + (on.normal.z * wish.z) < 0) {
        const m3Vec3 kToward{wish.x / kAcross, 0, wish.z / kAcross};
        if (towardSide(moved, on.normal) >= kStill) {
            tread = treadAt(world, shape, character, at, kToward, at);
        }
    }
    if (tread.hit && on.ground != physics::Ground::Grounded) {
        on.ground = physics::Ground::Grounded;
        on.normal = tread.normal;
        on.groundShape = tread.shapeId;
    }

    // Walked off ground it stood on, and not rising: down to ground within
    // the snap below, if there is any, or onto the edge of a step it goes down.
    if (on.ground != physics::Ground::Grounded && wasGrounded && character.snap > 0 && wish.y <= 0) {
        const float kReach = character.snap + kSkin;
        const CastResult kHit = cast(world, shape, at, m3Vec3{0, -kReach, 0});
        const float kDrop = std::max(0.0F, (kHit.fraction * kReach) - kSkin);
        m3Pos3 down = at;
        shift(down, m3Vec3{0, -kDrop, 0});
        const bool kGround = kHit.hit && kHit.normal.y >= character.groundNormal;
        // Not one whose side it presses against and gets no further.
        const bool kPresses = towardSide(wish, kHit.normal) > 0 && towardSide(moved, kHit.normal) < kStill;
        const CastResult kStep =
            kHit.hit && !kGround && !kPresses ? stepUnder(world, shape, character, down, kHit) : CastResult{};
        if (kGround || kStep.hit) {
            on = classify(world, shape, character, down, planes, count, apart);
            // A sweep ends as far inside what it meets as the library lets
            // shapes overlap: back up to a skin above it.
            const float kBack = on.ground == physics::Ground::Airborne
                                    ? 0.0F
                                    : std::clamp((kSkin - apart) / std::max(on.normal.y, kUpright), 0.0F, kDrop);
            at = down;
            shift(at, m3Vec3{0, kBack, 0});
            moved.y -= kDrop - kBack;
            apart = std::max(apart, kSkin);
        }
        if (kStep.hit && on.ground != physics::Ground::Grounded) {
            on.ground = physics::Ground::Grounded;
            on.normal = kStep.normal;
            on.groundShape = kStep.shapeId;
            tread = kStep;
        }
    }
    // Come to ground near enough to count as on it: the rest of the way too.
    if (on.ground == physics::Ground::Grounded && !tread.hit && wish.y <= 0 && apart > kSkin + kStill) {
        const CastResult kHit = cast(world, shape, at, m3Vec3{0, -kSettle, 0});
        if (kHit.hit && kHit.normal.y > 0) {
            const float kDrop =
                std::min(std::max(0.0F, (kHit.fraction * kSettle) - kSkin), (apart - kSkin) / on.normal.y);
            shift(at, m3Vec3{0, -kDrop, 0});
            moved.y -= kDrop;
        }
    }
    // Between two walls it touches nothing that faces up, but gets no further down.
    const bool kStopped = on.ground == physics::Ground::Airborne && count > 0 && moved.y > wish.y / 2;
    // Or a fall of this tick alone goes nowhere.
    const bool kStuck = wish.y < -kStill && lengthOf(moved) < std::min(kStill, -wish.y * kHeldUp);
    if ((on.ground == physics::Ground::Sliding || kStopped) && wish.y <= 0 &&
        (kStuck || held(world, shape, character, at))) {
        on.ground = physics::Ground::Grounded;
        on.normal = kStopped ? m3Vec3{0, 1, 0} : on.normal;
    }
    if (on.ground != physics::Ground::Grounded) {
        on.groundShape = {};
    }
    on.translation = moved;
    // What pushes it out of something on its way is no speed of its own either.
    on.lift = on.ground == physics::Ground::Grounded ? kLift : std::max(kLift, moved.y - std::max(wish.y, 0.0F));
    on.climbed = climbed;
    press(world, planes, count, on);
    if (!climbed) {
        push(world,
             shape,
             character,
             at,
             wish,
             m3Vec3{wish.x - moved.x, wish.y - moved.y, wish.z - moved.z},
             goes,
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
    Planes planes{};
    const std::int32_t kCount = collide(world, shape, from, planes);
    const m3Vec3 kFree = keptOut(world, planes, kCount, shape, from, translation, carried);
    return scaled(kFree, clearPart(world, shape, from, kFree, carried));
}

m3Vec3
driftCharacter(const m3World* world, const CharacterShape& shape, m3Pos3 from, m3Vec3& speed, float seconds) noexcept {
    // What it touches or is in already stops no sweep: it goes no further into it.
    Planes planes{};
    const std::int32_t kAround = collide(world, shape, from, planes);
    for (std::int32_t index = 0; index < kAround; ++index) {
        const m3MoverPlane& kPlane = planes[static_cast<std::size_t>(index)];
        const m3Vec3 kNormal = kPlane.normal;
        const m3Vec3 kIts = m3Body_GetWorldPointVelocity(world, m3Shape_GetBody(world, kPlane.shapeId), from);
        const float kToward = -(dot(speed, kNormal));
        const float kCloses = kToward + dot(kIts, kNormal);
        if (kPlane.separation < kSkin && kToward > 0 && kCloses > 0) {
            speed = m3Vec3{
                speed.x + (kNormal.x * kCloses), speed.y + (kNormal.y * kCloses), speed.z + (kNormal.z * kCloses)};
        }
    }
    m3Vec3 moved{0, 0, 0};
    float left = seconds;
    for (int pass = 0; pass < kDrifts; ++pass) {
        const m3Vec3 kBy = scaled(speed, left);
        const float kLength = lengthOf(kBy);
        if (!(kLength > kStill)) {
            break;
        }
        const float kSpare = shortOf(shape) / kLength;
        const m3Vec3 kSweep = scaled(kBy, 1 + kSpare);
        std::array<m3CastHit, kMet> hits{};
        const std::int32_t kCount = m3World_CastCapsuleAll(world,
                                                           from,
                                                           m3Vec3{0, -shape.halfHeight, 0},
                                                           m3Vec3{0, shape.halfHeight, 0},
                                                           thinnerOf(shape),
                                                           kSweep,
                                                           shape.filter,
                                                           hits.data(),
                                                           kMet);
        // Each stands where the last step left it and goes on from there, so
        // the way to it is as much longer as it goes the same way.
        float part = 1;
        m3Vec3 stops{0, 0, 0};
        for (std::int32_t index = 0; index < std::min(kCount, kMet); ++index) {
            const m3CastHit& kHit = hits[static_cast<std::size_t>(index)];
            const m3Vec3 kIts = m3Body_GetWorldPointVelocity(world, m3Shape_GetBody(world, kHit.shapeId), kHit.point);
            const float kToward = -dot(speed, kHit.normal);
            const float kCloses = kToward + dot(kIts, kHit.normal);
            if (!(kToward > 0) || !(kCloses > 0)) {
                continue;
            }
            const float kPart = std::max(0.0F, (kHit.fraction * (1 + kSpare)) - kSpare) * (kToward / kCloses);
            if (kPart < part) {
                part = kPart;
                stops = scaled(kHit.normal, kCloses);
            }
        }
        const m3Vec3 kStep = scaled(kBy, part);
        shift(from, kStep);
        moved = m3Vec3{moved.x + kStep.x, moved.y + kStep.y, moved.z + kStep.z};
        speed = m3Vec3{speed.x + stops.x, speed.y + stops.y, speed.z + stops.z};
        left *= 1 - part;
    }
    return moved;
}

} // namespace rawframe::physics3d
