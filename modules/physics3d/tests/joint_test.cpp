#include "fixture.h"
#include "rawframe/diagnostics/emitter.h"
#include "rawframe/diagnostics/router.h"
#include "rawframe/physics/joint.h"
#include "rawframe/physics3d/components.h"
#include "rawframe/physics3d/physics.h"
#include "rawframe/test/test.h"
#include "rawframe/world/world.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::physics3d;
using namespace rawframe::physics3d_fixture;

namespace {

constexpr auto kFree = static_cast<std::uint8_t>(physics::JointAxis::Free);
constexpr auto kLimited = static_cast<std::uint8_t>(physics::JointAxis::Limited);

constexpr Body3D kPostBody{.motion = static_cast<std::uint8_t>(Motion::Static),
                           .shape = static_cast<std::uint8_t>(Shape::Box),
                           .width = 0.1F,
                           .height = 0.1F,
                           .depth = 0.1F};

/// A bar a meter long along x, its own middle at its origin.
constexpr Body3D kBar{.motion = static_cast<std::uint8_t>(Motion::Dynamic),
                      .shape = static_cast<std::uint8_t>(Shape::Box),
                      .width = 0.5F,
                      .height = 0.05F,
                      .depth = 0.05F,
                      .density = 100};

world::EntityHandle joint(Scene& scene, const Joint3D& joint) {
    const world::EntityHandle kEntity = *scene.world.create();
    RAWFRAME_EXPECT(scene.world.insert(kEntity, *scene.schema->key<Joint3D>(), joint).has_value());
    return kEntity;
}

/// A bar whose left end is held at the post's middle.
Joint3D heldAtItsEnd(world::EntityHandle post, world::EntityHandle bar) {
    return Joint3D{.a = post, .b = bar, .anchorBX = -0.5F};
}

double distance(const Pose3D& from, double x, double y, double z) {
    return std::sqrt(((from.x - x) * (from.x - x)) + ((from.y - y) * (from.y - y)) + ((from.z - z) * (from.z - z)));
}

} // namespace

RAWFRAME_TEST(AGenericJointsSpringHoldsItsSliderAndItsHinge) {
    Scene scene;
    const world::EntityHandle kPost = scene.body(kPostBody, {.y = 5});
    // Held by its middle half a meter below the post, free along the joint's
    // axis, turned to point down, on a spring of 2 Hz: it sags by g over the
    // spring's angular frequency squared, and no further. Held by its
    // middle, so the spring pulls on the bar's mass alone, with no lever to
    // turn it.
    const world::EntityHandle kSliding = scene.body(kBar, {.y = 4.5, .z = -2});
    Joint3D slider{.a = kPost, .b = kSliding, .anchorAY = -0.5F, .anchorAZ = -2};
    slider.axisAY = -1;
    slider.axisBY = -1;
    slider.linearZ = kFree;
    slider.springHertz = 2;
    slider.springDampingRatio = 1;
    static_cast<void>(joint(scene, slider));
    // A hinge about z on a spring: gravity bends the bar down a little; the
    // spring holds it near level.
    const world::EntityHandle kSprung = scene.body(kBar, {.x = 0.5, .y = 5, .z = 2});
    Joint3D hinge = heldAtItsEnd(kPost, kSprung);
    hinge.anchorAZ = 2;
    hinge.angularZ = kFree;
    hinge.springHertz = 3;
    hinge.springDampingRatio = 1;
    static_cast<void>(joint(scene, hinge));
    scene.run(120);

    const double kSag = 10 / ((2 * std::numbers::pi * 2) * (2 * std::numbers::pi * 2));
    const Pose3D& kSlid = scene.pose(kSliding);
    RAWFRAME_EXPECT(std::abs(kSlid.y - (4.5 - kSag)) < 0.02 && std::abs(kSlid.x) < 0.01);
    RAWFRAME_EXPECT(scene.pose(kSprung).y > 4.8 && scene.pose(kSprung).x > 0.45);
    RAWFRAME_EXPECT(scene.physics->statistics().jointsMade == 2 && scene.physics->statistics().jointsRefused == 0);
}

