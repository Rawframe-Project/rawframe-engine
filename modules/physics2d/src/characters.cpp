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

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

namespace rawframe::physics2d {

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
/// Maul2D's linear slop.
constexpr float kSkin = 0.005F;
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
/// How far before what it meets a sweep of Maul2D ends.
constexpr float kSlop = 0.0025F;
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

using Planes = std::array<m2MoverPlane, M2_MAX_MOVER_PLANES>;

[[nodiscard]] float lengthOf(m2Vec2 vector) noexcept {
    return std::sqrt((vector.x * vector.x) + (vector.y * vector.y));
}

void shift(m2Transform& at, m2Vec2 by) noexcept {
    at.p.x += static_cast<double>(by.x);
    at.p.y += static_cast<double>(by.y);
}

[[nodiscard]] m2Capsule capsuleOf(const CharacterShape& shape, float radius) noexcept {
    return m2Capsule{.point1 = {0, -shape.halfHeight}, .point2 = {0, shape.halfHeight}, .radius = radius};
}

/// The thinner capsule the sweeps are made with.
[[nodiscard]] m2Capsule thinnerOf(const CharacterShape& shape) noexcept {
    return capsuleOf(shape, std::max(shape.radius - kSkin, shape.radius / 2));
}

/// How far short of what stops it that capsule ends, so that the whole one stays
/// a skin from it: touched, the step would pass the character's speed on to it.
[[nodiscard]] float shortOf(const CharacterShape& shape) noexcept {
    return kSkin - kSlop + shape.radius - thinnerOf(shape).radius;
}

/// `plane` as it is told, or from the side the character is on. What came past
/// the middle of its head, as a lift that comes down on it, is told as something
/// under it whose far side is the nearer one, and would lift it out on top.
[[nodiscard]] m2MoverPlane
righted(const m2World* world, const CharacterShape& shape, m2Transform at, m2MoverPlane plane) noexcept {
    if (plane.separation > -shape.radius || std::abs(plane.normal.y) < kUpright) {
        return plane;
    }
    // Against the way out it is told to take, from its own middle.
    const float kEnd = plane.normal.y > 0 ? shape.halfHeight : -shape.halfHeight;
    const float kReach = plane.normal.y > 0 ? shape.radius : -shape.radius;
    m2CastHit hit{};
    if (!m2World_CastRayClosest(world, at.p, m2Vec2{0, kEnd + kReach}, shape.filter, &hit) ||
        hit.shapeId.index1 != plane.shapeId.index1 || !(hit.normal.y * plane.normal.y < 0)) {
        return plane;
    }
    const m2Vec2 kFrom{static_cast<float>(at.p.x - hit.point.x), static_cast<float>(at.p.y - hit.point.y) + kEnd};
    plane.normal = hit.normal;
    plane.separation = (kFrom.x * hit.normal.x) + (kFrom.y * hit.normal.y) - shape.radius;
    plane.point = hit.point;
    return plane;
}

/// The planes around the capsule at `at` that its filter sees, in Maul2D's
/// order; at most M2_MAX_MOVER_PLANES.
std::int32_t collide(const m2World* world, const CharacterShape& shape, m2Transform at, Planes& planes) noexcept {
    const m2Capsule kShape = capsuleOf(shape, shape.radius);
    const std::int32_t kCount =
        std::min(m2World_CollideMover(world, &kShape, at, shape.filter, planes.data(), M2_MAX_MOVER_PLANES),
                 std::int32_t{M2_MAX_MOVER_PLANES});
    std::for_each(planes.begin(), planes.begin() + kCount, [&](m2MoverPlane& plane) {
        plane = righted(world, shape, at, plane);
    });
    return kCount;
}

/// The closest hit of the thinner capsule at `at` swept along
/// `translation`, if any.
[[nodiscard]] bool
cast(const m2World* world, const CharacterShape& shape, m2Transform at, m2Vec2 translation, m2CastHit& hit) noexcept {
    const m2Capsule kThinner = thinnerOf(shape);
    return m2World_CastCapsuleClosest(world, &kThinner, at, translation, shape.filter, &hit);
}

/// Whether `shape` is of the body a character is `carried` by, if any, or of one
/// that goes along with that body at `point`.
[[nodiscard]] bool goesAlong(const m2World* world, m2ShapeId shape, m2Pos2 point, m2BodyId carried) noexcept {
    if (carried.index1 == 0) {
        return false;
    }
    const m2BodyId kOf = m2Shape_GetBody(world, shape);
    if (kOf.index1 == carried.index1 && kOf.generation == carried.generation) {
        return true;
    }
    if (m2Body_GetType(world, kOf) == m2_staticBody) {
        return false;
    }
    const m2Vec2 kIts = m2Body_GetWorldPointVelocity(world, kOf, point);
    const m2Vec2 kOurs = m2Body_GetWorldPointVelocity(world, carried, point);
    return lengthOf(m2Vec2{kIts.x - kOurs.x, kIts.y - kOurs.y}) < kTogether;
}

/// Whether a sweep goes on past what it met: something it began inside, or what
/// `goesAlong`.
[[nodiscard]] bool passes(const m2World* world, const m2CastHit& met, m2BodyId carried) noexcept {
    return (met.normal.x == 0 && met.normal.y == 0) || goesAlong(world, met.shapeId, met.point, carried);
}

/// The part of the sweep of `capsule` from `at` along `translation` that is
/// clear, from 0 to 1, but for what it `passes`, ending `shortBy` short of what stops it;
/// and whether it `began` inside something.
[[nodiscard]] float clearPartOf(const m2World* world,
                                const m2Capsule& capsule,
                                m2QueryFilter filter,
                                m2Transform at,
                                m2Vec2 translation,
                                float shortBy,
                                m2BodyId carried,
                                bool& began) noexcept {
    // As much further as it stops short, or it would come to touch what is just
    // past its way, at full speed, and the step would pass that speed on.
    const float kSpare = shortBy / lengthOf(translation);
    const m2Vec2 kSweep = m2Vec2{translation.x * (1 + kSpare), translation.y * (1 + kSpare)};
    const auto kPart = [&](float fraction) {
        return std::clamp((fraction * (1 + kSpare)) - kSpare, 0.0F, 1.0F);
    };
    m2CastHit closest{};
    if (!m2World_CastCapsuleClosest(world, &capsule, at, kSweep, filter, &closest)) {
        return 1;
    }
    if (!passes(world, closest, carried)) {
        return kPart(closest.fraction);
    }
    std::array<m2CastHit, kMet> hits{};
    const std::int32_t kCount = m2World_CastCapsuleAll(world, &capsule, at, kSweep, filter, hits.data(), kMet);
    const auto kEnd = hits.begin() + std::min(kCount, kMet);
    for (auto hit = hits.begin(); hit != kEnd; ++hit) {
        began = began || (hit->normal.x == 0 && hit->normal.y == 0);
        if (!passes(world, *hit, carried)) {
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
[[nodiscard]] float clearPart(const m2World* world,
                              const CharacterShape& shape,
                              m2Transform at,
                              m2Vec2 translation,
                              m2BodyId carried = {}) noexcept {
    if (!(lengthOf(translation) > 0)) {
        return 0;
    }
    bool began = false;
    const float kClear =
        clearPartOf(world, thinnerOf(shape), shape.filter, at, translation, shortOf(shape), carried, began);
    if (!began) {
        return kClear;
    }
    // A skin more than what the library calls touching.
    return std::min(
        kClear,
        clearPartOf(
            world, capsuleOf(shape, shape.radius * kCore), shape.filter, at, translation, kCoreShort, carried, began));
}

/// How far up a move across by `x` goes on walkable ground that is no edge, out of
/// what it is in included, and no more than it takes to stay a skin above what it
/// only comes near.
[[nodiscard]] float riseOn(const m2MoverPlane& plane, float groundNormal, float x) noexcept {
    if (plane.separation > kTouching || plane.normal.y < groundNormal || !(plane.normal.y > 0)) {
        return 0;
    }
    const float kApart = plane.separation < 0 ? plane.separation : std::max(0.0F, plane.separation - kSkin);
    return std::max(0.0F, -((x * plane.normal.x) + kApart) / plane.normal.y);
}

/// How high over the feet of a character at `at` each of `planes` ends, where it
/// is not a slope that goes on but the edge of something its round end touches:
/// what a ray down just past it meets is no higher. Asked only of those a move by
/// `wish` rises on.
using Tops = std::array<float, M2_MAX_MOVER_PLANES>;
[[nodiscard]] Tops topsOf(const m2World* world,
                          const CharacterShape& shape,
                          m2Transform at,
                          const Planes& planes,
                          std::int32_t count,
                          float groundNormal,
                          m2Vec2 wish) noexcept {
    Tops tops{};
    tops.fill(std::numeric_limits<float>::infinity());
    for (std::int32_t index = 0; index < count; ++index) {
        const auto slot = static_cast<std::size_t>(index);
        const m2MoverPlane& plane = planes[slot];
        // Level ground ends nowhere, and out of what it is in it goes all the way.
        if (plane.normal.y > kLevelGround || plane.separation < -kSkin ||
            !(riseOn(plane, groundNormal, wish.x) > kSkin)) {
            continue;
        }
        const float kSteep = std::abs(plane.normal.x) / plane.normal.y;
        const float kOut = shape.radius + plane.separation;
        const m2Pos2 kPoint{at.p.x - static_cast<double>(plane.normal.x * kOut),
                            at.p.y - static_cast<double>(shape.halfHeight + (plane.normal.y * kOut))};
        const float kAbove = (kSteep * kTouching) + kSkin;
        const m2Pos2 kAhead{kPoint.x + static_cast<double>(plane.normal.x > 0 ? -kTouching : kTouching),
                            kPoint.y + static_cast<double>(kAbove)};
        m2CastHit beyond{};
        if (m2World_CastRayClosest(world, kAhead, m2Vec2{0, -(kAbove + kTouching)}, shape.filter, &beyond) &&
            beyond.normal.y > 0 && beyond.point.y - kPoint.y < static_cast<double>(kSteep * kTouching / 2)) {
            tops[slot] = static_cast<float>(kPoint.y - at.p.y) + shape.halfHeight + shape.radius;
        }
    }
    return tops;
}

/// How far up a move across by `x` goes on the walkable ground among `planes`,
/// over edges no higher than their `tops`: nought on the level and downhill.
[[nodiscard]] float
riseOf(const Planes& planes, const Tops& tops, std::int32_t count, float groundNormal, float x) noexcept {
    float rise = 0;
    for (std::int32_t index = 0; index < count; ++index) {
        const auto slot = static_cast<std::size_t>(index);
        rise = std::max(rise, std::min(riseOn(planes[slot], groundNormal, x), std::max(0.0F, tops[slot])));
    }
    return rise;
}

/// The part of a move by `wish` after which it is over the nearest edge among
/// `planes`, and goes on across.
[[nodiscard]] float
partToEdge(const Planes& planes, const Tops& tops, std::int32_t count, float groundNormal, m2Vec2 wish) noexcept {
    float part = 1;
    for (std::int32_t index = 0; index < count; ++index) {
        const auto slot = static_cast<std::size_t>(index);
        const float kRise = riseOn(planes[slot], groundNormal, wish.x);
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
[[nodiscard]] m2Vec2 keptOut(const m2World* world,
                             const Planes& planes,
                             std::int32_t count,
                             const CharacterShape& shape,
                             m2Vec2 translation,
                             m2BodyId carried = {}) noexcept {
    const auto kBars = [&](const m2MoverPlane& plane) {
        return plane.separation <= -shape.radius * (1 - kCore) + kCoreShort &&
               !goesAlong(world, plane.shapeId, plane.point, carried);
    };
    // Twice, since what one takes off may lead into another.
    for (int pass = 0; pass < 2; ++pass) {
        for (std::int32_t index = 0; index < count; ++index) {
            const m2MoverPlane& plane = planes[static_cast<std::size_t>(index)];
            const float kInto = (translation.x * plane.normal.x) + (translation.y * plane.normal.y);
            if (kInto < 0 && kBars(plane)) {
                translation =
                    m2Vec2{translation.x - (plane.normal.x * kInto), translation.y - (plane.normal.y * kInto)};
            }
        }
    }
    // Two that still lead into each other, as a floor and a box that leans over it,
    // leave no way between them.
    const bool kLeads = std::any_of(planes.begin(), planes.begin() + count, [&](const m2MoverPlane& plane) {
        return (translation.x * plane.normal.x) + (translation.y * plane.normal.y) < -kInward * lengthOf(translation) &&
               kBars(plane);
    });
    return kLeads ? m2Vec2{0, 0} : translation;
}

/// `left` as those of `planes` that `pressed` it and are too steep to stand on
/// would let it go if they stood upright: down.
[[nodiscard]] m2Vec2
alongWalls(const Planes& planes, std::int32_t count, std::uint32_t pressed, float groundNormal, m2Vec2 left) noexcept {
    for (std::int32_t index = 0; index < count; ++index) {
        const m2Vec2& normal = planes[static_cast<std::size_t>(index)].normal;
        if ((pressed & (std::uint32_t{1} << static_cast<std::uint32_t>(index))) != 0 && normal.y < groundNormal &&
            left.x * normal.x < 0) {
            left.x = 0;
        }
    }
    return left;
}

/// Whether two upright walls among `planes` leave less than half of its width
/// between them: one sunk in a floor of boxes where two of them meet, which no
/// plane holds up, or squeezed from both sides.
[[nodiscard]] bool pinched(const Planes& planes, std::int32_t count, float radius) noexcept {
    const auto kEnd = planes.begin() + count;
    const auto kStands = [](const m2MoverPlane& plane) {
        return std::abs(plane.normal.y) < kSlope;
    };
    return std::any_of(planes.begin(), kEnd, [&](const m2MoverPlane& one) {
        return kStands(one) && std::any_of(planes.begin(), kEnd, [&](const m2MoverPlane& other) {
                   return kStands(other) &&
                          (one.normal.x * other.normal.x) + (one.normal.y * other.normal.y) < -0.95F &&
                          one.separation + other.separation < -radius;
               });
    });
}

/// The move nearest to `left` that `planes` leave. Those that all but contradict
/// each other, as the sides of two boxes of a floor it is sunk in, meet far away,
/// maybe under that floor: a way out many times as long as the deepest of them lies
/// in it is none. It goes where it means to then, and no further down.
///
/// Not where a body that moves is that deep in it: so far Maul2D's way out of
/// one goes nowhere near, but a wall pushes what is before it by it.
[[nodiscard]] m2MoverMove solve(const m2World* world, const Planes& planes, std::int32_t count, m2Vec2 left) noexcept {
    // One that falls comes as near to a side as a sweep ends before it, or it would
    // be led straight at the side, stopped there by the sweep, and hang.
    Planes near = planes;
    for (std::int32_t index = 0; index < count && left.y < 0; ++index) {
        m2MoverPlane& plane = near[static_cast<std::size_t>(index)];
        if (plane.separation > 0) {
            plane.separation = std::max(0.0F, plane.separation - kSkin);
        }
    }
    m2MoverMove solved = m2SolveMover(left, near.data(), count);
    float deepest = 0;
    bool moves = false;
    for (std::int32_t index = 0; index < count; ++index) {
        const m2MoverPlane& plane = planes[static_cast<std::size_t>(index)];
        deepest = std::max(deepest, -plane.separation);
        const m2Vec2 kGoes = m2Body_GetLinearVelocity(world, m2Shape_GetBody(world, plane.shapeId));
        moves = moves || (plane.separation < -kSkin && (kGoes.x != 0 || kGoes.y != 0));
    }
    const m2Vec2 kOut{solved.translation.x - left.x, solved.translation.y - left.y};
    if (!moves && lengthOf(kOut) > lengthOf(left) + (kFurthest * deepest) + kTouching) {
        solved.translation = m2Vec2{left.x, std::max(left.y, 0.0F)};
    }
    return solved;
}

/// One stretch of a walk.
struct Stride {
    m2Vec2 translation{};
    /// How much of it is clear, and how much of the wish it is: up to an edge.
    float part = 0;
    float toEdge = 1;
    /// How far up the ground leads it, beside what was wished.
    float risen = 0;
    bool stopped = false;
};

/// The stretch by `left` on the ground among `planes`, out of what it is in.
[[nodiscard]] Stride strideOf(const m2World* world,
                              const CharacterShape& shape,
                              float groundNormal,
                              m2Transform at,
                              const Planes& planes,
                              std::int32_t count,
                              m2Vec2 left) noexcept {
    Stride stride;
    const Tops kTops = topsOf(world, shape, at, planes, count, groundNormal, left);
    stride.toEdge = partToEdge(planes, kTops, count, groundNormal, left);
    left = m2Vec2{left.x * stride.toEdge, left.y * stride.toEdge};
    const float kRise = riseOf(planes, kTops, count, groundNormal, left.x);
    stride.risen = std::max(0.0F, kRise - left.y);
    left.y = std::max(left.y, kRise);
    const m2MoverMove kSolved = solve(world, planes, count, left);
    stride.stopped = kSolved.pressed != 0;
    stride.translation = kSolved.translation;
    // No higher than the ground is where it gets to: a wall on a slope stops the
    // walk, and does not turn it into a climb.
    stride.translation.y =
        std::min(stride.translation.y, riseOf(planes, kTops, count, groundNormal, stride.translation.x));
    stride.translation = keptOut(world, planes, count, shape, stride.translation);
    stride.part = clearPart(world, shape, at, stride.translation);
    return stride;
}

/// The same where there may be no room to come out of the ground or the ceiling it
/// is in, as on a lift under a ceiling: then it goes along as deep as it is.
[[nodiscard]] Stride walkOn(const m2World* world,
                            const CharacterShape& shape,
                            float groundNormal,
                            m2Transform at,
                            const Planes& planes,
                            std::int32_t count,
                            m2Vec2 left) noexcept {
    const Stride kOut = strideOf(world, shape, groundNormal, at, planes, count, left);
    if (kOut.part == 1 && !kOut.stopped) {
        return kOut;
    }
    Planes level = planes;
    float up = 0;
    float down = 0;
    for (std::int32_t index = 0; index < count; ++index) {
        m2MoverPlane& plane = level[static_cast<std::size_t>(index)];
        if (std::abs(plane.normal.y) >= std::max(groundNormal, kUpright) && plane.separation < 0) {
            float& way = plane.normal.y > 0 ? up : down;
            way = std::max(way, plane.separation / -std::abs(plane.normal.y));
            plane.separation = 0;
        }
    }
    const bool kHeld = (up > kSkin && clearPart(world, shape, at, m2Vec2{0, up}) < 1) ||
                       (down > kSkin && clearPart(world, shape, at, m2Vec2{0, -down}) < 1);
    if (!kHeld) {
        return kOut;
    }
    const Stride kAlong = strideOf(world, shape, groundNormal, at, level, count, left);
    return std::abs(kAlong.translation.x) * kAlong.part > std::abs(kOut.translation.x) * kOut.part ? kAlong : kOut;
}

/// Trace and slide from `at` along `wish`: moves `at`, and says how far. A
/// surface too steep to stand on is a wall: sliding along it never turns a
/// wish that does not rise into one that does, or a character would walk
/// up a cliff. One that `walks` keeps its speed across on ground, up a slope
/// as on the level. One that falls goes on across where ground stops it, along
/// that ground: its fall never carries it down a slope it can stand on.
[[nodiscard]] m2Vec2 slide(const m2World* world,
                           const CharacterShape& shape,
                           float groundNormal,
                           m2Transform& at,
                           m2Vec2 wish,
                           bool walks = false) noexcept {
    Planes planes{};
    m2Vec2 moved{0, 0};
    // How far up the ground has led it.
    float risen = 0;
    for (int pass = 0; pass < kPasses; ++pass) {
        const std::int32_t kCount = collide(world, shape, at, planes);
        m2Vec2 left{wish.x - moved.x, wish.y + risen - moved.y};
        if (!walks && left.y < 0) {
            const auto kPlane = std::find_if(planes.begin(), planes.begin() + kCount, [&](const m2MoverPlane& plane) {
                return plane.separation <= kSkin && plane.normal.y >= groundNormal &&
                       (left.x * plane.normal.x) + (left.y * plane.normal.y) < 0;
            });
            if (kPlane != planes.begin() + kCount) {
                left.y = -(left.x * kPlane->normal.x) / kPlane->normal.y;
            }
        }
        if (left.y < 0 && pinched(planes, kCount, shape.radius)) {
            left.y = 0;
        }
        if (walks) {
            const Stride kStride = walkOn(world, shape, groundNormal, at, planes, kCount, left);
            const m2Vec2 kStep = m2Vec2{kStride.translation.x * kStride.part, kStride.translation.y * kStride.part};
            risen += kStride.risen;
            shift(at, kStep);
            moved.x += kStep.x;
            moved.y += kStep.y;
            if ((kStride.part == 1 && kStride.toEdge == 1 && !kStride.stopped) || lengthOf(kStep) < kStill) {
                break;
            }
            continue;
        }
        m2MoverMove solved = solve(world, planes, kCount, left);
        // Nor does a side too steep to stand on hold it up as it presses against it,
        // but for one that the ground itself leads up.
        if (wish.y <= 0 && solved.translation.y > -kStill) {
            const auto kPresses = [&](bool ground) {
                return std::any_of(planes.begin(), planes.begin() + kCount, [&](const m2MoverPlane& plane) {
                    const auto kIndex = static_cast<std::uint32_t>(&plane - planes.data());
                    return (solved.pressed & (std::uint32_t{1} << kIndex)) != 0 &&
                           (plane.normal.y >= groundNormal) == ground;
                });
            };
            if (kPresses(false) && !kPresses(true)) {
                left = alongWalls(planes, kCount, solved.pressed, groundNormal, left);
                left.y = std::min(left.y, 0.0F);
                solved = solve(world, planes, kCount, left);
                solved.translation.y = std::min(solved.translation.y, 0.0F);
            }
        }
        solved.translation = keptOut(world, planes, kCount, shape, solved.translation);
        const float kPart = clearPart(world, shape, at, solved.translation);
        const m2Vec2 kStep{solved.translation.x * kPart, solved.translation.y * kPart};
        shift(at, kStep);
        moved.x += kStep.x;
        moved.y += kStep.y;
        if ((kPart == 1 && solved.pressed == 0) || lengthOf(kStep) < kStill) {
            break;
        }
    }
    return moved;
}

/// Whether a riser stands before the character at `at`, `toward` where it
/// walks: something too steep to walk on.
[[nodiscard]] bool walled(const m2World* world,
                          const CharacterShape& shape,
                          const Character2D& character,
                          m2Transform at,
                          float toward) noexcept {
    Planes planes{};
    const std::int32_t kCount = collide(world, shape, at, planes);
    return std::any_of(planes.begin(), planes.begin() + kCount, [&](const m2MoverPlane& plane) {
        return plane.separation <= kTouching && plane.normal.y < character.groundNormal && plane.normal.x * toward < 0;
    });
}

/// The step a character climbs: no higher than it is tall.
[[nodiscard]] float stepOf(const CharacterShape& shape, const Character2D& character) noexcept {
    return std::min(character.stepHeight, 2 * (shape.halfHeight + shape.radius));
}

/// The tread of a step the character stands on the edge of, where its own
/// contact is the edge's slanted normal: what a ray down just past the
/// capsule's front meets, if that is walkable ground no lower than its feet
/// at `at` and no higher than the step above where they were at `from`. A
/// steep ramp's face is what the ray meets there, so a ramp is never climbed
/// a step at a time, and the top of a wall is too high.
[[nodiscard]] bool treadAt(const m2World* world,
                           const CharacterShape& shape,
                           const Character2D& character,
                           m2Transform at,
                           float toward,
                           m2Transform from,
                           m2CastHit& tread) noexcept {
    const m2Pos2 kOrigin{at.p.x + static_cast<double>(toward * (shape.radius + kTouching)), at.p.y};
    const float kDepth = shape.halfHeight + shape.radius + kTouching;
    const double kBelow = static_cast<double>(shape.halfHeight + shape.radius);
    return m2World_CastRayClosest(world, kOrigin, m2Vec2{0, -kDepth}, shape.filter, &tread) &&
           tread.normal.y >= character.groundNormal &&
           tread.point.y >= at.p.y - kBelow - static_cast<double>(2 * kTouching) &&
           tread.point.y <= from.p.y - kBelow + static_cast<double>(stepOf(shape, character) + kSkin);
}

/// Walked into something with its `stepHeight` to climb: up, along the
/// wish across, and back down onto ground. Where it lands, if it lands on
/// such a tread and gets further than `progress` did. A slow walk that
/// `stopped` at a riser gets over its edge by less than a sweep feels: there
/// it goes on at the height it had, until the edge is felt.
[[nodiscard]] bool climb(const m2World* world,
                         const CharacterShape& shape,
                         const Character2D& character,
                         m2Transform from,
                         float across,
                         float progress,
                         m2Transform stopped,
                         m2Transform& landed,
                         m2CastHit& tread) noexcept {
    const float kToward = across > 0 ? 1.0F : -1.0F;
    const float kStep = stepOf(shape, character);
    m2Transform at = from;
    const float kLift = kStep * clearPart(world, shape, at, m2Vec2{0, kStep});
    shift(at, m2Vec2{0, kLift});
    const m2Vec2 kAhead = slide(world, shape, character.groundNormal, at, m2Vec2{across, 0});
    if (!((kAhead.x * kToward) > std::max(progress, 0.0F) + kStill)) {
        return false;
    }
    const float kReach = kLift + kSkin;
    m2CastHit land{};
    if (cast(world, shape, at, m2Vec2{0, -kReach}, land)) {
        if (land.normal.x == 0 && land.normal.y == 0) {
            return false;
        }
        shift(at, m2Vec2{0, -std::max(0.0F, (land.fraction * kReach) - kSkin)});
    } else if (walled(world, shape, character, stopped, kToward)) {
        at.p.y = from.p.y;
    } else {
        return false;
    }
    // Higher than its feet were, or it is no step: a ray that begins inside a
    // crate meets the floor under it.
    if (!treadAt(world, shape, character, at, kToward, from, tread) ||
        !(tread.point.y >
          from.p.y - static_cast<double>(shape.halfHeight + shape.radius) + static_cast<double>(kSkin))) {
        return false;
    }
    landed = at;
    return true;
}

/// What a character at `at` stands on, or slides along: of the planes it
/// touches, the most upward, and how far it is from it.
[[nodiscard]] CharacterMove classify(const m2World* world,
                                     const CharacterShape& shape,
                                     const Character2D& character,
                                     m2Transform at,
                                     Planes& planes,
                                     std::int32_t& count,
                                     float& apart) noexcept {
    count = collide(world, shape, at, planes);
    CharacterMove found;
    apart = 0;
    for (std::int32_t index = 0; index < count; ++index) {
        const m2MoverPlane& plane = planes[static_cast<std::size_t>(index)];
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
[[nodiscard]] bool stepUnder(const m2World* world,
                             const CharacterShape& shape,
                             const Character2D& character,
                             m2Transform at,
                             const m2CastHit& edge,
                             m2CastHit& under) noexcept {
    const m2Vec2 kDown{0, -(shape.halfHeight + shape.radius + character.snap)};
    if (!(edge.normal.y > kSlope) || !m2World_CastRayClosest(world, at.p, kDown, shape.filter, &under) ||
        under.normal.y < character.groundNormal) {
        return false;
    }
    const m2Pos2 kBehind{edge.point.x - static_cast<double>(edge.normal.x > 0 ? kTouching : -kTouching),
                         edge.point.y + static_cast<double>(2 * kSkin)};
    m2CastHit top{};
    return m2World_CastRayClosest(world, kBehind, m2Vec2{0, -kTouching}, shape.filter, &top) &&
           top.normal.y >= character.groundNormal;
}

/// Whether a character at `at` that touches nothing walkable is held there all
/// the same, by two slopes that face each other or a gap it does not fit
/// through: it finds no way down.
[[nodiscard]] bool
held(const m2World* world, const CharacterShape& shape, const Character2D& character, m2Transform at) noexcept {
    return lengthOf(slide(world, shape, character.groundNormal, at, m2Vec2{0, -kFall})) < kSkin;
}

/// What of `planes` is deepest in a character that has no room, deeper than a
/// skin: of what moves, or else of what stands.
void press(const m2World* world, const Planes& planes, std::int32_t count, CharacterMove& move) noexcept {
    bool moves = false;
    for (std::int32_t index = 0; index < count; ++index) {
        const m2MoverPlane& plane = planes[static_cast<std::size_t>(index)];
        const bool kMoves = m2Body_GetType(world, m2Shape_GetBody(world, plane.shapeId)) != m2_staticBody;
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
void push(const m2World* world,
          const CharacterShape& shape,
          const Character2D& character,
          m2Transform at,
          m2Vec2 wish,
          m2Vec2 shortBy,
          m2Vec2 goes,
          float seconds,
          const Planes& planes,
          std::int32_t count,
          CharacterMove& move) noexcept {
    if (!(character.mass > 0) || !(character.pushRatio > 0) || !(seconds > 0)) {
        return;
    }
    std::array<float, M2_MAX_MOVER_PLANES> stopped{};
    for (std::int32_t index = 0; index < count; ++index) {
        const m2MoverPlane& plane = planes[static_cast<std::size_t>(index)];
        // Ground is stood on, not pushed.
        const float kInto = -((shortBy.x * plane.normal.x) + (shortBy.y * plane.normal.y));
        if (plane.separation > kTouching || plane.normal.y >= character.groundNormal || !(kInto > 0)) {
            continue;
        }
        const m2BodyId kBody = m2Shape_GetBody(world, plane.shapeId);
        if (m2Body_GetType(world, kBody) != m2_dynamicBody) {
            continue;
        }
        const float kWeight = m2Body_GetMass(world, kBody);
        if (!(kWeight > 0) || kWeight > character.pushRatio * character.mass) {
            continue;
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
        // On an upright face as near the body's own center as the character
        // reaches, so what stands on the ground slides and does not tip over.
        m2Pos2 point = plane.point;
        if (std::abs(plane.normal.y) < kSlope) {
            const auto kReach = static_cast<double>(shape.halfHeight + shape.radius);
            point.y = std::clamp(m2Body_GetWorldCenterOfMass(world, kBody).y, at.p.y - kReach, at.p.y + kReach);
        }
        // A body no heavier than the character takes the speed it lacks to go as
        // fast as the character means to on what carries it; a heavier one, as
        // much less as it is heavier, and neither more than its force gives in a
        // tick.
        const m2Vec2 kBodyGoes = m2Body_GetWorldPointVelocity(world, kBody, point);
        const float kSpeed = ((kBodyGoes.x - goes.x - (wish.x / seconds)) * plane.normal.x) +
                             ((kBodyGoes.y - goes.y - (wish.y / seconds)) * plane.normal.y);
        if (!(kSpeed > 0)) {
            continue;
        }
        const float kForce = character.pushForce > 0 ? character.pushForce : kPush;
        const float kImpulse = std::min(std::min(character.mass, kWeight) * kSpeed, kForce * seconds);
        if (slot == move.pushCount) {
            ++move.pushCount;
        }
        stopped[static_cast<std::size_t>(slot)] = kInto;
        move.pushes[static_cast<std::size_t>(slot)] = CharacterPush{
            .body = kBody, .impulse = m2Vec2{-plane.normal.x * kImpulse, -plane.normal.y * kImpulse}, .point = point};
    }
}

} // namespace

CharacterMove moveCharacter(const m2World* world,
                            const CharacterShape& shape,
                            m2Transform from,
                            m2Vec2 wish,
                            const Character2D& character,
                            bool wasGrounded,
                            m2Vec2 goes,
                            float seconds) noexcept {
    m2Transform at = from;
    const float kAcross = std::abs(wish.x);
    const bool kWalks = wasGrounded && wish.y <= 0 && kAcross > kStill;
    m2Vec2 moved = slide(world, shape, character.groundNormal, at, wish, kWalks);
    // What it presses against holds nobody up.
    if (!kWalks && wish.y < 0 && kAcross > 0 && lengthOf(moved) < kStill) {
        at = from;
        moved = slide(world, shape, character.groundNormal, at, m2Vec2{0, wish.y});
    }

    // Grounded, not rising, and stopped short across: a step it may climb.
    bool climbed = false;
    m2CastHit tread{};
    const bool kMayClimb = kWalks && character.stepHeight > 0;
    if (kMayClimb) {
        const float kProgress = wish.x > 0 ? moved.x : -moved.x;
        m2Transform landed{};
        if (kProgress < kAcross - kStill &&
            climb(world, shape, character, from, wish.x, kProgress, at, landed, tread)) {
            at = landed;
            moved = m2Vec2{static_cast<float>(at.p.x - from.p.x), static_cast<float>(at.p.y - from.p.y)};
            climbed = true;
        }
    }
    const float kLift = climbed ? moved.y : 0;

    Planes planes{};
    std::int32_t count = 0;
    float apart = 0;
    CharacterMove on = classify(world, shape, character, at, planes, count, apart);
    // Neither higher nor further over it, it only hangs at the step's side.
    if (climbed && on.ground == physics::Ground::Sliding && moved.y < kStill &&
        (on.normal.x > 0 ? -moved.x : moved.x) < kStill) {
        climbed = false;
    }
    // Up a step it may rest on the step's edge, whose slanted normal is no
    // ground: what it stands on is the tread the climb found, or on its way
    // over the edge since, the tread still before it.
    const bool kGetsOn = kMayClimb && (wish.x > 0 ? moved.x : -moved.x) >= kStill && moved.y > -kStill;
    bool onEdge = climbed || (kGetsOn && on.ground == physics::Ground::Sliding && on.normal.x * wish.x < 0 &&
                              treadAt(world, shape, character, at, wish.x > 0 ? 1.0F : -1.0F, at, tread));
    if (onEdge && on.ground != physics::Ground::Grounded) {
        on.ground = physics::Ground::Grounded;
        on.normal = tread.normal;
        on.groundShape = tread.shapeId;
    }

    // Walked off ground it stood on, and not rising: down to ground within
    // the snap below, if there is any, or onto the edge of a step it goes down.
    if (on.ground != physics::Ground::Grounded && wasGrounded && character.snap > 0 && wish.y <= 0) {
        const m2Vec2 kDown{0, -(character.snap + kSkin)};
        m2CastHit hit{};
        const bool kHit = cast(world, shape, at, kDown, hit);
        const float kDrop = std::max(0.0F, (hit.fraction * -kDown.y) - kSkin);
        m2Transform down = at;
        shift(down, m2Vec2{0, -kDrop});
        const bool kGround = kHit && hit.normal.y >= character.groundNormal;
        m2CastHit under{};
        // Not one whose side it presses against and gets no further.
        const bool kPresses = wish.x * hit.normal.x < 0 && std::abs(moved.x) < kStill;
        const bool kStep = kHit && !kGround && !kPresses && stepUnder(world, shape, character, down, hit, under);
        if (kGround || kStep) {
            at = down;
            moved.y -= kDrop;
            on = classify(world, shape, character, at, planes, count, apart);
        }
        if (kStep && on.ground != physics::Ground::Grounded) {
            on.ground = physics::Ground::Grounded;
            on.normal = under.normal;
            on.groundShape = under.shapeId;
            onEdge = true;
        }
    }
    // Come to ground near enough to count as on it: the rest of the way too.
    if (on.ground == physics::Ground::Grounded && !onEdge && wish.y <= 0 && apart > kSkin + kStill) {
        m2CastHit hit{};
        if (cast(world, shape, at, m2Vec2{0, -kSettle}, hit) && hit.normal.y > 0) {
            const float kDrop = std::max(0.0F, (hit.fraction * kSettle) - kSkin);
            shift(at, m2Vec2{0, -kDrop});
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
        on.normal = kStopped ? m2Vec2{0, 1} : on.normal;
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
             m2Vec2{wish.x - moved.x, wish.y - moved.y},
             goes,
             seconds,
             planes,
             count,
             on);
    }
    return on;
}

bool characterFits(const m2World* world, const CharacterShape& shape, m2Transform at) noexcept {
    // Thinner by two skins, so ground it stands on is no overlap: Maul2D
    // counts what is within one skin of a shape as overlapping it.
    const m2Capsule kThinner = capsuleOf(shape, std::max(shape.radius - (2 * kSkin), shape.radius / 2));
    std::array<m2ShapeId, 1> overlapped{};
    return m2World_OverlapCapsule(
               world, &kThinner, at, shape.filter, overlapped.data(), static_cast<std::int32_t>(overlapped.size())) ==
           0;
}

m2Vec2 sweepCharacter(const m2World* world,
                      const CharacterShape& shape,
                      m2Transform from,
                      m2Vec2 translation,
                      m2BodyId carried) noexcept {
    Planes planes{};
    const std::int32_t kCount = collide(world, shape, from, planes);
    const m2Vec2 kFree = keptOut(world, planes, kCount, shape, translation, carried);
    const float kPart = clearPart(world, shape, from, kFree, carried);
    return m2Vec2{kFree.x * kPart, kFree.y * kPart};
}

m2Vec2 driftCharacter(
    const m2World* world, const CharacterShape& shape, m2Transform from, m2Vec2& speed, float seconds) noexcept {
    // What it touches or is in already stops no sweep: it goes no further into it.
    Planes planes{};
    const std::int32_t kAround = collide(world, shape, from, planes);
    for (std::int32_t index = 0; index < kAround; ++index) {
        const m2MoverPlane& kPlane = planes[static_cast<std::size_t>(index)];
        const m2Vec2 kNormal = kPlane.normal;
        const m2Vec2 kIts = m2Body_GetWorldPointVelocity(world, m2Shape_GetBody(world, kPlane.shapeId), kPlane.point);
        const float kToward = -((speed.x * kNormal.x) + (speed.y * kNormal.y));
        const float kCloses = kToward + (kIts.x * kNormal.x) + (kIts.y * kNormal.y);
        if (kPlane.separation < kSkin && kToward > 0 && kCloses > 0) {
            speed = m2Vec2{speed.x + (kNormal.x * kCloses), speed.y + (kNormal.y * kCloses)};
        }
    }
    m2Vec2 moved{0, 0};
    float left = seconds;
    for (int pass = 0; pass < kDrifts; ++pass) {
        const m2Vec2 kBy{speed.x * left, speed.y * left};
        const float kLength = lengthOf(kBy);
        if (!(kLength > kStill)) {
            break;
        }
        const float kSpare = shortOf(shape) / kLength;
        const m2Vec2 kSweep = m2Vec2{kBy.x * (1 + kSpare), kBy.y * (1 + kSpare)};
        std::array<m2CastHit, kMet> hits{};
        const m2Capsule kThinner = thinnerOf(shape);
        const std::int32_t kCount =
            m2World_CastCapsuleAll(world, &kThinner, from, kSweep, shape.filter, hits.data(), kMet);
        // Each stands where the last step left it and goes on from there, so
        // the way to it is as much longer as it goes the same way.
        float part = 1;
        m2Vec2 stops{0, 0};
        for (std::int32_t index = 0; index < std::min(kCount, kMet); ++index) {
            const m2CastHit& kHit = hits[static_cast<std::size_t>(index)];
            const m2Vec2 kIts = m2Body_GetWorldPointVelocity(world, m2Shape_GetBody(world, kHit.shapeId), kHit.point);
            const float kToward = -((speed.x * kHit.normal.x) + (speed.y * kHit.normal.y));
            const float kCloses = kToward + (kIts.x * kHit.normal.x) + (kIts.y * kHit.normal.y);
            if (!(kToward > 0) || !(kCloses > 0)) {
                continue;
            }
            const float kPart = std::max(0.0F, (kHit.fraction * (1 + kSpare)) - kSpare) * (kToward / kCloses);
            if (kPart < part) {
                part = kPart;
                stops = m2Vec2{kHit.normal.x * kCloses, kHit.normal.y * kCloses};
            }
        }
        const m2Vec2 kStep{kBy.x * part, kBy.y * part};
        shift(from, kStep);
        moved = m2Vec2{moved.x + kStep.x, moved.y + kStep.y};
        speed = m2Vec2{speed.x + stops.x, speed.y + stops.y};
        left *= 1 - part;
    }
    return moved;
}

} // namespace rawframe::physics2d
