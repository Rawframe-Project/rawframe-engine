#include "joints.h"

#include "rawframe/physics/joint.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <optional>

namespace rawframe::physics3d {

namespace {

/// A joint's axis in a body's frame: unit, all noughts as +z; none for one
/// that is not finite.
[[nodiscard]] std::optional<m3Vec3> jointAxis(float x, float y, float z) noexcept {
    const double kLength = std::sqrt((double{x} * x) + (double{y} * y) + (double{z} * z));
    if (!std::isfinite(kLength)) {
        return std::nullopt;
    }
    if (kLength == 0) {
        return m3Vec3{0, 0, 1};
    }
    return m3Vec3{static_cast<float>(x / kLength), static_cast<float>(y / kLength), static_cast<float>(z / kLength)};
}

/// The joint's one spring on each axis Maul3D lets carry one: every
/// linear axis not locked, pulled to `springLength` along it, and one
/// angular axis, pulled back to the joint frames meeting. That one is the
/// limited angular axis if there is one, else the one free axis of a
/// hinge, else, all three free, the twist about the joint's axis.
void spring(m3GenericJointDef& definition, const std::array<std::uint8_t, 6>& modes, const Joint3D& joint) noexcept {
    constexpr auto kLocked = static_cast<std::uint8_t>(physics::JointAxis::Locked);
    constexpr auto kLimited = static_cast<std::uint8_t>(physics::JointAxis::Limited);
    for (std::size_t axis = 0; axis < 3; ++axis) {
        if (modes[axis] != kLocked) {
            definition.enableLinearSpring[axis] = true;
            definition.linearSpringHertz[axis] = joint.springHertz;
            definition.linearSpringDampingRatio[axis] = joint.springDampingRatio;
            definition.linearTarget[axis] = joint.springLength;
        }
    }
    std::size_t free = 0;
    std::optional<std::size_t> sprung;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        if (modes[3 + axis] == kLimited) {
            sprung = axis;
        }
        free += modes[3 + axis] != kLocked ? 1 : 0;
    }
    if (!sprung.has_value() && free == 1) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            if (modes[3 + axis] != kLocked) {
                sprung = axis;
            }
        }
    }
    if (!sprung.has_value() && free == 3) {
        sprung = 2;
    }
    if (sprung.has_value()) {
        definition.enableAngularSpring[*sprung] = true;
        definition.angularSpringHertz[*sprung] = joint.springHertz;
        definition.angularSpringDampingRatio[*sprung] = joint.springDampingRatio;
    }
}

/// What a joint of six axes is where it only holds two points together: a ball,
/// its twist about the joint's axis free or limited, or a hinge about that axis.
enum class Plain : std::uint8_t {
    No,
    Ball,
    Hinge
};

Plain plainOf(const std::array<std::uint8_t, 6>& modes, const Joint3D& joint) noexcept {
    constexpr auto kLocked = static_cast<std::uint8_t>(physics::JointAxis::Locked);
    constexpr auto kFree = static_cast<std::uint8_t>(physics::JointAxis::Free);
    if (joint.motor != 0 || joint.springHertz > 0 || modes[0] != kLocked || modes[1] != kLocked ||
        modes[2] != kLocked || modes[3] != modes[4] || modes[5] == kLocked) {
        return Plain::No;
    }
    return modes[3] == kFree ? Plain::Ball : modes[3] == kLocked ? Plain::Hinge : Plain::No;
}

/// A Joint3D's fields that hold a number.
constexpr std::array kReals = {
    &Joint3D::anchorAX,      &Joint3D::anchorAY,      &Joint3D::anchorAZ,      &Joint3D::anchorBX,
    &Joint3D::anchorBY,      &Joint3D::anchorBZ,      &Joint3D::axisAX,        &Joint3D::axisAY,
    &Joint3D::axisAZ,        &Joint3D::axisBX,        &Joint3D::axisBY,        &Joint3D::axisBZ,
    &Joint3D::linearLowerX,  &Joint3D::linearLowerY,  &Joint3D::linearLowerZ,  &Joint3D::linearUpperX,
    &Joint3D::linearUpperY,  &Joint3D::linearUpperZ,  &Joint3D::angularLowerX, &Joint3D::angularLowerY,
    &Joint3D::angularLowerZ, &Joint3D::angularUpperX, &Joint3D::angularUpperY, &Joint3D::angularUpperZ,
    &Joint3D::motorSpeed,    &Joint3D::motorEffort,   &Joint3D::breakForce,    &Joint3D::breakTorque,
    &Joint3D::minLength,     &Joint3D::maxLength,     &Joint3D::springHertz,   &Joint3D::springDampingRatio,
    &Joint3D::springLength,  &Joint3D::ratio};
constexpr std::array kWides = {&Joint3D::groundAX,
                               &Joint3D::groundAY,
                               &Joint3D::groundAZ,
                               &Joint3D::groundBX,
                               &Joint3D::groundBY,
                               &Joint3D::groundBZ};