RAWFRAME_TEST(AHingeSwingsAWeldHoldsAndASliderStopsAtItsLimit) {
    Scene scene;
    const world::EntityHandle kPost = scene.body(kPostBody, {.y = 5});
    // About z, the joint frame's axis: the bar swings down in the xy plane.
    const world::EntityHandle kSwinging = scene.body(kBar, {.x = 0.5, .y = 5});
    Joint3D hinge = heldAtItsEnd(kPost, kSwinging);
    hinge.angularZ = kFree;
    static_cast<void>(joint(scene, hinge));
    // The same, until it has turned by half a radian.
    const world::EntityHandle kStopped = scene.body(kBar, {.x = 0.5, .y = 5, .z = 4});
    Joint3D stops = heldAtItsEnd(kPost, kStopped);
    stops.anchorAZ = 4;
    stops.angularZ = kLimited;
    stops.angularLowerZ = -0.5F;
    stops.angularUpperZ = 0.5F;
    static_cast<void>(joint(scene, stops));
    // A ball beside its post, turned about the joint's axis by a push, until
    // it has twisted by half a radian.
    const world::EntityHandle kTwisted = scene.body(kBar, {.y = 5, .z = 6});
    scene.velocity(kTwisted).angularZ = 3;
    static_cast<void>(joint(scene,
                            {.a = kPost,
                             .b = kTwisted,
                             .anchorAZ = 6,
                             .angularLowerZ = -0.5F,
                             .angularUpperZ = 0.5F,
                             .angularX = kFree,
                             .angularY = kFree,
                             .angularZ = kLimited}));
    // Locked every way: it stays where it was made.
    const world::EntityHandle kWelded = scene.body(kBar, {.x = 0.5, .y = 5, .z = 2});
    Joint3D weld = heldAtItsEnd(kPost, kWelded);
    weld.anchorAZ = 2;
    static_cast<void>(joint(scene, weld));
    // Free along its axis, turned to point down, until half a meter.
    const world::EntityHandle kSliding = scene.body(kBar, {.x = 0.5, .y = 5, .z = -2});
    Joint3D slider = heldAtItsEnd(kPost, kSliding);
    slider.anchorAZ = -2;
    slider.axisAY = -1;
    slider.axisBY = -1;
    slider.linearZ = kLimited;
    slider.linearLowerZ = 0;
    slider.linearUpperZ = 0.5F;
    static_cast<void>(joint(scene, slider));
    scene.run(90);

    const Pose3D& kSwung = scene.pose(kSwinging);
    RAWFRAME_EXPECT(std::abs(distance(kSwung, 0, 5, 0) - 0.5) < 0.02 && kSwung.y < 4.9 && std::abs(kSwung.z) < 0.01);
    RAWFRAME_EXPECT(distance(scene.pose(kStopped), 0.5 * std::cos(0.5), 5 - (0.5 * std::sin(0.5)), 4) < 0.02);
    const double kTwist = 2 * std::atan2(scene.pose(kTwisted).qz, scene.pose(kTwisted).qw);
    RAWFRAME_EXPECT(distance(scene.pose(kTwisted), 0, 5, 6) < 0.01 && kTwist > 0.3 && kTwist < 0.52);
    RAWFRAME_EXPECT(distance(scene.pose(kWelded), 0.5, 5, 2) < 0.01);
    const Pose3D& kSlid = scene.pose(kSliding);
    RAWFRAME_EXPECT(std::abs(kSlid.y - 4.5) < 0.02 && std::abs(kSlid.x - 0.5) < 0.01);
    RAWFRAME_EXPECT(scene.physics->statistics().jointsMade == 5 && scene.physics->statistics().jointsRefused == 0);
}

RAWFRAME_TEST(AMotorDrivesItsAxis) {
    Scene scene{{.gravityY = 0}};
    const world::EntityHandle kPost = scene.body(kPostBody, {});
    const world::EntityHandle kWheel = scene.body(kBar, {.x = 0.5});
    Joint3D driven = heldAtItsEnd(kPost, kWheel);
    driven.angularZ = kFree;
    driven.motor = 6;
    driven.motorSpeed = 2;
    driven.motorEffort = 1000;
    static_cast<void>(joint(scene, driven));
    scene.run(30);
    RAWFRAME_EXPECT(std::abs(scene.velocity(kWheel).angularZ - 2.0F) < 0.05F);
}

