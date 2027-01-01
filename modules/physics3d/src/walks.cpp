#include "walks.h"

#include "characters.h"
#include "geometry.h"
#include "rawframe/physics/ground.h"

#include <cstdint>

namespace rawframe::physics3d {

m3ShapeId walk(const Walks& walks, Character3D& controlled, Mapped& entry, float& pressed) {
    pressed = 0;
    m3World* const physics = walks.physics;
    const float seconds = walks.seconds;
    Physics3DStatistics& statistics = *walks.statistics;
    const bool kWasGrounded = controlled.ground == static_cast<std::uint8_t>(physics::Ground::Grounded);
    controlled.ground = static_cast<std::uint8_t>(physics::Ground::Airborne);
    controlled.groundNormalX = 0;
    controlled.groundNormalY = 0;
    controlled.groundNormalZ = 0;
    const m3Vec3 kGoes{controlled.groundSpeedX, controlled.groundSpeedY, controlled.groundSpeedZ};
    controlled.groundSpeedX = 0;
    controlled.groundSpeedY = 0;
    controlled.groundSpeedZ = 0;
    entry.riding = {};
    entry.drift = {0, 0, 0};
    entry.own.reset();
    const Body3D& body = entry.made;
    if (entry.refused || body.motion != static_cast<std::uint8_t>(physics::Motion::Kinematic) ||
        body.shape != static_cast<std::uint8_t>(Shape::Capsule) || body.sensor || !finite(controlled.groundNormal) ||
        !finite(controlled.snap) || !finite(controlled.stepHeight) || !finite(controlled.mass) ||
        !finite(controlled.pushRatio) || !finite(controlled.pushForce) || !finite(kGoes.x) || !finite(kGoes.y) ||
        !finite(kGoes.z) || !finite(controlled.stance) || !(seconds > 0)) {
        return {};
    }
    CharacterShape shape{.radius = body.width, .halfHeight = entry.halfHeight, .filter = walks.filter};
    m3Pos3 from = m3Body_GetPosition(physics, entry.body);

    // The stance it wants, its feet where they are: smaller at once,
    // taller once there is room.
    const float kWanted = controlled.stance > 0 && controlled.stance < body.height ? controlled.stance : body.height;
    if (kWanted != entry.halfHeight) {
        CharacterShape resized = shape;
        resized.halfHeight = kWanted;
        const m3Pos3 kThere{
            from.x, from.y + static_cast<double>(kWanted) - static_cast<double>(entry.halfHeight), from.z};
        if (kWanted < entry.halfHeight || characterFits(physics, resized, kThere)) {
            const m3Capsule kCapsule{.point1 = {0, -kWanted, 0}, .point2 = {0, kWanted, 0}, .radius = body.width};
            // A capsule of the body's own radius and a height under
            // its own, which Maul3D took when the body was made.
            static_cast<void>(m3Shape_SetCapsule(physics, entry.shape, &kCapsule));
            if (entry.trigger.index1 != 0) {
                static_cast<void>(m3Shape_SetCapsule(physics, entry.trigger, &kCapsule));
            }
            m3Body_SetTransform(physics, entry.body, kThere, m3Body_GetRotation(physics, entry.body));
            entry.halfHeight = kWanted;
            shape = resized;
            from = kThere;
        } else {
            ++statistics.stancesWaiting;
        }
    }
    controlled.stanceHeight = entry.halfHeight;

    const m3Vec3 kWish = m3Body_GetLinearVelocity(physics, entry.body);
    // As it leaves the ground it keeps of that speed what it is to.
    m3Vec3 carried = kGoes;
    if (!kWasGrounded || kWish.y > 0) {
        if (controlled.keeps == static_cast<std::uint8_t>(physics::Keeps::Nothing)) {
            carried = m3Vec3{0, 0, 0};
        } else if (controlled.keeps == static_cast<std::uint8_t>(physics::Keeps::Level)) {
            carried.y = 0;
        }
    }
    const CharacterMove kMove = moveCharacter(physics,
                                              shape,
                                              from,
                                              m3Vec3{kWish.x * seconds, kWish.y * seconds, kWish.z * seconds},
                                              controlled,
                                              kWasGrounded,
                                              carried,
                                              seconds);
    // A step's climb is made at once, so no rise is left in the velocity
    // gameplay reads back.
    if (kMove.lift != 0) {
        m3Body_SetTransform(physics,
                            entry.body,
                            m3Pos3{from.x, from.y + static_cast<double>(kMove.lift), from.z},
                            m3Body_GetRotation(physics, entry.body));
    }
    m3Body_SetLinearVelocity(physics,
                             entry.body,
                             m3Vec3{kMove.translation.x / seconds,
                                    (kMove.translation.y - kMove.lift) / seconds,
                                    kMove.translation.z / seconds});
    m3Body_SetAngularVelocity(physics, entry.body, m3Vec3{0, 0, 0});
    for (std::int32_t index = 0; index < kMove.pushCount; ++index) {
        const CharacterPush& push = kMove.pushes[static_cast<std::size_t>(index)];
        m3Body_ApplyLinearImpulseAtPoint(physics, push.body, push.impulse, push.point);
        ++statistics.characterPushes;
    }
    statistics.stepsClimbed += kMove.climbed ? 1 : 0;
    controlled.ground = static_cast<std::uint8_t>(kMove.ground);
    controlled.groundNormalX = kMove.normal.x;
    controlled.groundNormalY = kMove.normal.y;
    controlled.groundNormalZ = kMove.normal.z;
    ++statistics.characterMoves;
    pressed = kMove.pressed;
    const m3Pos3 kAt{from.x + static_cast<double>(kMove.translation.x),
                     from.y + static_cast<double>(kMove.translation.y),
                     from.z + static_cast<double>(kMove.translation.z)};
    m3Vec3 speed{0, 0, 0};
    entry.ridden = kAt;
    // Held between two walls it stands on no shape.
    if (kMove.ground == physics::Ground::Grounded && kMove.groundShape.index1 != 0) {
        const m3BodyId kUnder = m3Shape_GetBody(physics, kMove.groundShape);
        if (m3Body_GetType(physics, kUnder) == m3_staticBody) {
            return kMove.presses;
        }
        entry.riding = kUnder;
        entry.ridingAt = m3Body_GetLocalPoint(physics, kUnder, kAt);
        speed = m3Body_GetWorldPointVelocity(
            physics,
            kUnder,
            m3Pos3{kAt.x, kAt.y - static_cast<double>(shape.halfHeight) - static_cast<double>(shape.radius), kAt.z});
    } else if (controlled.keeps != static_cast<std::uint8_t>(physics::Keeps::Nothing)) {
        speed = kGoes;
        if (controlled.keeps == static_cast<std::uint8_t>(physics::Keeps::Level)) {
            speed.y = 0;
        }
        entry.drift = driftCharacter(physics, shape, kAt, speed, seconds);
    }
    // The step has it go with what carries it, or a crate beside it in a coach
    // would meet it at the coach's speed. Only as far as nothing is in the way:
    // the step would push that, whatever it weighs.
    const m3Vec3 kClear =
        entry.riding.index1 != 0
            ? sweepCharacter(
                  physics, shape, kAt, m3Vec3{speed.x * seconds, speed.y * seconds, speed.z * seconds}, entry.riding)
            : entry.drift;
    const m3Vec3 kWith = m3Vec3{kClear.x / seconds, kClear.y / seconds, kClear.z / seconds};
    if (kWith.x != 0 || kWith.y != 0 || kWith.z != 0) {
        const m3Vec3 kOwn = m3Body_GetLinearVelocity(physics, entry.body);
        entry.own = kOwn;
        m3Body_SetLinearVelocity(physics, entry.body, m3Vec3{kOwn.x + kWith.x, kOwn.y + kWith.y, kOwn.z + kWith.z});
    }
    controlled.groundSpeedX = speed.x;
    controlled.groundSpeedY = speed.y;
    controlled.groundSpeedZ = speed.z;
    return kMove.presses;
}

void carry(const Walks& walks, Mapped& entry) {
    m3World* const physics = walks.physics;
    if (entry.refused) {
        return;
    }
    if (entry.own.has_value()) {
        m3Body_SetLinearVelocity(physics, entry.body, *entry.own);
    }
    m3Vec3 by = entry.drift;
    if (entry.riding.index1 != 0 && m3Body_IsValid(physics, entry.riding)) {
        const m3Pos3 kNow = m3Body_GetWorldPoint(physics, entry.riding, entry.ridingAt);
        by = {static_cast<float>(kNow.x - entry.ridden.x),
              static_cast<float>(kNow.y - entry.ridden.y),
              static_cast<float>(kNow.z - entry.ridden.z)};
        if (by.x != 0 || by.y != 0 || by.z != 0) {
            const CharacterShape kShape{
                .radius = entry.made.width, .halfHeight = entry.halfHeight, .filter = walks.filter};
            by = sweepCharacter(physics, kShape, entry.ridden, by, entry.riding);
            ++walks.statistics->charactersCarried;
        }
    }
    if (!entry.own.has_value() && by.x == 0 && by.y == 0 && by.z == 0) {
        return;
    }
    m3Body_SetTransform(physics,
                        entry.body,
                        m3Pos3{entry.ridden.x + static_cast<double>(by.x),
                               entry.ridden.y + static_cast<double>(by.y),
                               entry.ridden.z + static_cast<double>(by.z)},
                        m3Body_GetRotation(physics, entry.body));
}

} // namespace rawframe::physics3d
