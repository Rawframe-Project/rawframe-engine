#include "joints.h"

#include "rawframe/physics/joint.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>
#include <utility>

namespace rawframe::physics3d {

namespace {

/// A joint's axis in a body's frame, of finite numbers: unit, all noughts as
/// +z.
[[nodiscard]] m3Vec3 jointAxis(float x, float y, float z) noexcept {
    const double kLength = std::sqrt((double{x} * x) + (double{y} * y) + (double{z} * z));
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
constexpr auto kReals =
    std::to_array<physics::JointNumber<Joint3D, float>>({{"anchorAX", &Joint3D::anchorAX},
                                                         {"anchorAY", &Joint3D::anchorAY},
                                                         {"anchorAZ", &Joint3D::anchorAZ},
                                                         {"anchorBX", &Joint3D::anchorBX},
                                                         {"anchorBY", &Joint3D::anchorBY},
                                                         {"anchorBZ", &Joint3D::anchorBZ},
                                                         {"axisAX", &Joint3D::axisAX},
                                                         {"axisAY", &Joint3D::axisAY},
                                                         {"axisAZ", &Joint3D::axisAZ},
                                                         {"axisBX", &Joint3D::axisBX},
                                                         {"axisBY", &Joint3D::axisBY},
                                                         {"axisBZ", &Joint3D::axisBZ},
                                                         {"linearLowerX", &Joint3D::linearLowerX},
                                                         {"linearLowerY", &Joint3D::linearLowerY},
                                                         {"linearLowerZ", &Joint3D::linearLowerZ},
                                                         {"linearUpperX", &Joint3D::linearUpperX},
                                                         {"linearUpperY", &Joint3D::linearUpperY},
                                                         {"linearUpperZ", &Joint3D::linearUpperZ},
                                                         {"angularLowerX", &Joint3D::angularLowerX},
                                                         {"angularLowerY", &Joint3D::angularLowerY},
                                                         {"angularLowerZ", &Joint3D::angularLowerZ},
                                                         {"angularUpperX", &Joint3D::angularUpperX},
                                                         {"angularUpperY", &Joint3D::angularUpperY},
                                                         {"angularUpperZ", &Joint3D::angularUpperZ},
                                                         {"motorSpeed", &Joint3D::motorSpeed},
                                                         {"motorEffort", &Joint3D::motorEffort},
                                                         {"breakForce", &Joint3D::breakForce},
                                                         {"breakTorque", &Joint3D::breakTorque},
                                                         {"minLength", &Joint3D::minLength},
                                                         {"maxLength", &Joint3D::maxLength},
                                                         {"springHertz", &Joint3D::springHertz},
                                                         {"springDampingRatio", &Joint3D::springDampingRatio},
                                                         {"springLength", &Joint3D::springLength},
                                                         {"ratio", &Joint3D::ratio}});
constexpr auto kWides = std::to_array<physics::JointNumber<Joint3D, double>>({{"groundAX", &Joint3D::groundAX},
                                                                              {"groundAY", &Joint3D::groundAY},
                                                                              {"groundAZ", &Joint3D::groundAZ},
                                                                              {"groundBX", &Joint3D::groundBX},
                                                                              {"groundBY", &Joint3D::groundBY},
                                                                              {"groundBZ", &Joint3D::groundBZ}});

/// What of a joint is at fault whichever bodies it holds: a number that is not
/// finite, also where its kind does not read it, or a choice there is none of.
std::optional<physics::JointFault> faultOf(const Joint3D& joint) noexcept {
    for (const std::string_view kField : {physics::notFinite(joint, kReals), physics::notFinite(joint, kWides)}) {
        if (!kField.empty()) {
            return physics::JointFault{.why = "it is not a finite number", .field = kField};
        }
    }
    constexpr auto kLast = static_cast<std::uint8_t>(physics::JointAxis::Limited);
    for (const auto& [kField, kWrong] : std::to_array<std::pair<std::string_view, bool>>(
             {{"linearX", joint.linearX > kLast},
              {"linearY", joint.linearY > kLast},
              {"linearZ", joint.linearZ > kLast},
              {"angularX", joint.angularX > kLast},
              {"angularY", joint.angularY > kLast},
              {"angularZ", joint.angularZ > kLast},
              {"motor", joint.motor > 6},
              {"kind", joint.kind > static_cast<std::uint8_t>(physics::JointKind::Gear)},
              {"breakForce", joint.breakForce < 0},
              {"breakTorque", joint.breakTorque < 0}})) {
        if (kWrong) {
            return physics::JointFault{.why = "it is out of range", .field = kField};
        }
    }
    return std::nullopt;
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
                               [&](const physics::JointNumber<Joint3D, double>& each) {
                                   return std::bit_cast<std::uint64_t>(left.*each.field) ==
                                          std::bit_cast<std::uint64_t>(right.*each.field);
                               }) &&
           std::ranges::all_of(kReals,
                               [&](const physics::JointNumber<Joint3D, float>& each) {
                                   return std::bit_cast<std::uint32_t>(left.*each.field) ==
                                          std::bit_cast<std::uint32_t>(right.*each.field);
                               }) &&
           std::ranges::all_of(kBytes, [&](std::uint8_t Joint3D::* field) {
               return left.*field == right.*field;
           });
}

std::expected<m3JointId, physics::JointFault>
makeJoint(m3World* physics, const Joint3D& joint, m3BodyId a, m3BodyId b) noexcept {
    if (const auto kFault = faultOf(joint); kFault.has_value()) {
        return std::unexpected{*kFault};
    }
    const std::array<std::uint8_t, 6> kModes = {
        joint.linearX, joint.linearY, joint.linearZ, joint.angularX, joint.angularY, joint.angularZ};
    const m3Vec3 kAxisA = jointAxis(joint.axisAX, joint.axisAY, joint.axisAZ);
    const m3Vec3 kAxisB = jointAxis(joint.axisBX, joint.axisBY, joint.axisBZ);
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
            definition.localAxisA = kAxisA;
            definition.localAxisB = kAxisB;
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
            definition.localAxisA = kAxisA;
            definition.localAxisB = kAxisB;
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
        definition.localAxisA = kAxisA;
        definition.localAxisB = kAxisB;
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
        definition.localAxisA = kAxisA;
        definition.localSpinAxisB = kAxisB;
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
        definition.localAxisA = kAxisA;
        definition.localAxisB = kAxisB;
        definition.ratio = joint.ratio;
        definition.enableConnectedCollision = joint.collideConnected;
        outcome = m3CreateGearJoint(physics, &definition, &made);
        break;
    }
    }
    if (outcome != m3_success) {
        return std::unexpected{physics::JointFault{
            .why = outcome == m3_errorCapacity
                       ? physics::kNoRoomForJoint
                       : "one body at both its ends or no dynamic one, limits, a motor, a spring or a ratio that do "
                         "not go together, or an anchor too far from a body for its size",
            .field = {},
            .noRoom = outcome == m3_errorCapacity}};
    }
    return made;
}

} // namespace rawframe::physics3d