RAWFRAME_TEST(AJointFollowsItsEntityAndItsBodies) {
    Scene scene{{.gravityY = -10}};
    const world::EntityHandle kPost = scene.body(kPostBody, {.y = 5});
    const world::EntityHandle kHung = scene.body(kBar, {.x = 0.5, .y = 5});
    Joint3D ball = heldAtItsEnd(kPost, kHung);
    ball.angularX = kFree;
    ball.angularY = kFree;
    ball.angularZ = kFree;
    const world::EntityHandle kJoint = joint(scene, ball);
    scene.run(1);
    // The post moved is made again, and the joint with it, to where it is.
    scene.pose(kPost).x = 3;
    scene.run(60);
    RAWFRAME_EXPECT(scene.physics->statistics().jointsMade == 2);
    RAWFRAME_EXPECT(std::abs(distance(scene.pose(kHung), 3, 5, 0) - 0.5) < 0.05);
    // Gone with its entity: the bar, swinging from the post's jump, flies
    // off and falls.
    RAWFRAME_EXPECT(scene.world.destroy(kJoint).has_value());
    scene.run(120);
    RAWFRAME_EXPECT(scene.physics->statistics().jointsRemoved == 1 && scene.pose(kHung).y < 4);
}

RAWFRAME_TEST(AJointThatCannotBeMadeWaits) {
    Scene scene{{.jointCapacity = 1}};
    scene.meansRefusals = true;
    const world::EntityHandle kPost = scene.body(kPostBody, {.y = 5});
    const world::EntityHandle kOtherPost = scene.body(kPostBody, {.y = 5, .z = 3});
    const world::EntityHandle kBarEntity = scene.body(kBar, {.x = 0.5, .y = 5});
    Joint3D twoLimited = heldAtItsEnd(kPost, kBarEntity);
    twoLimited.angularX = kLimited;
    twoLimited.angularY = kLimited;
    Joint3D noMode = heldAtItsEnd(kPost, kBarEntity);
    noMode.linearX = 3;
    Joint3D lockedMotor = heldAtItsEnd(kPost, kBarEntity);
    lockedMotor.motor = 1;
    // Not a number, where a hinge does not read it.
    Joint3D noNumber = heldAtItsEnd(kPost, kBarEntity);
    noNumber.angularZ = kFree;
    noNumber.linearUpperX = std::numeric_limits<float>::quiet_NaN();
    for (const Joint3D& kRefused : {Joint3D{.a = kPost, .b = kOtherPost},
                                    Joint3D{.a = kPost, .b = world::EntityHandle{}},
                                    Joint3D{.a = kBarEntity, .b = kBarEntity},
                                    twoLimited,
                                    noMode,
                                    lockedMotor,
                                    noNumber}) {
        static_cast<void>(joint(scene, kRefused));
    }
    const world::EntityHandle kLater = joint(scene, Joint3D{.a = kPost, .b = world::EntityHandle{}});
    // Named in the log once each, by what is at fault, but for those that only
    // wait for a body.
    struct Told final : diagnostics::Sink {
        std::vector<std::string> fields;
        void accept(const diagnostics::Record& record) noexcept override {
            if (record.identity.code == "joint_refused") {
                const bool kNoRoom = record.fields[3].value.text.contains("has room for");
                fields.emplace_back(kNoRoom ? "no room" : record.fields[2].value.text);
            }
        }
    } told;
    diagnostics::Sink* const kSinks[] = {&told};
    diagnostics::Router router{{}, kSinks};
    scene.run(2, router.emitter());
    RAWFRAME_EXPECT(told.fields == std::vector<std::string>({"", "", "", "linearX", "", "linearUpperX"}));
    RAWFRAME_EXPECT(scene.physics->statistics().jointsRefused == 8 && scene.physics->statistics().jointsMade == 0);
    // Named again with a body to hold: made.
    scene.world.get(kLater, *scene.schema->key<Joint3D>())->b = kBarEntity;
    scene.run(1);
    RAWFRAME_EXPECT(scene.physics->statistics().jointsMade == 1);
    // Sound ones past the room for them say so, and once one goes the first of
    // them by its entity is made in that step.
    told.fields.clear();
    const world::EntityHandle kFirst = joint(scene, heldAtItsEnd(kPost, kBarEntity));
    static_cast<void>(joint(scene, heldAtItsEnd(kPost, kBarEntity)));
    scene.run(1, router.emitter());
    RAWFRAME_EXPECT(told.fields == std::vector<std::string>({"no room", "no room"}));
    RAWFRAME_EXPECT(scene.world.destroy(kLater).has_value());
    scene.run(1, router.emitter());
    RAWFRAME_EXPECT(scene.physics->statistics().jointsMade == 2);
    RAWFRAME_EXPECT(scene.world.destroy(kFirst).has_value());
    scene.run(2, router.emitter());
    RAWFRAME_EXPECT(scene.physics->statistics().jointsMade == 3 && told.fields.size() == 2);
}