/// Whether every number of it is one, those its kind does not read too: what
/// a game got wrong is told whichever joint it is made as.
bool finite(const Joint3D& joint) noexcept {
    const auto kFinite = [&](auto field) {
        return std::isfinite(joint.*field);
    };
    return std::ranges::all_of(kReals, kFinite) && std::ranges::all_of(kWides, kFinite);
}

} // namespace

/// Field by field, for the padding a Joint3D may have.
bool same(const Joint3D& left, const Joint3D& right) noexcept {
    constexpr std::array kBytes = {&Joint3D::linearX,
                                   &Joint3D::linearY,
                                   &Joint3D::linearZ,
                                   &Joint3D::angularX,
                                   &Joint3D::angularY,
                                   &Joint3D::angularZ,
                                   &Joint3D::motor,
                                   &Joint3D::kind};
    return left.a == right.a && left.b == right.b && left.collideConnected == right.collideConnected &&
           left.broken == right.broken &&
           std::ranges::all_of(kWides,
                               [&](double Joint3D::* field) {
                                   return std::bit_cast<std::uint64_t>(left.*field) ==
                                          std::bit_cast<std::uint64_t>(right.*field);
                               }) &&
           std::ranges::all_of(kReals,
                               [&](float Joint3D::* field) {
                                   return std::bit_cast<std::uint32_t>(left.*field) ==
                                          std::bit_cast<std::uint32_t>(right.*field);
                               }) &&
           std::ranges::all_of(kBytes, [&](std::uint8_t Joint3D::* field) {
               return left.*field == right.*field;
           });
}

