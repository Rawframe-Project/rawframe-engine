#include "rawframe/physics3d/components.h"

#include <array>

namespace rawframe::physics3d {

namespace {

using schema::ComponentField;
using schema::ComponentLayout;
using schema::FieldType;

constexpr std::array<ComponentField, 15> kBodyFields = {{
    {"motion", offsetof(Body3D, motion), FieldType::U8},
    {"shape", offsetof(Body3D, shape), FieldType::U8},
    {"fixedRotation", offsetof(Body3D, fixedRotation), FieldType::Bool},
    {"bullet", offsetof(Body3D, bullet), FieldType::Bool},
    {"sensor", offsetof(Body3D, sensor), FieldType::Bool},
    {"dominance", offsetof(Body3D, dominance), FieldType::I8},
    {"collisionClass", offsetof(Body3D, collisionClass), FieldType::U64},
    {"width", offsetof(Body3D, width), FieldType::F32},
    {"height", offsetof(Body3D, height), FieldType::F32},
    {"depth", offsetof(Body3D, depth), FieldType::F32},
    {"density", offsetof(Body3D, density), FieldType::F32},
    {"friction", offsetof(Body3D, friction), FieldType::F32},
    {"restitution", offsetof(Body3D, restitution), FieldType::F32},
    {"linearDamping", offsetof(Body3D, linearDamping), FieldType::F32},
    {"angularDamping", offsetof(Body3D, angularDamping), FieldType::F32},
}};

constexpr std::array<ComponentField, 7> kPoseFields = {{
    {"x", offsetof(Pose3D, x), FieldType::F64},
    {"y", offsetof(Pose3D, y), FieldType::F64},
    {"z", offsetof(Pose3D, z), FieldType::F64},
    {"qx", offsetof(Pose3D, qx), FieldType::F32},
    {"qy", offsetof(Pose3D, qy), FieldType::F32},
    {"qz", offsetof(Pose3D, qz), FieldType::F32},
    {"qw", offsetof(Pose3D, qw), FieldType::F32},
}};

constexpr std::array<ComponentField, 8> kTargetFields = {{
    {"x", offsetof(Target3D, x), FieldType::F64},
    {"y", offsetof(Target3D, y), FieldType::F64},
    {"z", offsetof(Target3D, z), FieldType::F64},
    {"qx", offsetof(Target3D, qx), FieldType::F32},
    {"qy", offsetof(Target3D, qy), FieldType::F32},
    {"qz", offsetof(Target3D, qz), FieldType::F32},
    {"qw", offsetof(Target3D, qw), FieldType::F32},
    {"set", offsetof(Target3D, set), FieldType::Bool},
}};

template <typename T>
constexpr std::array<ComponentField, 6> kMotionFields = {{
    {"x", offsetof(T, x), FieldType::F32},
    {"y", offsetof(T, y), FieldType::F32},
    {"z", offsetof(T, z), FieldType::F32},
    {"angularX", offsetof(T, angularX), FieldType::F32},
    {"angularY", offsetof(T, angularY), FieldType::F32},
    {"angularZ", offsetof(T, angularZ), FieldType::F32},
}};

constexpr std::array<ComponentField, 14> kContactFields = {{
    {"touching", offsetof(Contact3D, touching), FieldType::U32},
    {"began", offsetof(Contact3D, began), FieldType::U32},
    {"ended", offsetof(Contact3D, ended), FieldType::U32},
    {"overlapping", offsetof(Contact3D, overlapping), FieldType::U32},
    {"entered", offsetof(Contact3D, entered), FieldType::U32},
    {"exited", offsetof(Contact3D, exited), FieldType::U32},
    {"hit.slot", offsetof(Contact3D, hit) + offsetof(world::EntityHandle, slot), FieldType::U32},
    {"hit.generation", offsetof(Contact3D, hit) + offsetof(world::EntityHandle, generation), FieldType::U32},
    {"hitSpeed", offsetof(Contact3D, hitSpeed), FieldType::F32},
    {"hitNormalX", offsetof(Contact3D, hitNormalX), FieldType::F32},
    {"hitNormalY", offsetof(Contact3D, hitNormalY), FieldType::F32},
    {"hitNormalZ", offsetof(Contact3D, hitNormalZ), FieldType::F32},
    {"visitor.slot", offsetof(Contact3D, visitor) + offsetof(world::EntityHandle, slot), FieldType::U32},
    {"visitor.generation", offsetof(Contact3D, visitor) + offsetof(world::EntityHandle, generation), FieldType::U32},
}};

constexpr std::array<ComponentField, 13> kRayHitFields = {{
    {"hit", offsetof(RayHit3D, hit), FieldType::Bool},
    {"inside", offsetof(RayHit3D, inside), FieldType::Bool},
    {"discontinuous", offsetof(RayHit3D, discontinuous), FieldType::Bool},
    {"entity.slot", offsetof(RayHit3D, entity) + offsetof(world::EntityHandle, slot), FieldType::U32},
    {"entity.generation", offsetof(RayHit3D, entity) + offsetof(world::EntityHandle, generation), FieldType::U32},
    {"x", offsetof(RayHit3D, x), FieldType::F64},
    {"y", offsetof(RayHit3D, y), FieldType::F64},
    {"z", offsetof(RayHit3D, z), FieldType::F64},
    {"normalX", offsetof(RayHit3D, normalX), FieldType::F32},
    {"normalY", offsetof(RayHit3D, normalY), FieldType::F32},
    {"normalZ", offsetof(RayHit3D, normalZ), FieldType::F32},
    {"fraction", offsetof(RayHit3D, fraction), FieldType::F32},
    {"material", offsetof(RayHit3D, material), FieldType::U64},
}};

constexpr std::array<ComponentField, 3> kOverlapFields = {{
    {"count", offsetof(Overlap3D, count), FieldType::U32},
    {"entity.slot", offsetof(Overlap3D, entity) + offsetof(world::EntityHandle, slot), FieldType::U32},
    {"entity.generation", offsetof(Overlap3D, entity) + offsetof(world::EntityHandle, generation), FieldType::U32},
}};

constexpr std::array<ComponentField, 6> kProbeFields = {{
    {"shape", offsetof(Probe3D, shape), FieldType::U8},
    {"width", offsetof(Probe3D, width), FieldType::F32},
    {"height", offsetof(Probe3D, height), FieldType::F32},
    {"depth", offsetof(Probe3D, depth), FieldType::F32},
    {"without.slot", offsetof(Probe3D, without) + offsetof(world::EntityHandle, slot), FieldType::U32},
    {"without.generation", offsetof(Probe3D, without) + offsetof(world::EntityHandle, generation), FieldType::U32},
}};

const std::array<ComponentLayout, 3> kAnswerLayouts = {
    ComponentLayout{.id = {},
                    .name = {},
                    .scriptType = "RayHit3D",
                    .size = sizeof(RayHit3D),
                    .alignment = alignof(RayHit3D),
                    .fields = kRayHitFields},
    ComponentLayout{.id = {},
                    .name = {},
                    .scriptType = "Overlap3D",
                    .size = sizeof(Overlap3D),
                    .alignment = alignof(Overlap3D),
                    .fields = kOverlapFields},
    ComponentLayout{.id = {},
                    .name = {},
                    .scriptType = "Probe3D",
                    .size = sizeof(Probe3D),
                    .alignment = alignof(Probe3D),
                    .fields = kProbeFields},
};

constexpr std::array<ComponentField, 16> kCharacterFields = {{
    {"groundNormal", offsetof(Character3D, groundNormal), FieldType::F32},
    {"snap", offsetof(Character3D, snap), FieldType::F32},
    {"ground", offsetof(Character3D, ground), FieldType::U8},
    {"groundNormalX", offsetof(Character3D, groundNormalX), FieldType::F32},
    {"groundNormalY", offsetof(Character3D, groundNormalY), FieldType::F32},
    {"groundNormalZ", offsetof(Character3D, groundNormalZ), FieldType::F32},
    {"stepHeight", offsetof(Character3D, stepHeight), FieldType::F32},
    {"mass", offsetof(Character3D, mass), FieldType::F32},
    {"pushRatio", offsetof(Character3D, pushRatio), FieldType::F32},
    {"pushForce", offsetof(Character3D, pushForce), FieldType::F32},
    {"stance", offsetof(Character3D, stance), FieldType::F32},
    {"stanceHeight", offsetof(Character3D, stanceHeight), FieldType::F32},
    {"keeps", offsetof(Character3D, keeps), FieldType::U8},
    {"groundSpeedX", offsetof(Character3D, groundSpeedX), FieldType::F32},
    {"groundSpeedY", offsetof(Character3D, groundSpeedY), FieldType::F32},
    {"groundSpeedZ", offsetof(Character3D, groundSpeedZ), FieldType::F32},
}};

constexpr std::array<ComponentField, 11> kForceFields = {{
    {"x", offsetof(Force3D, x), FieldType::F32},
    {"y", offsetof(Force3D, y), FieldType::F32},
    {"z", offsetof(Force3D, z), FieldType::F32},
    {"torqueX", offsetof(Force3D, torqueX), FieldType::F32},
    {"torqueY", offsetof(Force3D, torqueY), FieldType::F32},
    {"torqueZ", offsetof(Force3D, torqueZ), FieldType::F32},
    {"pointX", offsetof(Force3D, pointX), FieldType::F32},
    {"pointY", offsetof(Force3D, pointY), FieldType::F32},
    {"pointZ", offsetof(Force3D, pointZ), FieldType::F32},
    {"local", offsetof(Force3D, local), FieldType::Bool},
    {"atPoint", offsetof(Force3D, atPoint), FieldType::Bool},
}};

constexpr std::array<ComponentField, 11> kAlignFields = {{
    {"x", offsetof(Align3D, x), FieldType::F64},
    {"y", offsetof(Align3D, y), FieldType::F64},
    {"z", offsetof(Align3D, z), FieldType::F64},
    {"qx", offsetof(Align3D, qx), FieldType::F32},
    {"qy", offsetof(Align3D, qy), FieldType::F32},
    {"qz", offsetof(Align3D, qz), FieldType::F32},
    {"qw", offsetof(Align3D, qw), FieldType::F32},
    {"hertz", offsetof(Align3D, hertz), FieldType::F32},
    {"dampingRatio", offsetof(Align3D, dampingRatio), FieldType::F32},
    {"maxForce", offsetof(Align3D, maxForce), FieldType::F32},
    {"maxTorque", offsetof(Align3D, maxTorque), FieldType::F32},
}};

constexpr std::array<ComponentField, 3> kPressedFields = {{
    {"by.slot", offsetof(Pressed3D, by) + offsetof(world::EntityHandle, slot), FieldType::U32},
    {"by.generation", offsetof(Pressed3D, by) + offsetof(world::EntityHandle, generation), FieldType::U32},
    {"depth", offsetof(Pressed3D, depth), FieldType::F32},
}};

template <typename T>
constexpr ComponentLayout layoutOf(std::string_view scriptType, std::span<const ComponentField> fields) noexcept {
    return ComponentLayout{.id = T::kComponentTypeId,
                           .name = T::kComponentName,
                           .scriptType = scriptType,
                           .size = sizeof(T),
                           .alignment = alignof(T),
                           .fields = fields};
}

constexpr std::array<ComponentField, 1> kMeshFields = {{
    {"mesh", offsetof(Mesh3D, mesh), FieldType::U64},
}};

constexpr std::array<ComponentField, 54> kJointFields = {{
    {"a.slot", offsetof(Joint3D, a) + offsetof(world::EntityHandle, slot), FieldType::U32},
    {"a.generation", offsetof(Joint3D, a) + offsetof(world::EntityHandle, generation), FieldType::U32},
    {"b.slot", offsetof(Joint3D, b) + offsetof(world::EntityHandle, slot), FieldType::U32},
    {"b.generation", offsetof(Joint3D, b) + offsetof(world::EntityHandle, generation), FieldType::U32},
    {"anchorAX", offsetof(Joint3D, anchorAX), FieldType::F32},
    {"anchorAY", offsetof(Joint3D, anchorAY), FieldType::F32},
    {"anchorAZ", offsetof(Joint3D, anchorAZ), FieldType::F32},
    {"anchorBX", offsetof(Joint3D, anchorBX), FieldType::F32},
    {"anchorBY", offsetof(Joint3D, anchorBY), FieldType::F32},
    {"anchorBZ", offsetof(Joint3D, anchorBZ), FieldType::F32},
    {"axisAX", offsetof(Joint3D, axisAX), FieldType::F32},
    {"axisAY", offsetof(Joint3D, axisAY), FieldType::F32},
    {"axisAZ", offsetof(Joint3D, axisAZ), FieldType::F32},
    {"axisBX", offsetof(Joint3D, axisBX), FieldType::F32},
    {"axisBY", offsetof(Joint3D, axisBY), FieldType::F32},
    {"axisBZ", offsetof(Joint3D, axisBZ), FieldType::F32},
    {"linearLowerX", offsetof(Joint3D, linearLowerX), FieldType::F32},
    {"linearLowerY", offsetof(Joint3D, linearLowerY), FieldType::F32},
    {"linearLowerZ", offsetof(Joint3D, linearLowerZ), FieldType::F32},
    {"linearUpperX", offsetof(Joint3D, linearUpperX), FieldType::F32},
    {"linearUpperY", offsetof(Joint3D, linearUpperY), FieldType::F32},
    {"linearUpperZ", offsetof(Joint3D, linearUpperZ), FieldType::F32},
    {"angularLowerX", offsetof(Joint3D, angularLowerX), FieldType::F32},
    {"angularLowerY", offsetof(Joint3D, angularLowerY), FieldType::F32},
    {"angularLowerZ", offsetof(Joint3D, angularLowerZ), FieldType::F32},
    {"angularUpperX", offsetof(Joint3D, angularUpperX), FieldType::F32},
    {"angularUpperY", offsetof(Joint3D, angularUpperY), FieldType::F32},
    {"angularUpperZ", offsetof(Joint3D, angularUpperZ), FieldType::F32},
    {"motorSpeed", offsetof(Joint3D, motorSpeed), FieldType::F32},
    {"motorEffort", offsetof(Joint3D, motorEffort), FieldType::F32},
    {"breakForce", offsetof(Joint3D, breakForce), FieldType::F32},
    {"breakTorque", offsetof(Joint3D, breakTorque), FieldType::F32},
    {"linearX", offsetof(Joint3D, linearX), FieldType::U8},
    {"linearY", offsetof(Joint3D, linearY), FieldType::U8},
    {"linearZ", offsetof(Joint3D, linearZ), FieldType::U8},
    {"angularX", offsetof(Joint3D, angularX), FieldType::U8},
    {"angularY", offsetof(Joint3D, angularY), FieldType::U8},
    {"angularZ", offsetof(Joint3D, angularZ), FieldType::U8},
    {"motor", offsetof(Joint3D, motor), FieldType::U8},
    {"collideConnected", offsetof(Joint3D, collideConnected), FieldType::Bool},
    {"broken", offsetof(Joint3D, broken), FieldType::Bool},
    {"kind", offsetof(Joint3D, kind), FieldType::U8},
    {"minLength", offsetof(Joint3D, minLength), FieldType::F32},
    {"maxLength", offsetof(Joint3D, maxLength), FieldType::F32},
    {"springHertz", offsetof(Joint3D, springHertz), FieldType::F32},
    {"springDampingRatio", offsetof(Joint3D, springDampingRatio), FieldType::F32},
    {"springLength", offsetof(Joint3D, springLength), FieldType::F32},
    {"ratio", offsetof(Joint3D, ratio), FieldType::F32},
    {"groundAX", offsetof(Joint3D, groundAX), FieldType::F64},
    {"groundAY", offsetof(Joint3D, groundAY), FieldType::F64},
    {"groundAZ", offsetof(Joint3D, groundAZ), FieldType::F64},
    {"groundBX", offsetof(Joint3D, groundBX), FieldType::F64},
    {"groundBY", offsetof(Joint3D, groundBY), FieldType::F64},
    {"groundBZ", offsetof(Joint3D, groundBZ), FieldType::F64},
}};

constexpr std::array<ComponentField, 9> kAttachFields = {{
    {"parent.slot", offsetof(Attach3D, parent) + offsetof(world::EntityHandle, slot), FieldType::U32},
    {"parent.generation", offsetof(Attach3D, parent) + offsetof(world::EntityHandle, generation), FieldType::U32},
    {"x", offsetof(Attach3D, x), FieldType::F32},
    {"y", offsetof(Attach3D, y), FieldType::F32},
    {"z", offsetof(Attach3D, z), FieldType::F32},
    {"qx", offsetof(Attach3D, qx), FieldType::F32},
    {"qy", offsetof(Attach3D, qy), FieldType::F32},
    {"qz", offsetof(Attach3D, qz), FieldType::F32},
    {"qw", offsetof(Attach3D, qw), FieldType::F32},
}};

constexpr std::array<ComponentField, 1> kAirDragFields = {{
    {"area", offsetof(AirDrag3D, area), FieldType::F32},
}};

const std::array<ComponentLayout, 14> kLayouts = {
    layoutOf<Body3D>("Body3D", kBodyFields),
    layoutOf<Pose3D>("Pose3D", kPoseFields),
    layoutOf<Velocity3D>("Velocity3D", kMotionFields<Velocity3D>),
    layoutOf<Impulse3D>("Impulse3D", kMotionFields<Impulse3D>),
    layoutOf<Target3D>("Target3D", kTargetFields),
    layoutOf<Contact3D>("Contact3D", kContactFields),
    layoutOf<Character3D>("Character3D", kCharacterFields),
    layoutOf<Pressed3D>("Pressed3D", kPressedFields),
    layoutOf<Mesh3D>("Mesh3D", kMeshFields),
    layoutOf<Joint3D>("Joint3D", kJointFields),
    layoutOf<Attach3D>("Attach3D", kAttachFields),
    layoutOf<Force3D>("Force3D", kForceFields),
    layoutOf<Align3D>("Align3D", kAlignFields),
    layoutOf<AirDrag3D>("AirDrag3D", kAirDragFields),
};

} // namespace

std::span<const ComponentLayout> componentLayouts() noexcept {
    return kLayouts;
}

std::span<const ComponentLayout> answerLayouts() noexcept {
    return kAnswerLayouts;
}

} // namespace rawframe::physics3d