RAWFRAME_TEST(AJointBreaksPastItsThresholdAndWaitsToBeMended) {
    Scene scene;
    const world::EntityHandle kPost = scene.body(kPostBody, {.y = 5});
    const world::EntityHandle kHung = scene.body(kBar, {.x = 0.5, .y = 5});
    // A kilogram of bar weighs ten newtons, far past one.
    Joint3D weak = heldAtItsEnd(kPost, kHung);
    weak.breakForce = 1;
    const world::EntityHandle kJoint = joint(scene, weak);
    scene.run(30);
    Joint3D& held = *scene.world.get(kJoint, *scene.schema->key<Joint3D>());
    RAWFRAME_EXPECT(held.broken && scene.physics->statistics().jointsBroken == 1 && scene.pose(kHung).y < 4.5);
    scene.run(10);
    RAWFRAME_EXPECT(scene.physics->statistics().jointsMade == 1);
    // Mended, and made strong: made again, and it holds.
    held.broken = false;
    held.breakForce = 0;
    scene.run(1);
    RAWFRAME_EXPECT(scene.physics->statistics().jointsMade == 2 && !held.broken);
}

RAWFRAME_TEST(ARodARopeAndASpringHoldWhatHangsFromThem) {
    constexpr auto kDistance = static_cast<std::uint8_t>(physics::JointKind::Distance);
    const auto kHang = [](const Pose3D& start, const Joint3D& made) {
        Scene scene;
        const world::EntityHandle kPost = scene.body(kPostBody, {.y = 5});
        const world::EntityHandle kBob = scene.body(kBall, start);
        Joint3D held = made;
        held.a = kPost;
        held.b = kBob;
        static_cast<void>(joint(scene, held));
        double farthest = 0;
        for (int tick = 0; tick < 240; ++tick) {
            scene.run(1);
            farthest = std::max(farthest, distance(scene.pose(kBob), 0, 5, 0));
        }
        RAWFRAME_EXPECT(scene.physics->statistics().jointsMade == 1);
        return std::pair{distance(scene.pose(kBob), 0, 5, 0), farthest};
    };
    // A rod half a meter long holds the bob out level as it swings.
    const auto [kRod, kRodFarthest] =
        kHang({.x = 0.5, .y = 5}, {.kind = kDistance, .minLength = 0.5F, .maxLength = 0.5F});
    RAWFRAME_EXPECT(std::abs(kRod - 0.5) < 0.01 && kRodFarthest < 0.51);
    // A rope of a meter lets it fall from half a meter, then holds it.
    const auto [kRope, kRopeFarthest] = kHang({.y = 4.5}, {.kind = kDistance, .maxLength = 1});
    RAWFRAME_EXPECT(std::abs(kRope - 1) < 0.02 && kRopeFarthest < 1.03);
    // A spring toward a meter sags by g over its angular frequency squared.
    const auto [kSpring, kSpringFarthest] = kHang(
        {.y = 4}, {.kind = kDistance, .maxLength = 3, .springHertz = 2, .springDampingRatio = 1, .springLength = 1});
    const double kSag = 10 / ((2 * std::numbers::pi * 2) * (2 * std::numbers::pi * 2));
    RAWFRAME_EXPECT(std::abs(kSpring - (1 + kSag)) < 0.02 && kSpringFarthest < 1.2);
}

