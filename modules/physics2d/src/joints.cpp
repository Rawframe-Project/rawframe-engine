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

namespace rawframe::physics2d {

namespace {

/// A Joint2D's fields that hold a number.
constexpr auto kReals =
    std::to_array<physics::JointNumber<Joint2D, float>>({{"anchorAX", &Joint2D::anchorAX},
                                                         {"anchorAY", &Joint2D::anchorAY},
                                                         {"anchorBX", &Joint2D::anchorBX},
                                                         {"anchorBY", &Joint2D::anchorBY},
                                                         {"axisX", &Joint2D::axisX},
                                                         {"axisY", &Joint2D::axisY},
                                                         {"linearLowerX", &Joint2D::linearLowerX},
                                                         {"linearLowerY", &Joint2D::linearLowerY},
                                                         {"linearUpperX", &Joint2D::linearUpperX},
                                                         {"linearUpperY", &Joint2D::linearUpperY},
                                                         {"angularLower", &Joint2D::angularLower},
                                                         {"angularUpper", &Joint2D::angularUpper},
                                                         {"motorSpeed", &Joint2D::motorSpeed},
                                                         {"motorEffort", &Joint2D::motorEffort},
                                                         {"breakForce", &Joint2D::breakForce},
                                                         {"breakTorque", &Joint2D::breakTorque},
                                                         {"minLength", &Joint2D::minLength},
                                                         {"maxLength", &Joint2D::maxLength},
                                                         {"springHertz", &Joint2D::springHertz},
                                                         {"springDampingRatio", &Joint2D::springDampingRatio},
                                                         {"springLength", &Joint2D::springLength},
                                                         {"ratio", &Joint2D::ratio}});
constexpr auto kWides = std::to_array<physics::JointNumber<Joint2D, double>>({{"groundAX", &Joint2D::groundAX},
                                                                              {"groundAY", &Joint2D::groundAY},
                                                                              {"groundBX", &Joint2D::groundBX},
                                                                              {"groundBY", &Joint2D::groundBY}});

/// What of a joint is at fault whichever bodies it holds: a number that is not
/// finite, also where its kind does not read it, or a choice there is none of.
std::optional<physics::JointFault> faultOf(const Joint2D& joint) noexcept {
    for (const std::string_view kField : {physics::notFinite(joint, kReals), physics::notFinite(joint, kWides)}) {
        if (!kField.empty()) {
            return physics::JointFault{.why = "it is not a finite number", .field = kField};
        }
    }
    constexpr auto kLast = static_cast<std::uint8_t>(physics::JointAxis::Limited);
    for (const auto& [kField, kWrong] : std::to_array<std::pair<std::string_view, bool>>(
             {{"linearX", joint.linearX > kLast},
              {"linearY", joint.linearY > kLast},
              {"angular", joint.angular > kLast},
              {"motor", joint.motor > 3},
              {"kind", joint.kind > static_cast<std::uint8_t>(physics::JointKind::Gear)},
              {"motorEffort", joint.motorEffort < 0},
              {"breakForce", joint.breakForce < 0},
              {"breakTorque", joint.breakTorque < 0}})) {
        if (kWrong) {
            return physics::JointFault{.why = "it is out of range", .field = kField};
        }
    }
    return std::nullopt;
}

/// The Maul2D joint a sound Joint2D is; the null joint for what Maul2D refuses.
m2JointId joined(m2World* physics, const Joint2D& joint, m2BodyId a, m2BodyId b) noexcept {
    constexpr auto kLocked = static_cast<std::uint8_t>(physics::JointAxis::Locked);
    constexpr auto kFree = static_cast<std::uint8_t>(physics::JointAxis::Free);
    constexpr auto kLimited = static_cast<std::uint8_t>(physics::JointAxis::Limited);
    const double kLength = std::sqrt((double{joint.axisX} * joint.axisX) + (double{joint.axisY} * joint.axisY));
    const m2Vec2 kAxis =
        kLength == 0 ? m2Vec2{1, 0}
                     : m2Vec2{static_cast<float>(joint.axisX / kLength), static_cast<float>(joint.axisY / kLength)};
    const m2Vec2 kAnchorA{joint.anchorAX, joint.anchorAY};
    const m2Vec2 kAnchorB{joint.anchorBX, joint.anchorBY};
    m2JointId made{};
    switch (static_cast<physics::JointKind>(joint.kind)) {
    case physics::JointKind::Generic:
        break;
    case physics::JointKind::Distance: {
        // A rod (no spring, the two lengths equal) is rigid at its length; a
        // rope or a spring keeps to the range and pulls with the spring.
        m2DistanceJointDef definition = m2DefaultDistanceJointDef();
        definition.bodyIdA = a;
        definition.bodyIdB = b;
        definition.localAnchorA = kAnchorA;
        definition.localAnchorB = kAnchorB;
        const bool kRod = !(joint.springHertz > 0) && joint.minLength == joint.maxLength;
        definition.length = joint.springLength > 0 && !kRod ? joint.springLength : joint.maxLength;
        definition.minLength = joint.minLength;
        definition.maxLength = joint.maxLength;
        definition.enableSpring = !kRod;
        definition.springHertz = joint.springHertz;
        definition.springDampingRatio = joint.springDampingRatio;
        definition.enableConnectedCollision = joint.collideConnected;
        return m2CreateDistanceJoint(physics, &definition, &made) == m2_success ? made : m2JointId{};
    }
    case physics::JointKind::Wheel: {
        m2WheelJointDef definition = m2DefaultWheelJointDef();
        definition.bodyIdA = a;
        definition.bodyIdB = b;
        definition.localAnchorA = kAnchorA;
        definition.localAnchorB = kAnchorB;
        definition.localAxisA = kAxis;
        definition.enableSpring = joint.springHertz > 0;
        definition.springHertz = joint.springHertz;
        definition.springDampingRatio = joint.springDampingRatio;
        definition.enableLimit = joint.minLength < joint.maxLength;
        definition.lowerTranslation = joint.minLength;
        definition.upperTranslation = joint.maxLength;
        definition.enableMotor = joint.motor != 0;
        definition.motorSpeed = joint.motorSpeed;
        definition.maxMotorEffort = joint.motorEffort;
        definition.enableConnectedCollision = joint.collideConnected;
        return m2CreateWheelJoint(physics, &definition, &made) == m2_success ? made : m2JointId{};
    }
    case physics::JointKind::Pulley: {
        m2PulleyJointDef definition = m2DefaultPulleyJointDef();
        definition.bodyIdA = a;
        definition.bodyIdB = b;
        definition.groundAnchorA = m2Pos2{joint.groundAX, joint.groundAY};
        definition.groundAnchorB = m2Pos2{joint.groundBX, joint.groundBY};
        definition.localAnchorA = kAnchorA;
        definition.localAnchorB = kAnchorB;
        definition.ratio = joint.ratio;
        definition.enableConnectedCollision = joint.collideConnected;
        return m2CreatePulleyJoint(physics, &definition, &made) == m2_success ? made : m2JointId{};
    }
    case physics::JointKind::Gear: {
        m2GearJointDef definition = m2DefaultGearJointDef();
        definition.bodyIdA = a;
        definition.bodyIdB = b;
        definition.ratio = joint.ratio;
        definition.enableConnectedCollision = joint.collideConnected;
        return m2CreateGearJoint(physics, &definition, &made) == m2_success ? made : m2JointId{};
    }
    default:
        return m2JointId{};
    }
    const bool kLinearLocked = joint.linearX == kLocked && joint.linearY == kLocked;
    if (kLinearLocked && joint.angular == kLocked && joint.motor == 0) {
        m2WeldJointDef definition = m2DefaultWeldJointDef();
        definition.bodyIdA = a;
        definition.bodyIdB = b;
        definition.localAnchorA = kAnchorA;
        definition.localAnchorB = kAnchorB;
        definition.enableConnectedCollision = joint.collideConnected;
        return m2CreateWeldJoint(physics, &definition, &made) == m2_success ? made : m2JointId{};
    }
    if (kLinearLocked && joint.angular != kLocked && (joint.motor == 0 || joint.motor == 3)) {
        m2RevoluteJointDef definition = m2DefaultRevoluteJointDef();
        definition.bodyIdA = a;
        definition.bodyIdB = b;
        definition.localAnchorA = kAnchorA;
        definition.localAnchorB = kAnchorB;
        definition.enableLimit = joint.angular == kLimited;
        definition.lowerAngle = joint.angularLower;
        definition.upperAngle = joint.angularUpper;
        definition.enableSpring = joint.springHertz > 0;
        definition.springHertz = joint.springHertz;
        definition.springDampingRatio = joint.springDampingRatio;
        definition.enableMotor = joint.motor == 3;
        definition.motorSpeed = joint.motorSpeed;
        definition.maxMotorEffort = joint.motorEffort;
        definition.enableConnectedCollision = joint.collideConnected;
        return m2CreateRevoluteJoint(physics, &definition, &made) == m2_success ? made : m2JointId{};
    }
    const bool kAlongX = joint.linearX != kLocked && joint.linearY == kLocked;
    const bool kAlongY = joint.linearY != kLocked && joint.linearX == kLocked;
    if ((kAlongX || kAlongY) && joint.angular == kLocked && (joint.motor == 0 || joint.motor == (kAlongX ? 1 : 2))) {
        m2PrismaticJointDef definition = m2DefaultPrismaticJointDef();
        definition.bodyIdA = a;
        definition.bodyIdB = b;
        definition.localAnchorA = kAnchorA;
        definition.localAnchorB = kAnchorB;
        definition.localAxisA = kAlongX ? kAxis : m2Vec2{-kAxis.y, kAxis.x};
        definition.enableLimit = (kAlongX ? joint.linearX : joint.linearY) == kLimited;
        definition.lowerTranslation = kAlongX ? joint.linearLowerX : joint.linearLowerY;
        definition.upperTranslation = kAlongX ? joint.linearUpperX : joint.linearUpperY;
        definition.enableSpring = joint.springHertz > 0;
        definition.springHertz = joint.springHertz;
        definition.springDampingRatio = joint.springDampingRatio;
        definition.enableMotor = joint.motor != 0;
        definition.motorSpeed = joint.motorSpeed;
        definition.maxMotorEffort = joint.motorEffort;
        definition.enableConnectedCollision = joint.collideConnected;
        return m2CreatePrismaticJoint(physics, &definition, &made) == m2_success ? made : m2JointId{};
    }
    if (joint.linearX == kFree && joint.linearY == kFree && joint.angular == kFree && joint.motor == 0 &&
        !joint.collideConnected) {
        // Nothing held: the pair only stops colliding.
        m2FilterJointDef definition = m2DefaultFilterJointDef();
        definition.bodyIdA = a;
        definition.bodyIdB = b;
        return m2CreateFilterJoint(physics, &definition, &made) == m2_success ? made : m2JointId{};
    }
    return m2JointId{};
}

} // namespace

[[nodiscard]] bool same(const Joint2D& left, const Joint2D& right) noexcept {
    constexpr std::array kBytes = {
        &Joint2D::linearX, &Joint2D::linearY, &Joint2D::angular, &Joint2D::motor, &Joint2D::kind};
    return left.a == right.a && left.b == right.b && left.collideConnected == right.collideConnected &&
           left.broken == right.broken &&
           std::ranges::all_of(kWides,
                               [&](const physics::JointNumber<Joint2D, double>& each) {
                                   return std::bit_cast<std::uint64_t>(left.*each.field) ==
                                          std::bit_cast<std::uint64_t>(right.*each.field);
                               }) &&
           std::ranges::all_of(kReals,
                               [&](const physics::JointNumber<Joint2D, float>& each) {
                                   return std::bit_cast<std::uint32_t>(left.*each.field) ==
                                          std::bit_cast<std::uint32_t>(right.*each.field);
                               }) &&
           std::ranges::all_of(kBytes, [&](std::uint8_t Joint2D::* field) {
               return left.*field == right.*field;
           });
}

std::expected<m2JointId, physics::JointFault>
makeJoint(m2World* physics, const Joint2D& joint, m2BodyId a, m2BodyId b) noexcept {
    if (const auto kFault = faultOf(joint); kFault.has_value()) {
        return std::unexpected{*kFault};
    }
    const m2JointId kMade = joined(physics, joint, a, b);
    if (kMade.index1 == 0) {
        return std::unexpected{physics::JointFault{
            .why =
                "one body at both its ends or no dynamic one, axes that move in no way a 2D joint does, or limits, a "
                "motor, a spring or a ratio that do not go together",
            .field = {}}};
    }
    return kMade;
}

} // namespace rawframe::physics2d
