#include "walks.h"

#include "characters.h"
#include "rawframe/physics/ground.h"

#include <cstdint>

namespace rawframe::physics2d {

m2ShapeId walk(const Walks& walks, Character2D& controlled, Mapped& entry, float& pressed) {
    pressed = 0;
    m2World* const physics = walks.physics;
    const float seconds = walks.seconds;
    Physics2DStatistics& statistics = *walks.statistics;
    const bool kWasGrounded = controlled.ground == static_cast<std::uint8_t>(physics::Ground::Grounded);
    controlled.ground = static_cast<std::uint8_t>(physics::Ground::Airborne);
    controlled.groundNormalX = 0;
    controlled.groundNormalY = 0;
    const m2Vec2 kGoes{controlled.groundSpeedX, controlled.groundSpeedY};
    controlled.groundSpeedX = 0;
    controlled.groundSpeedY = 0;
    entry.riding = {};
    entry.drift = {0, 0};
    entry.own.reset();
    const Body2D& body = entry.made;
    if (entry.refused || body.motion != static_cast<std::uint8_t>(physics::Motion::Kinematic) ||
        body.shape != static_cast<std::uint8_t>(Shape::Capsule) || body.sensor || !finite(controlled.groundNormal) ||
        !finite(controlled.snap) || !finite(controlled.stepHeight) || !finite(controlled.mass) ||
        !finite(controlled.pushRatio) || !finite(controlled.pushForce) || !finite(kGoes.x) || !finite(kGoes.y) ||
        !finite(controlled.stance) || !(seconds > 0)) {
        return {};
    }
    CharacterShape shape{.radius = body.width, .halfHeight = entry.halfHeight, .filter = walks.filter};
    m2Transform from = m2Body_GetTransform(physics, entry.body);

    // The stance it wants, its feet where they are: smaller at once,
    // taller once there is room.
    const float kWanted = controlled.stance > 0 && controlled.stance < body.height ? controlled.stance : body.height;
    if (kWanted != entry.halfHeight) {
        CharacterShape resized = shape;
        resized.halfHeight = kWanted;
        m2Transform there = from;
        there.p.y += static_cast<double>(kWanted) - static_cast<double>(entry.halfHeight);
        if (kWanted < entry.halfHeight || characterFits(physics, resized, there)) {
            const m2Capsule kCapsule{.point1 = {0, -kWanted}, .point2 = {0, kWanted}, .radius = body.width};
            m2Shape_SetCapsule(physics, entry.shape, &kCapsule);
            if (entry.trigger.index1 != 0) {
                m2Shape_SetCapsule(physics, entry.trigger, &kCapsule);
            }
            m2Body_SetTransform(physics, entry.body, there.p, there.q);
            entry.halfHeight = kWanted;
            shape = resized;
            from = there;
        } else {
            ++statistics.stancesWaiting;
        }
    }
    controlled.stanceHeight = entry.halfHeight;

    const m2Vec2 kWish = m2Body_GetLinearVelocity(physics, entry.body);
    // As it leaves the ground it keeps of that speed what it is to.
    m2Vec2 carried = kGoes;
    if (!kWasGrounded || kWish.y > 0) {
        if (controlled.keeps == static_cast<std::uint8_t>(physics::Keeps::Nothing)) {
            carried = m2Vec2{0, 0};
        } else if (controlled.keeps == static_cast<std::uint8_t>(physics::Keeps::Level)) {
            carried.y = 0;
        }
    }
    const CharacterMove kMove = moveCharacter(
        physics, shape, from, m2Vec2{kWish.x * seconds, kWish.y * seconds}, controlled, kWasGrounded, carried, seconds);
    // A step's climb is made at once, so no rise is left in the velocity
    // gameplay reads back.
    if (kMove.lift != 0) {
        m2Body_SetTransform(physics, entry.body, m2Pos2{from.p.x, from.p.y + static_cast<double>(kMove.lift)}, from.q);
    }
    m2Body_SetLinearVelocity(
        physics, entry.body, m2Vec2{kMove.translation.x / seconds, (kMove.translation.y - kMove.lift) / seconds});
    m2Body_SetAngularVelocity(physics, entry.body, 0);
    for (std::int32_t index = 0; index < kMove.pushCount; ++index) {
        const CharacterPush& push = kMove.pushes[static_cast<std::size_t>(index)];
        m2Body_ApplyLinearImpulseAtPoint(physics, push.body, push.impulse, push.point);
        ++statistics.characterPushes;
    }
    statistics.stepsClimbed += kMove.climbed ? 1 : 0;
    controlled.ground = static_cast<std::uint8_t>(kMove.ground);
    controlled.groundNormalX = kMove.normal.x;
    controlled.groundNormalY = kMove.normal.y;
    ++statistics.characterMoves;
    pressed = kMove.pressed;
    m2Transform at = from;
    at.p.x += static_cast<double>(kMove.translation.x);
    at.p.y += static_cast<double>(kMove.translation.y);
    m2Vec2 speed{0, 0};
    entry.ridden = at.p;
    // Held between two walls it stands on no shape.
    if (kMove.ground == physics::Ground::Grounded && kMove.groundShape.index1 != 0) {
        const m2BodyId kUnder = m2Shape_GetBody(physics, kMove.groundShape);
        if (m2Body_GetType(physics, kUnder) == m2_staticBody) {
            return kMove.presses;
        }
        entry.riding = kUnder;
        entry.ridingAt = m2Body_GetLocalPoint(physics, kUnder, at.p);
        speed = m2Body_GetWorldPointVelocity(
            physics,
            kUnder,
            m2Pos2{at.p.x, at.p.y - static_cast<double>(shape.halfHeight) - static_cast<double>(shape.radius)});
    } else if (controlled.keeps != static_cast<std::uint8_t>(physics::Keeps::Nothing)) {
        speed = kGoes;
        if (controlled.keeps == static_cast<std::uint8_t>(physics::Keeps::Level)) {
            speed.y = 0;
        }
        entry.drift = driftCharacter(physics, shape, at, speed, seconds);
    }
    // The step has it go with what carries it, or a crate beside it in a coach
    // would meet it at the coach's speed. Only as far as nothing is in the way:
    // the step would push that, whatever it weighs.
    const m2Vec2 kClear =
        entry.riding.index1 != 0
            ? sweepCharacter(physics, shape, at, m2Vec2{speed.x * seconds, speed.y * seconds}, entry.riding)
            : entry.drift;
    const m2Vec2 kWith = m2Vec2{kClear.x / seconds, kClear.y / seconds};
    if (kWith.x != 0 || kWith.y != 0) {
        const m2Vec2 kOwn = m2Body_GetLinearVelocity(physics, entry.body);
        entry.own = kOwn;
        m2Body_SetLinearVelocity(physics, entry.body, m2Vec2{kOwn.x + kWith.x, kOwn.y + kWith.y});
    }
    controlled.groundSpeedX = speed.x;
    controlled.groundSpeedY = speed.y;
    return kMove.presses;
}

void carry(const Walks& walks, Mapped& entry) {
    m2World* const physics = walks.physics;
    if (entry.refused) {
        return;
    }
    if (entry.own.has_value()) {
        m2Body_SetLinearVelocity(physics, entry.body, *entry.own);
    }
    m2Vec2 by = entry.drift;
    if (entry.riding.index1 != 0 && m2Body_IsValid(physics, entry.riding)) {
        const m2Pos2 kNow = m2Body_GetWorldPoint(physics, entry.riding, entry.ridingAt);
        by = {static_cast<float>(kNow.x - entry.ridden.x), static_cast<float>(kNow.y - entry.ridden.y)};
        if (by.x != 0 || by.y != 0) {
            const CharacterShape kShape{
                .radius = entry.made.width, .halfHeight = entry.halfHeight, .filter = walks.filter};
            by = sweepCharacter(physics,
                                kShape,
                                m2Transform{.p = entry.ridden, .q = m2Body_GetTransform(physics, entry.body).q},
                                by,
                                entry.riding);
            ++walks.statistics->charactersCarried;
        }
    }
    if (!entry.own.has_value() && by.x == 0 && by.y == 0) {
        return;
    }
    m2Body_SetTransform(physics,
                        entry.body,
                        m2Pos2{entry.ridden.x + static_cast<double>(by.x), entry.ridden.y + static_cast<double>(by.y)},
                        m2Body_GetTransform(physics, entry.body).q);
}

} // namespace rawframe::physics2d