RAWFRAME_TEST(APulleyTradesOneSideForTheOther) {
    Scene scene;
    Body3D heavy = kCrate;
    heavy.density = 2;
    const world::EntityHandle kHeavy = scene.body(heavy, {.x = -1, .y = 3, .qw = 1});
    const world::EntityHandle kLight = scene.body(kCrate, {.x = 1, .y = 3, .qw = 1});
    static_cast<void>(joint(scene,
                            Joint3D{.a = kHeavy,
                                    .b = kLight,
                                    .kind = static_cast<std::uint8_t>(physics::JointKind::Pulley),
                                    .ratio = 1,
                                    .groundAX = -1,
                                    .groundAY = 5,
                                    .groundBX = 1,
                                    .groundBY = 5}));
    scene.run(60);
    const double kHeavyY = scene.pose(kHeavy).y;
    const double kLightY = scene.pose(kLight).y;
    RAWFRAME_EXPECT(kHeavyY < 3 - 0.2 && kLightY > 3 + 0.2);
    RAWFRAME_EXPECT(std::abs(((5 - kHeavyY) + (5 - kLightY)) - 4) < 0.02);
}

RAWFRAME_TEST(AGearTurnsItsMateAndAWheelRollsOnItsSpring) {
    Scene scene{{.gravityY = 0}};
    const world::EntityHandle kFrame = scene.body(kPostBody, {.y = 5});
    const world::EntityHandle kDriver = scene.body(kCrate, {.x = -1, .y = 5, .qw = 1});
    const world::EntityHandle kDriven = scene.body(kCrate, {.x = 1, .y = 5, .qw = 1});
    Joint3D driving{.a = kFrame, .b = kDriver, .anchorAX = -1, .motorSpeed = 2, .motorEffort = 1000};
    driving.angularZ = kFree;
    driving.motor = 6;
    static_cast<void>(joint(scene, driving));
    Joint3D driven{.a = kFrame, .b = kDriven, .anchorAX = 1};
    driven.angularZ = kFree;
    static_cast<void>(joint(scene, driven));
    // Meshed: the driven cog turns the other way, as fast with a ratio of 1.
    static_cast<void>(joint(
        scene,
        Joint3D{.a = kDriver, .b = kDriven, .kind = static_cast<std::uint8_t>(physics::JointKind::Gear), .ratio = 1}));
    scene.run(60);
    RAWFRAME_EXPECT(std::abs(scene.velocity(kDriver).angularZ - 2) < 0.05);
    RAWFRAME_EXPECT(std::abs(scene.velocity(kDriven).angularZ + 2) < 0.05);

    // A wheel below a fixed chassis: its spring holds it at rest under
    // gravity's sag, and its motor spins it about its axle.
    Scene car;
    const world::EntityHandle kChassis = car.body(kPostBody, {.y = 5});
    const world::EntityHandle kWheel = car.body(kBall, {.y = 4.5});
    static_cast<void>(joint(car,
                            Joint3D{.a = kChassis,
                                    .b = kWheel,
                                    .anchorAY = -0.5F,
                                    .axisAY = -1,
                                    .motorSpeed = 3,
                                    .motorEffort = 100,
                                    .motor = 1,
                                    .kind = static_cast<std::uint8_t>(physics::JointKind::Wheel),
                                    .minLength = -0.3F,
                                    .maxLength = 0.3F,
                                    .springHertz = 4,
                                    .springDampingRatio = 1}));
    car.run(120);
    const double kSag = 10 / ((2 * std::numbers::pi * 4) * (2 * std::numbers::pi * 4));
    RAWFRAME_EXPECT(std::abs(car.pose(kWheel).y - (4.5 - kSag)) < 0.02 && std::abs(car.pose(kWheel).x) < 0.01);
    RAWFRAME_EXPECT(std::abs(car.velocity(kWheel).angularZ) > 2.5F);
    RAWFRAME_EXPECT(car.physics->statistics().jointsMade == 1);

    // A kind there is none of is refused.
    static_cast<void>(joint(car, Joint3D{.a = kChassis, .b = kWheel, .kind = 9}));
    car.run(1);
    RAWFRAME_EXPECT(car.physics->statistics().jointsRefused == 1);
}