/// Makes the Maul3D joint a Joint3D is, of its kind, between two bodies;
/// none for values out of range and for what Maul3D refuses (a limit's
/// order, the angular contract, a motor on a locked axis, a ratio or a
/// spring out of range).
std::optional<m3JointId> makeJoint(m3World* physics, const Joint3D& joint, m3BodyId a, m3BodyId b) noexcept {
    const auto kAxisA = jointAxis(joint.axisAX, joint.axisAY, joint.axisAZ);
    const auto kAxisB = jointAxis(joint.axisBX, joint.axisBY, joint.axisBZ);
    const std::array<std::uint8_t, 6> kModes = {
        joint.linearX, joint.linearY, joint.linearZ, joint.angularX, joint.angularY, joint.angularZ};
    if (!finite(joint) || !kAxisA || !kAxisB || joint.motor > 6 || joint.breakForce < 0 || joint.breakTorque < 0 ||
        std::ranges::any_of(
            kModes,
            [](std::uint8_t mode) {
                return mode > static_cast<std::uint8_t>(physics::JointAxis::Limited);
            })) {
        return std::nullopt;
    }
    const m3Vec3 kAnchorA{joint.anchorAX, joint.anchorAY, joint.anchorAZ};
    const m3Vec3 kAnchorB{joint.anchorBX, joint.anchorBY, joint.anchorBZ};
    const bool kSprung = joint.springHertz > 0;
    m3JointId made{};
    m3Result outcome = m3_errorInvalid;
    switch (static_cast<physics::JointKind>(joint.kind)) {
    case physics::JointKind::Generic: {
        // Maul3D solves its balls and hinges many at a time, and joints of six
        // axes one by one; both count their angle from the same frames.
        const Plain kPlain = plainOf(kModes, joint);
        const bool kTurnLimited = joint.angularZ == static_cast<std::uint8_t>(physics::JointAxis::Limited);
        const float kLowest = kTurnLimited ? joint.angularLowerZ : 0;
        const float kHighest = kTurnLimited ? joint.angularUpperZ : 0;
        if (kPlain == Plain::Ball) {
            m3SphericalJointDef definition = m3DefaultSphericalJointDef();
            definition.bodyIdA = a;
            definition.bodyIdB = b;
            definition.localAnchorA = kAnchorA;
            definition.localAnchorB = kAnchorB;
            definition.localAxisA = *kAxisA;
            definition.localAxisB = *kAxisB;
            definition.enableLimit = kTurnLimited;
            definition.lowerTwist = kLowest;
            definition.upperTwist = kHighest;
            definition.enableConnectedCollision = joint.collideConnected;
            outcome = m3CreateSphericalJoint(physics, &definition, &made);
            break;
        }
        if (kPlain == Plain::Hinge) {
            m3RevoluteJointDef definition = m3DefaultRevoluteJointDef();
            definition.bodyIdA = a;
            definition.bodyIdB = b;
            definition.localAnchorA = kAnchorA;
            definition.localAnchorB = kAnchorB;
            definition.localAxisA = *kAxisA;
            definition.localAxisB = *kAxisB;
            definition.enableLimit = kTurnLimited;
            definition.lowerAngle = kLowest;
            definition.upperAngle = kHighest;
            definition.enableConnectedCollision = joint.collideConnected;
            outcome = m3CreateRevoluteJoint(physics, &definition, &made);
            break;
        }
        m3GenericJointDef definition = m3DefaultGenericJointDef();
        definition.bodyIdA = a;
        definition.bodyIdB = b;
        definition.localAnchorA = kAnchorA;
        definition.localAnchorB = kAnchorB;
        definition.localAxisA = *kAxisA;
        definition.localAxisB = *kAxisB;
        // The modes are Maul3D's own numbers: locked, free, limited.
        for (std::size_t axis = 0; axis < 3; ++axis) {
            definition.linearModes[axis] = kModes[axis];
            definition.angularModes[axis] = kModes[3 + axis];
        }
        definition.linearLower[0] = joint.linearLowerX;
        definition.linearLower[1] = joint.linearLowerY;
        definition.linearLower[2] = joint.linearLowerZ;
        definition.linearUpper[0] = joint.linearUpperX;
        definition.linearUpper[1] = joint.linearUpperY;
        definition.linearUpper[2] = joint.linearUpperZ;
        definition.angularLower[0] = joint.angularLowerX;
        definition.angularLower[1] = joint.angularLowerY;
        definition.angularLower[2] = joint.angularLowerZ;
        definition.angularUpper[0] = joint.angularUpperX;
        definition.angularUpper[1] = joint.angularUpperY;
        definition.angularUpper[2] = joint.angularUpperZ;
        definition.motorAxis =
            joint.motor == 0 ? std::uint8_t{M3_GENERIC_NO_MOTOR} : static_cast<std::uint8_t>(joint.motor - 1);
        definition.enableMotor = joint.motor != 0;
        definition.motorSpeed = joint.motorSpeed;
        definition.maxMotorEffort = joint.motorEffort;
        definition.enableConnectedCollision = joint.collideConnected;
        if (kSprung) {
            spring(definition, kModes, joint);
        }
        outcome = m3CreateGenericJoint(physics, &definition, &made);
        break;
    }
    case physics::JointKind::Distance: {
        // The range always, and a spring toward its length inside it.
        m3DistanceJointDef definition = m3DefaultDistanceJointDef();
        definition.bodyIdA = a;
        definition.bodyIdB = b;
        definition.localAnchorA = kAnchorA;
        definition.localAnchorB = kAnchorB;
        definition.minLength = joint.minLength;
        definition.maxLength = joint.maxLength;
        definition.length = kSprung ? joint.springLength : joint.maxLength;
        definition.enableSpring = kSprung;
        definition.springHertz = joint.springHertz;
        definition.springDampingRatio = joint.springDampingRatio;
        definition.enableConnectedCollision = joint.collideConnected;
        outcome = m3CreateDistanceJoint(physics, &definition, &made);
        break;
    }
    case physics::JointKind::Wheel: {
        // The suspension along axis A on a spring back toward where it was
        // made, as Maul2D's wheel rests; the spin about axis B, driven by
        // the motor.
        m3WheelJointDef definition = m3DefaultWheelJointDef();
        definition.bodyIdA = a;
        definition.bodyIdB = b;
        definition.localAnchorA = kAnchorA;
        definition.localAnchorB = kAnchorB;
        definition.localAxisA = *kAxisA;
        definition.localSpinAxisB = *kAxisB;
        definition.enableSpring = kSprung;
        definition.springHertz = joint.springHertz;
        definition.springDampingRatio = joint.springDampingRatio;
        definition.enableLimit = joint.minLength < joint.maxLength;
        definition.lowerTranslation = joint.minLength;
        definition.upperTranslation = joint.maxLength;
        definition.enableMotor = joint.motor != 0;
        definition.motorSpeed = joint.motorSpeed;
        definition.maxMotorEffort = joint.motorEffort;
        definition.enableConnectedCollision = joint.collideConnected;
        outcome = m3CreateWheelJoint(physics, &definition, &made);
        break;
    }
    case physics::JointKind::Pulley: {
        m3PulleyJointDef definition = m3DefaultPulleyJointDef();
        definition.bodyIdA = a;
        definition.bodyIdB = b;
        definition.localAnchorA = kAnchorA;
        definition.localAnchorB = kAnchorB;
        definition.groundAnchorA = m3Pos3{joint.groundAX, joint.groundAY, joint.groundAZ};
        definition.groundAnchorB = m3Pos3{joint.groundBX, joint.groundBY, joint.groundBZ};
        definition.ratio = joint.ratio;
        definition.enableConnectedCollision = joint.collideConnected;
        outcome = m3CreatePulleyJoint(physics, &definition, &made);
        break;
    }
    case physics::JointKind::Gear: {
        m3GearJointDef definition = m3DefaultGearJointDef();
        definition.bodyIdA = a;
        definition.bodyIdB = b;
        definition.localAxisA = *kAxisA;
        definition.localAxisB = *kAxisB;
        definition.ratio = joint.ratio;
        definition.enableConnectedCollision = joint.collideConnected;
        outcome = m3CreateGearJoint(physics, &definition, &made);
        break;
    }
    default:
        return std::nullopt;
    }
    if (outcome != m3_success) {
        return std::nullopt;
    }
    return made;
}

} // namespace rawframe::physics3d
