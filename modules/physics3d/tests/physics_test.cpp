#include "fixture.h"
#include "rawframe/diagnostics/emitter.h"
#include "rawframe/diagnostics/router.h"
#include "rawframe/execution/cancellation.h"
#include "rawframe/execution/executor.h"
#include "rawframe/mesh/shape.h"
#include "rawframe/physics/body_refusals.h"
#include "rawframe/physics/errors.h"
#include "rawframe/physics/joint.h"
#include "rawframe/physics3d/components.h"
#include "rawframe/physics3d/errors.h"
#include "rawframe/physics3d/physics.h"
#include "rawframe/terrain/ground.h"
#include "rawframe/test/test.h"
#include "rawframe/world/column_query.h"
#include "rawframe/world/schedule.h"
#include "rawframe/world/world.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::physics3d;
using namespace rawframe::physics3d_fixture;

RAWFRAME_TEST(ACrateFallsAndRestsOnTheGround) {
    Scene scene;
    scene.body(kGround, {});
    const world::EntityHandle kCrateEntity = scene.body(kCrate, {.y = 5});
    scene.run(1);
    RAWFRAME_EXPECT(scene.velocity(kCrateEntity).y < 0 && scene.pose(kCrateEntity).y < 5);
    scene.run(239);
    const Pose3D& kRest = scene.pose(kCrateEntity);
    // A box landing flat on a box settles within a centimeter or so of
    // where it fell.
    RAWFRAME_EXPECT(std::abs(kRest.y - 1.0) < 0.02 && std::abs(kRest.x) < 0.02 && std::abs(kRest.z) < 0.02);
    RAWFRAME_EXPECT(std::abs(scene.velocity(kCrateEntity).y) < 0.01);
    // Unrotated, as it was dropped.
    RAWFRAME_EXPECT(std::abs(kRest.qw - 1.0F) < 0.001F);
    const Physics3DStatistics kStatistics = scene.physics->statistics();
    RAWFRAME_EXPECT(kStatistics.steps == 240 && kStatistics.bodiesMade == 2 && kStatistics.bodiesRefused == 0);
}

RAWFRAME_TEST(AStepGivesTheSameBitsHoweverManyWorkersHelp) {
    // Piles of crates that fall into one another: every phase of the step has
    // enough to share out.
    const auto kPlay = [](std::size_t workers) {
        execution::Executor executor{
            {.kind = execution::ExecutorKind::Cpu, .workers = std::max<std::size_t>(workers, 1)}};
        RAWFRAME_EXPECT(executor.admitOwner(execution::OwnerId{1}, {.maximumPendingTasks = 64}).has_value());
        const execution::ManualClock clock;
        execution::CancellationScope scope{clock};
        execution::Helpers helpers;
        if (workers > 0) {
            helpers = {.executor = &executor, .owner = execution::OwnerId{1}, .scope = &scope};
        }
        Scene scene{{}, helpers};
        scene.body(kGround, {});
        std::vector<world::EntityHandle> crates;
        for (int index = 0; index < 512; ++index) {
            crates.push_back(scene.body(
                kCrate,
                {.x = ((index % 8) - 4) * 1.05, .y = 1.5 + ((index / 64) * 1.1), .z = (((index / 8) % 8) - 4) * 1.05}));
            // Every other row a chain: joints that share a body keep their order.
            if (index % 16 > 0 && index % 16 < 8) {
                Joint3D link{
                    .a = crates[crates.size() - 2], .b = crates.back(), .anchorAX = 0.525F, .anchorBX = -0.525F};
                link.angularX = link.angularY = link.angularZ = static_cast<std::uint8_t>(physics::JointAxis::Free);
                RAWFRAME_EXPECT(
                    scene.world.insert(*scene.world.create(), *scene.schema->key<Joint3D>(), link).has_value());
            }
        }
        scene.run(90);
        RAWFRAME_EXPECT(scene.physics->statistics().jointsMade == 224);
        return scene.physics->digest();
    };
    const std::uint64_t kAlone = kPlay(0);
    for (const std::size_t kWorkers : {1U, 2U, 8U}) {
        RAWFRAME_EXPECT(kPlay(kWorkers) == kAlone);
    }
}

RAWFRAME_TEST(TheSameWorldAndWritesGiveTheSameBits) {
    const auto kPlay = [](Scene& scene) {
        scene.body(kGround, {});
        std::vector<world::EntityHandle> balls;
        for (int index = 0; index < 27; ++index) {
            balls.push_back(scene.body(
                kBall, {.x = (index % 3) * 0.3 - 0.3, .y = 2.0 + (index / 9) * 0.6, .z = ((index / 3) % 3) * 0.3}));
        }
        for (int tick = 0; tick < 120; ++tick) {
            if (tick % 30 == 0) {
                scene.impulse(balls[static_cast<std::size_t>(tick / 30)]).x = 0.05F;
            }
            scene.run(1);
        }
        std::vector<Pose3D> poses;
        for (const world::EntityHandle kBallEntity : balls) {
            poses.push_back(scene.pose(kBallEntity));
        }
        return std::pair{poses, scene.physics->digest()};
    };
    Scene first;
    Scene second;
    const auto kFirst = kPlay(first);
    const auto kSecond = kPlay(second);
    RAWFRAME_EXPECT(kFirst.second == kSecond.second);
    // The same bits on every compiler and target the check builds, x86-64
    // and wasm32 alike: a moved digest says why in its commit.
    RAWFRAME_EXPECT(kFirst.second == 0x8bfcc1ef74e87ea1ULL);
    RAWFRAME_EXPECT(kFirst.first.size() == kSecond.first.size() &&
                    std::memcmp(kFirst.first.data(), kSecond.first.data(), kFirst.first.size() * sizeof(Pose3D)) == 0);
    // They moved: a pile spread by the pushes, not a still picture.
    RAWFRAME_EXPECT(kFirst.first.front().y < 2.0);
}

RAWFRAME_TEST(GameplayWritesAreCommands) {
    Scene scene{{.gravityY = 0}};
    const world::EntityHandle kCrateEntity = scene.body(kCrate, {});
    scene.run(1);
    // A pose written is a teleport; a velocity written is set; an impulse
    // is applied once and cleared.
    scene.pose(kCrateEntity) = Pose3D{.x = 3, .y = 1, .z = -2, .qw = 1};
    scene.run(1);
    RAWFRAME_EXPECT(std::abs(scene.pose(kCrateEntity).x - 3) < 1e-9 && std::abs(scene.pose(kCrateEntity).z + 2) < 1e-9);
    scene.velocity(kCrateEntity) = Velocity3D{.z = 6};
    scene.run(10);
    RAWFRAME_EXPECT(std::abs(scene.pose(kCrateEntity).z - (-2 + 1.0)) < 0.01);
    scene.impulse(kCrateEntity) = Impulse3D{.y = 1};
    scene.run(1);
    RAWFRAME_EXPECT(scene.velocity(kCrateEntity).y > 0.9F && scene.impulse(kCrateEntity).y == 0);
    const Physics3DStatistics kStatistics = scene.physics->statistics();
    RAWFRAME_EXPECT(kStatistics.teleports == 1 && kStatistics.velocitiesSet == 1 && kStatistics.impulses == 1);
    // A body that cannot be made is refused, and made once it can be.
    const world::EntityHandle kFlat = scene.body(Body3D{.motion = static_cast<std::uint8_t>(Motion::Dynamic),
                                                        .shape = static_cast<std::uint8_t>(Shape::Box),
                                                        .width = 1,
                                                        .height = 1,
                                                        .density = 1},
                                                 {.x = 10});
    scene.run(1);
    RAWFRAME_EXPECT(scene.physics->statistics().bodiesRefused == 1);
    scene.world.get(kFlat, *scene.schema->key<Body3D>())->depth = 1;
    scene.run(1);
    // The crate, made again by its teleport, and now this one.
    RAWFRAME_EXPECT(scene.physics->statistics().bodiesMade == 3);
}

RAWFRAME_TEST(ABodyOfHigherDominanceIsNotPushedByWhatItMeets) {
    // Three carts of a crate's weight sliding at 4 m/s into resting crates
    // as heavy: one that dominates the crate keeps its speed and drives it
    // ahead; one that does not shares its speed with it; and one meeting a
    // crate below the default dominates it as much.
    Scene scene{{.gravityY = 0}};
    Body3D dominant = kCrate;
    dominant.dominance = 1;
    Body3D below = kCrate;
    below.dominance = -1;
    const world::EntityHandle kDominant = scene.body(dominant, {}, {.x = 4});
    const world::EntityHandle kDriven = scene.body(kCrate, {.x = 2});
    const world::EntityHandle kPlain = scene.body(kCrate, {.y = 5}, {.x = 4});
    const world::EntityHandle kShared = scene.body(kCrate, {.x = 2, .y = 5});
    const world::EntityHandle kOver = scene.body(kCrate, {.y = 10}, {.x = 4});
    const world::EntityHandle kUnder = scene.body(below, {.x = 2, .y = 10});
    scene.run(60);
    for (const auto& [kCart, kCrateMet] : {std::pair{kDominant, kDriven}, std::pair{kOver, kUnder}}) {
        RAWFRAME_EXPECT(std::abs(scene.velocity(kCart).x - 4) < 0.05);
        RAWFRAME_EXPECT(scene.pose(kCrateMet).x > scene.pose(kCart).x + 0.9 && scene.velocity(kCrateMet).x >= 3.95);
    }
    RAWFRAME_EXPECT(scene.velocity(kPlain).x < 3 && scene.velocity(kShared).x > 1);
    RAWFRAME_EXPECT(scene.physics->statistics().bodiesRefused == 0);
    // Dominance enters the contact solve: the same bits on every compiler
    // and target the check builds, x86-64 and wasm32 alike.
    std::printf("dominance digest %016llx\n", static_cast<unsigned long long>(scene.physics->digest()));
    RAWFRAME_EXPECT(scene.physics->digest() == 0x28f8580445182661ULL);
}

RAWFRAME_TEST(AStepLeavesAtRestWhatItOnlyReads) {
    // An impulse of nought, no target, and what its shape is made of: none is
    // handed out to be written, so replication has nothing to look at again.
    Scene scene;
    const world::EntityHandle kBody =
        scene.body(Body3D{.motion = static_cast<std::uint8_t>(Motion::Dynamic)}, {.x = 0});
    RAWFRAME_EXPECT(scene.world.insert(kBody, *scene.schema->key<Target3D>(), Target3D{}).has_value());
    RAWFRAME_EXPECT(scene.world.insert(kBody, *scene.schema->key<Mesh3D>(), Mesh3D{}).has_value());
    const std::array<world::ColumnTerm, 3> kTerms = {
        world::ColumnTerm{*scene.schema->find(Impulse3D::kComponentTypeId)},
        world::ColumnTerm{*scene.schema->find(Target3D::kComponentTypeId)},
        world::ColumnTerm{*scene.schema->find(Mesh3D::kComponentTypeId)}};
    auto read = *world::ColumnQuery::resolve(kTerms, *scene.schema);
    const auto kVersion = [&] {
        std::uint64_t version = 0;
        read.forEachChunk(scene.world, [&version](const world::ColumnChunk& chunk) {
            version = chunk.version(0);
        });
        return version;
    };
    scene.run(2);
    const std::uint64_t kBefore = kVersion();
    scene.run(5);
    RAWFRAME_EXPECT(kBefore != 0 && kVersion() == kBefore);
    // Nor are the pose and velocity of a body that stands, beside one of its
    // kind that falls.
    Scene many;
    const Body3D kStands{.motion = static_cast<std::uint8_t>(Motion::Static),
                         .shape = static_cast<std::uint8_t>(Shape::Box),
                         .width = 0.5F,
                         .height = 0.5F,
                         .depth = 0.5F};
    for (std::size_t index = 0; index < world::ColumnChunk::kBlockRows; ++index) {
        many.body(kStands, {.x = 2.0 * static_cast<double>(index)});
    }
    many.body(kCrate, {.y = 50});
    const std::array<world::ColumnTerm, 2> kPlace = {
        world::ColumnTerm{*many.schema->find(Pose3D::kComponentTypeId)},
        world::ColumnTerm{*many.schema->find(Velocity3D::kComponentTypeId)}};
    auto places = *world::ColumnQuery::resolve(kPlace, *many.schema);
    const auto kVersions = [&] {
        std::array<std::uint64_t, 2> versions{};
        places.forEachChunk(many.world, [&versions](const world::ColumnChunk& chunk) {
            versions = {chunk.version(0), chunk.version(1)};
        });
        return versions;
    };
    many.run(2);
    const auto kStood = kVersions();
    many.run(5);
    RAWFRAME_EXPECT(kStood[0] != 0 && kVersions()[0] == kStood[0] && kVersions()[1] >= kStood[1] + 10);
}

RAWFRAME_TEST(AKinematicBodyIsCarriedToItsTargetPushingWhatItMeets) {
    Scene scene{{.gravityY = 0}};
    const world::EntityHandle kPaddle = scene.body(Body3D{.motion = static_cast<std::uint8_t>(Motion::Kinematic),
                                                          .shape = static_cast<std::uint8_t>(Shape::Box),
                                                          .width = 0.5F,
                                                          .height = 0.5F,
                                                          .depth = 0.5F},
                                                   {.qw = 1});
    const world::EntityHandle kBallEntity = scene.body(kBall, {.x = 2});
    for (const world::EntityHandle kEntity : {kPaddle, kBallEntity}) {
        RAWFRAME_EXPECT(scene.world.insert(kEntity, *scene.schema->key<Target3D>(), Target3D{}).has_value());
    }
    const auto kTarget = [&scene](world::EntityHandle entity) -> Target3D& {
        return *scene.world.get(entity, *scene.schema->key<Target3D>());
    };
    scene.run(1);
    // A tenth of a meter a tick along x for half a second: the paddle lands
    // on each target, which the step clears, and the ball it meets on the
    // way is pushed ahead of it, where teleports would pass through.
    for (int tick = 1; tick <= 30; ++tick) {
        kTarget(kPaddle) = Target3D{.x = tick * 0.1, .qw = 1, .set = true};
        scene.run(1);
        RAWFRAME_EXPECT(std::abs(scene.pose(kPaddle).x - (tick * 0.1)) < 1e-4 && !kTarget(kPaddle).set);
    }
    RAWFRAME_EXPECT(scene.pose(kBallEntity).x > scene.pose(kPaddle).x + 0.7 && scene.velocity(kBallEntity).x > 1);
    // Turned about y three degrees a tick, as the targets are.
    for (int tick = 1; tick <= 30; ++tick) {
        const double kAngle = tick * 3.0 * std::numbers::pi / 180;
        const auto kSin = static_cast<float>(std::sin(kAngle / 2));
        const auto kCos = static_cast<float>(std::cos(kAngle / 2));
        kTarget(kPaddle) = Target3D{.x = 3, .qy = kSin, .qw = kCos, .set = true};
        scene.run(1);
        RAWFRAME_EXPECT(std::abs(scene.pose(kPaddle).qy - kSin) < 1e-4F &&
                        std::abs(scene.pose(kPaddle).qw - kCos) < 1e-4F);
    }
    // A body that is not kinematic ignores its target, which is cleared.
    kTarget(kBallEntity) = Target3D{.x = -5, .qw = 1, .set = true};
    scene.run(1);
    RAWFRAME_EXPECT(scene.pose(kBallEntity).x > 2 && !kTarget(kBallEntity).set);
    const Physics3DStatistics kStatistics = scene.physics->statistics();
    RAWFRAME_EXPECT(kStatistics.targets == 60 && kStatistics.teleports == 0);
}

RAWFRAME_TEST(ABallThatLandsIsToldWhatItHit) {
    Scene scene;
    const world::EntityHandle kGroundEntity = scene.body(kGround, {});
    const world::EntityHandle kBallEntity = scene.body(kBall, {.y = 3});
    bool landed = false;
    for (int tick = 0; tick < 120 && !landed; ++tick) {
        scene.run(1);
        landed = scene.contact(kBallEntity).began > 0;
    }
    RAWFRAME_EXPECT(landed);
    const Contact3D kBallContact = scene.contact(kBallEntity);
    const Contact3D kGroundContact = scene.contact(kGroundEntity);
    RAWFRAME_EXPECT(kBallContact.hit == kGroundEntity && kBallContact.hitSpeed > 1);
    // The normal points from each toward the other.
    RAWFRAME_EXPECT(kBallContact.hitNormalY < -0.9F && kGroundContact.hitNormalY > 0.9F);
    RAWFRAME_EXPECT(kGroundContact.hit == kBallEntity && kGroundContact.began == 1);
    scene.run(60);
    const Contact3D kAfter = scene.contact(kBallEntity);
    RAWFRAME_EXPECT(kAfter.began == 0 && kAfter.touching == 1 && kAfter.hit.isNull());
    // One that falls five millimeters beside a box touches nothing on its way.
    scene.body(Body3D{.motion = static_cast<std::uint8_t>(Motion::Static),
                      .shape = static_cast<std::uint8_t>(Shape::Box),
                      .width = 1,
                      .height = 1,
                      .depth = 1},
               {.x = 3, .y = 2});
    const world::EntityHandle kPassing = scene.body(kBall, {.x = 4.255, .y = 5});
    std::uint32_t touched = 0;
    std::uint32_t listed = 0;
    for (int tick = 0; tick < 120 && scene.pose(kPassing).y > 1; ++tick) {
        scene.run(1);
        touched += scene.pose(kPassing).y > 1 ? scene.contact(kPassing).touching : 0;
        listed += scene.contact(kPassing).began;
    }
    RAWFRAME_EXPECT(scene.pose(kPassing).y <= 1 && touched == 0 && listed > 0);
    // The first one, asleep by now, rests on the ground all the same; and a door
    // that a target moves touches the wall it stands in.
    scene.run(300);
    const world::EntityHandle kDoor = scene.body(Body3D{.motion = static_cast<std::uint8_t>(Motion::Kinematic),
                                                        .shape = static_cast<std::uint8_t>(Shape::Box),
                                                        .width = 1,
                                                        .height = 1,
                                                        .depth = 1},
                                                 {.x = 3, .y = 3.9});
    scene.run(2);
    RAWFRAME_EXPECT(scene.contact(kBallEntity).touching == 1 && scene.contact(kDoor).touching == 1);
    // Its ground gone, it does not sleep on in the air.
    const double kRested = scene.pose(kBallEntity).y;
    RAWFRAME_EXPECT(scene.world.destroy(kGroundEntity).has_value());
    scene.run(30);
    RAWFRAME_EXPECT(scene.pose(kBallEntity).y < kRested - 0.5);
}

RAWFRAME_TEST(ASensorIsEnteredAndLeftOnce) {
    Scene scene{{.gravityY = 0}};
    const world::EntityHandle kZone = scene.body(Body3D{.motion = static_cast<std::uint8_t>(Motion::Static),
                                                        .shape = static_cast<std::uint8_t>(Shape::Box),
                                                        .sensor = true,
                                                        .width = 1,
                                                        .height = 1,
                                                        .depth = 1},
                                                 {});
    const world::EntityHandle kBallEntity = scene.body(kBall, {.x = -3}, {.x = 6});
    int entered = 0;
    int exited = 0;
    int inside = 0;
    world::EntityHandle visitor;
    for (int tick = 0; tick < 90; ++tick) {
        scene.run(1);
        const Contact3D& zone = scene.contact(kZone);
        entered += static_cast<int>(zone.entered);
        exited += static_cast<int>(zone.exited);
        inside += zone.overlapping > 0 ? 1 : 0;
        visitor = zone.visitor.isNull() ? visitor : zone.visitor;
        // By its place too, and only in the step it happened in.
        RAWFRAME_EXPECT(scene.physics->entered(kZone, 0) == (zone.entered > 0 ? kBallEntity : world::EntityHandle{}) &&
                        scene.physics->exited(kZone, 0) == (zone.exited > 0 ? kBallEntity : world::EntityHandle{}));
    }
    RAWFRAME_EXPECT(entered == 1 && exited == 1 && visitor == kBallEntity);
    // Through a zone two meters across at 6 m/s: about twenty ticks inside.
    RAWFRAME_EXPECT(inside > 15 && inside < 30);
    // One that is removed while it is inside has left too.
    const world::EntityHandle kStaying = scene.body(kBall, {});
    scene.run(1);
    RAWFRAME_EXPECT(scene.contact(kZone).entered == 1 && scene.physics->entered(kZone, 0) == kStaying);
    RAWFRAME_EXPECT(scene.world.destroy(kStaying).has_value());
    scene.run(1);
    RAWFRAME_EXPECT(scene.contact(kZone).exited == 1 && scene.contact(kZone).overlapping == 0);
    // Put elsewhere, one is told of it on its own side too; put elsewhere
    // inside, it has left and entered.
    const world::EntityHandle kPut = scene.body(kBall, {});
    scene.run(1);
    for (const auto& [kTo, kInside] : {std::pair{0.5, 1U}, std::pair{8.0, 0U}}) {
        scene.pose(kPut).x = kTo;
        scene.run(1);
        for (const world::EntityHandle kEach : {kZone, kPut}) {
            const Contact3D& kTold = scene.contact(kEach);
            RAWFRAME_EXPECT(kTold.exited == 1 && kTold.entered == kInside && kTold.overlapping == kInside);
        }
        RAWFRAME_EXPECT(scene.physics->exited(kZone, 0) == kPut && scene.physics->exited(kPut, 0) == kZone);
    }
    // A sensor pushes nothing, and a ray stops at it.
    RAWFRAME_EXPECT(scene.physics->castRay(0, 3, 0, 0, -4, 0, physics::kEveryClass).entity == kZone);
    RAWFRAME_EXPECT(std::abs(scene.velocity(kBallEntity).x - 6) < 0.001F);
    // A lift that stands in it is inside and touches nothing.
    const world::EntityHandle kLift = scene.body(Body3D{.motion = static_cast<std::uint8_t>(Motion::Kinematic),
                                                        .shape = static_cast<std::uint8_t>(Shape::Box),
                                                        .width = 0.5F,
                                                        .height = 0.5F,
                                                        .depth = 0.5F},
                                                 {});
    scene.run(2);
    for (const world::EntityHandle kEach : {kLift, kZone}) {
        RAWFRAME_EXPECT(scene.contact(kEach).overlapping == 1 && scene.contact(kEach).touching == 0);
    }
}

RAWFRAME_TEST(RaysFindBodiesNowAndThen) {
    constexpr std::uint64_t kTargets = 0x71;
    Scene scene{{.gravityY = 0, .historyTicks = 16, .collision = {.classes = {{kTargets, "targets"}}}}};
    const world::EntityHandle kWall = scene.body(Body3D{.motion = static_cast<std::uint8_t>(Motion::Static),
                                                        .shape = static_cast<std::uint8_t>(Shape::Box),
                                                        .width = 0.5F,
                                                        .height = 2,
                                                        .depth = 2},
                                                 {.x = 2});
    const world::EntityHandle kTarget = scene.body(Body3D{.motion = static_cast<std::uint8_t>(Motion::Kinematic),
                                                          .shape = static_cast<std::uint8_t>(Shape::Sphere),
                                                          .collisionClass = kTargets,
                                                          .width = 0.5F},
                                                   {.x = 5},
                                                   {.z = 6});
    std::vector<double> zAt;
    for (int tick = 0; tick < 12; ++tick) {
        scene.run(1);
        zAt.push_back(scene.pose(kTarget).z);
    }
    // Along x: the wall first, and the target behind it only among targets.
    const RayHit3D kWallHit = scene.physics->castRay(0, 0, 0, 10, 0, 0, physics::kEveryClass);
    RAWFRAME_EXPECT(kWallHit.hit && kWallHit.entity == kWall && std::abs(kWallHit.x - 1.5) < 0.001 &&
                    kWallHit.normalX < -0.99F);
    const double kNow = scene.pose(kTarget).z;
    const RayHit3D kTargetHit = scene.physics->castRay(0, 0, kNow, 10, 0, 0, kTargets);
    RAWFRAME_EXPECT(kTargetHit.entity == kTarget && std::abs(kTargetHit.x - 4.5) < 0.001);
    RAWFRAME_EXPECT(!scene.physics->castRay(0, 0, zAt[2], 10, 0, 0, kTargets).hit);
    RAWFRAME_EXPECT(!scene.physics->castRay(0, 0, kNow, 10, 0, 0, 0x72).hit);
    // Cast back to tick 2, where the target was then, and to its surface
    // there, not here.
    const RayHit3D kBack = scene.physics->castRayAt(0, 0, zAt[2], 10, 0, 0, {.base = 2, .fraction = 0}, kTargets);
    RAWFRAME_EXPECT(kBack.hit && kBack.entity == kTarget && !kBack.discontinuous);
    RAWFRAME_EXPECT(std::abs(kBack.x - 4.5) < 0.001 && std::abs(kBack.z - zAt[2]) < 0.001);
    // Half way to tick 3: a ray just past the target's reach then misses at
    // tick 2 and hits half a tick on.
    const double kEdge = zAt[2] + 0.5 + ((zAt[3] - zAt[2]) / 4);
    RAWFRAME_EXPECT(scene.physics->castRayAt(0, 0, kEdge, 10, 0, 0, {.base = 2, .fraction = 32768}, kTargets).hit);
    RAWFRAME_EXPECT(!scene.physics->castRayAt(0, 0, kEdge, 10, 0, 0, {.base = 2, .fraction = 0}, kTargets).hit);
    // Put elsewhere by a jump: seen before it, the target is where it was, also
    // on the way to a state after it, and there once that state is reached.
    const auto kPose = *scene.schema->key<Pose3D>();
    const double kLeft = scene.pose(kTarget).z;
    scene.world.get(kTarget, kPose)->z += 20;
    RAWFRAME_EXPECT(scene.world.insert(kTarget, *scene.schema->key<world::Jumps>(), world::Jumps{1}).has_value());
    scene.run(1);
    const double kThere = scene.pose(kTarget).z;
    RAWFRAME_EXPECT(scene.physics->castRayAt(0, 0, kLeft, 10, 0, 0, {.base = 11, .fraction = 60000}, kTargets).hit);
    RAWFRAME_EXPECT(!scene.physics->castRayAt(0, 0, kThere, 10, 0, 0, {.base = 11, .fraction = 60000}, kTargets).hit);
    RAWFRAME_EXPECT(scene.physics->castRayAt(0, 0, kThere, 10, 0, 0, {.base = 12}, kTargets).hit);
    // Earlier than the history keeps: clamped, and counted.
    static_cast<void>(scene.physics->castRayAt(0, 0, 0, 10, 0, 0, {.base = 0, .fraction = 0}, kTargets));
    static_cast<void>(scene.physics->castRayAt(0, 0, 0, 10, 0, 0, {.base = 100, .fraction = 0}, kTargets));
    RAWFRAME_EXPECT(scene.physics->statistics().rewindsClamped == 1);
    // Across the front of a fast car, a centimeter behind it, where it is after
    // a step and where it was before.
    Scene road{{.gravityY = 0, .historyTicks = 16}};
    const world::EntityHandle kCar = road.body(
        Body3D{.motion = static_cast<std::uint8_t>(Motion::Kinematic), .width = 2, .height = 0.75F, .depth = 1},
        {},
        Velocity3D{.x = 30});
    road.run(2);
    const double kBefore = road.pose(kCar).x + 1.99;
    road.run(1);
    const double kFront = road.pose(kCar).x + 1.99;
    RAWFRAME_EXPECT(road.physics->castRay(kFront, 0, -5, 0, 0, 10, physics::kEveryClass).hit);
    RAWFRAME_EXPECT(
        road.physics->castRayAt(kBefore, 0, -5, 0, 0, 10, {.base = 1, .fraction = 0}, physics::kEveryClass).hit);
}

namespace {

/// Takes back all but one entity.
class AllBut final : public physics::RewindGate {
public:
    explicit AllBut(world::EntityHandle entity) noexcept : entity_(entity) {
    }
    [[nodiscard]] std::optional<std::uint64_t> since(world::EntityHandle entity) const noexcept override {
        return entity == entity_ ? std::nullopt : std::optional<std::uint64_t>{0};
    }

private:
    world::EntityHandle entity_;
};

} // namespace

RAWFRAME_TEST(ARiderIsWhereTheirSeatWasShown) {
    // A train without a body, at 18 m/s in a bend, somebody in a seat of it and
    // a lamp in their hand; a cart with a body; and one on foot.
    Scene scene{{.gravityY = 0, .historyTicks = 16}};
    const auto kAttach = *scene.schema->key<Attach3D>();
    const auto kAt = [](int tick) {
        const double kTurned = 0.01 * tick;
        return Pose3D{.x = 0.3 * tick,
                      .z = 0.05 * tick * tick,
                      .qy = static_cast<float>(std::sin(kTurned)),
                      .qw = static_cast<float>(std::cos(kTurned))};
    };
    const world::EntityHandle kTrain = *scene.world.create();
    RAWFRAME_EXPECT(scene.world.insert(kTrain, *scene.schema->key<Pose3D>(), kAt(0)).has_value());
    const Attach3D kSeat{.parent = kTrain, .x = 4, .y = 2, .z = -1};
    const world::EntityHandle kRider = *scene.world.create();
    RAWFRAME_EXPECT(scene.world.insert(kRider, kAttach, kSeat).has_value() &&
                    scene.world.insert(kRider, *scene.schema->key<Pose3D>(), Pose3D{}).has_value());
    const Attach3D kHand{.parent = kRider, .y = 0.5F};
    const world::EntityHandle kLamp = *scene.world.create();
    RAWFRAME_EXPECT(scene.world.insert(kLamp, kAttach, kHand).has_value() &&
                    scene.world.insert(kLamp, *scene.schema->key<Pose3D>(), Pose3D{}).has_value());
    const world::EntityHandle kCart = scene.body(kCrate, {.y = 50, .qw = 1}, {.x = 18});
    // One who gets into another train on the way.
    const world::EntityHandle kOther = *scene.world.create();
    const world::EntityHandle kLate = *scene.world.create();
    RAWFRAME_EXPECT(scene.world.insert(kOther, *scene.schema->key<Pose3D>(), kAt(0)).has_value() &&
                    scene.world.insert(kLate, *scene.schema->key<Pose3D>(), Pose3D{}).has_value());
    std::vector<Pose3D> carts;
    for (int tick = 0; tick < 12; ++tick) {
        scene.pose(kOther) = kAt(tick);
        if (tick == 7) {
            RAWFRAME_EXPECT(scene.world.insert(kLate, kAttach, Attach3D{.parent = kOther, .x = 1}).has_value());
        }
        scene.pose(kTrain) = kAt(tick);
        scene.run(1);
        carts.push_back(scene.pose(kCart));
    }
    const auto kNear = [](const Pose3D& a, const Pose3D& b) {
        return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z) < 1e-5 && std::abs(a.qy - b.qy) < 1e-5 &&
               std::abs(a.qw - b.qw) < 1e-5;
    };
    // What the client showed: the train between two states, three ticks apart.
    const physics::Moment kSeen{.base = 5, .fraction = 32768, .ticks = 3};
    const Pose3D kShown = placed(blended(kAt(5), kAt(8), 0.5), kSeat);
    RAWFRAME_EXPECT(kNear(scene.physics->poseAt(kRider, scene.pose(kRider), kSeen), kShown));
    RAWFRAME_EXPECT(kNear(scene.physics->poseAt(kLamp, scene.pose(kLamp), kSeen), placed(kShown, kHand)));
    RAWFRAME_EXPECT(!kNear(scene.pose(kRider), kShown));
    RAWFRAME_EXPECT(kNear(scene.physics->poseAt(kCart, scene.pose(kCart), kSeen), blended(carts[5], carts[8], 0.5)));
    // Of that train nothing is known from before: it is where it was then.
    RAWFRAME_EXPECT(kNear(scene.physics->poseAt(kLate, scene.pose(kLate), kSeen),
                          placed(kAt(7), Attach3D{.parent = kOther, .x = 1})));
    // On foot, their own client shows them and what hangs on them where they are,
    // to the bit, also after the step; so is one in a train that was never sent,
    // what the physics knows nothing of, and one in a vehicle whose body it has
    // refused since.
    const world::EntityHandle kDriver = *scene.world.create();
    RAWFRAME_EXPECT(scene.world.insert(kDriver, kAttach, Attach3D{.parent = kCart}).has_value() &&
                    scene.world.insert(kDriver, *scene.schema->key<Pose3D>(), Pose3D{}).has_value());
    scene.world.get(kCart, *scene.schema->key<Body3D>())->width = -1;
    scene.run(1);
    RAWFRAME_EXPECT(scene.physics->statistics().bodiesRefused == 1);
    const AllBut kGate{kOther};
    const Pose3D kStrange{.x = 1.0 / 3, .qx = 0.3F, .qw = 2};
    for (const auto& [kEntity, kViewer] : {std::pair{kTrain, kTrain},
                                           std::pair{kLamp, kTrain},
                                           std::pair{kLate, kTrain},
                                           std::pair{world::EntityHandle{99, 5}, kTrain},
                                           std::pair{kDriver, kTrain}}) {
        const Pose3D kThen =
            scene.physics->poseAt(kEntity, kStrange, {.base = 5, .fraction = 32768, .gate = &kGate, .viewer = kViewer});
        RAWFRAME_EXPECT(std::memcmp(&kThen, &kStrange, sizeof(Pose3D)) == 0);
    }
}

RAWFRAME_TEST(SettingsAndDocumentsAreChecked) {
    RAWFRAME_EXPECT(!Physics3D::create({.substeps = 0}).has_value());
    RAWFRAME_EXPECT(!Physics3D::create({.historyTicks = 2048}).has_value());
    // A history past 64 MiB: every body's pose kept for 1024 ticks.
    RAWFRAME_EXPECT(!Physics3D::create({.historyTicks = 1024}).has_value());
    RAWFRAME_EXPECT(Physics3D::create({.bodyCapacity = 1024, .historyTicks = 1024}).has_value());
    // A tick Maul3D cannot step, a minute or a twenty-thousandth of a second
    // long, is refused and moves nothing; one of 0.1 ms steps.
    Scene scene;
    const world::EntityHandle kFalling = scene.body(kCrate, {.y = 1});
    for (const world::TickRate kRate : {*world::TickRate::of(1, 60), *world::TickRate::of(20'000)}) {
        const auto kRan = scene.schedule->runTick(scene.world, scene.tick, kRate);
        RAWFRAME_EXPECT(kRan.has_value() && kRan->failures.size() == 1 && kRan->failures[0].system == kStepSystem &&
                        kRan->failures[0].error.code() == code(Physics3DError::InvalidSettings));
    }
    RAWFRAME_EXPECT(scene.physics->statistics().steps == 0 && scene.pose(kFalling).y == 1);
    const auto kRan = scene.schedule->runTick(scene.world, scene.tick, *world::TickRate::of(10'000));
    RAWFRAME_EXPECT(kRan.has_value() && kRan->failures.empty());
    RAWFRAME_EXPECT(scene.physics->statistics().steps == 1 && scene.pose(kFalling).y < 1);
    // Each capacity within 2^20, but more shapes than one world can
    // snapshot: refused as a world there is no room for, its message
    // naming the bound as well as memory.
    const auto kHuge = Physics3D::create({.shapeCapacity = 1U << 20U});
    RAWFRAME_EXPECT(!kHuge.has_value() && kHuge.error().code() == code(Physics3DError::Capacity) &&
                    kHuge.error().errorClass() == result::ErrorClass::ResourceExhausted &&
                    kHuge.error().description().find("past what one world can hold") != std::string_view::npos);
    const auto kBad = Physics3D::create({.collision = {.classes = {{0x1, "one"}, {0x1, "again"}}}});
    RAWFRAME_EXPECT(!kBad.has_value() && kBad.error().code() == physics::code(physics::PhysicsError::InvalidDocument));
}

RAWFRAME_TEST(AShapeSweptAndAShapeOverlappedFindTheirBodies) {
    constexpr std::uint64_t kMarked = 0x81;
    Scene scene{{.gravityY = 0,
                 .collision = {.classes = {{kMarked, "marked"}},
                               .rules = {{kMarked, kMarked, physics::CollisionRule::Trigger}}}}};
    const Body3D kBlock{.motion = static_cast<std::uint8_t>(Motion::Static),
                        .shape = static_cast<std::uint8_t>(Shape::Box),
                        .width = 0.5F,
                        .height = 0.5F,
                        .depth = 0.5F};
    Body3D marked = kBlock;
    marked.collisionClass = kMarked;
    const world::EntityHandle kFirst = scene.body(kBlock, {.x = 2});
    const world::EntityHandle kSecond = scene.body(marked, {.x = 5});
    scene.run(1);
    // A sphere of a quarter meter just over the first block grazes its top.
    const RayHit3D kSwept = scene.physics->castSphere(-2, 0.7, 0, 0.25F, 10, 0, 0, physics::kEveryClass);
    RAWFRAME_EXPECT(kSwept.hit && kSwept.entity == kFirst && !kSwept.inside && kSwept.fraction < 0.5F);
    RAWFRAME_EXPECT(scene.physics->castSphere(-2, 0.7, 0, 0.25F, 10, 0, 0, kMarked).entity == kSecond);
    // Started inside: met there, with no normal.
    const RayHit3D kInside = scene.physics->castSphere(2, 0, 0, 0.1F, 1, 0, 0, physics::kEveryClass);
    RAWFRAME_EXPECT(kInside.hit && kInside.inside && kInside.entity == kFirst && kInside.fraction == 0);
    std::vector<world::EntityHandle> found;
    scene.physics->overlapSphere(3.5, 0, 0, 1.2F, physics::kEveryClass, found);
    RAWFRAME_EXPECT(found.size() == 2 && found[0] == kFirst && found[1] == kSecond);
    scene.physics->overlapSphere(3.5, 0, 0, 0.8F, physics::kEveryClass, found);
    RAWFRAME_EXPECT(found.empty());
    scene.physics->overlapSphere(3.5, 0, 0, 1.2F, kMarked, found);
    RAWFRAME_EXPECT(found.size() == 1 && found[0] == kSecond);
    // A stick two meters long, upright a meter and more before the first block:
    // lying down it reaches the block, and going up it meets its underside.
    constexpr Pose3D kLying{.x = 0.7, .qz = 0.70710677F, .qw = 0.70710677F};
    for (const Shape kShape : {Shape::Box, Shape::Capsule, Shape::Cylinder}) {
        const Probe3D kStick{.shape = static_cast<std::uint8_t>(kShape), .width = 0.1F, .height = 1, .depth = 0.1F};
        scene.physics->overlapShape(kStick, {.x = 0.7}, physics::kEveryClass, found);
        RAWFRAME_EXPECT(found.empty());
        scene.physics->overlapShape(kStick, kLying, physics::kEveryClass, found);
        RAWFRAME_EXPECT(found.size() == 1 && found[0] == kFirst);
        RAWFRAME_EXPECT(!scene.physics->castShape(kStick, {.x = 0.7, .y = -3}, {0, 6, 0}, physics::kEveryClass).hit);
        Pose3D under = kLying;
        under.y = -3;
        const RayHit3D kUp = scene.physics->castShape(kStick, under, {0, 6, 0}, physics::kEveryClass);
        RAWFRAME_EXPECT(kUp.entity == kFirst && std::abs(kUp.fraction - 0.4F) < 0.01F && kUp.normalY < -0.9F);
    }
    // Everything along a ray, the nearest first and each body once, though the
    // second has a sensor twin.
    std::vector<RayHit3D> hits;
    const auto kEach = [&](std::uint64_t among, std::uint32_t index) {
        scene.physics->castRayEach(-2, 0, 0, 10, 0, 0, among, hits);
        return index < hits.size() ? hits[index] : RayHit3D{};
    };
    RAWFRAME_EXPECT(kEach(physics::kEveryClass, 0).entity == kFirst);
    RAWFRAME_EXPECT(kEach(physics::kEveryClass, 1).entity == kSecond);
    RAWFRAME_EXPECT(std::abs(kEach(physics::kEveryClass, 1).fraction - 0.65F) < 0.001F);
    RAWFRAME_EXPECT(!kEach(physics::kEveryClass, 2).hit && kEach(kMarked, 0).entity == kSecond);
    // And along the sweep of a shape, met as much sooner as it is wide.
    const Probe3D kRound{.width = 0.5F};
    const auto kAlong = [&](std::uint32_t index) {
        scene.physics->castShapeEach(kRound, {.x = -2}, {10, 0, 0}, physics::kEveryClass, hits);
        return index < hits.size() ? hits[index] : RayHit3D{};
    };
    RAWFRAME_EXPECT(kAlong(0).entity == kFirst && kAlong(1).entity == kSecond && !kAlong(2).hit);
    // But for the one that asks, which would be the first.
    const Probe3D kSelf{.width = 0.5F, .without = kFirst};
    RAWFRAME_EXPECT(scene.physics->castShape(kSelf, {.x = -2}, {10, 0, 0}, physics::kEveryClass).entity == kSecond);
    RAWFRAME_EXPECT(scene.physics->toldLast() == 3);
    scene.physics->overlapShape(kSelf, {.x = 1.4}, physics::kEveryClass, found);
    RAWFRAME_EXPECT(found.empty() && scene.physics->toldLast() == 1);
    RAWFRAME_EXPECT(std::abs(kAlong(1).fraction - 0.6F) < 0.001F);
    // Many at once, more than the first room the query makes.
    for (int index = 0; index < 40; ++index) {
        scene.body(kBlock, {.x = 20 + (index % 8) * 1.1, .z = (index / 8) * 1.1});
    }
    scene.run(1);
    scene.physics->overlapSphere(24, 0, 2.2, 10, physics::kEveryClass, found);
    RAWFRAME_EXPECT(found.size() == 40);
}

namespace {

/// A flat square `size` meters across on y = 0, of `cells` by `cells` quads,
/// facing up, as many of them of each of `materials` in turn, from -Z on.
std::shared_ptr<const mesh::Mesh>
grid(std::uint32_t cells, float size, const std::vector<std::uint64_t>& materials = {0}) {
    mesh::Shape out;
    const float kStep = size / static_cast<float>(cells);
    for (std::uint32_t z = 0; z <= cells; ++z) {
        for (std::uint32_t x = 0; x <= cells; ++x) {
            out.positions.push_back(
                {(-size / 2) + (static_cast<float>(x) * kStep), 0.0F, (-size / 2) + (static_cast<float>(z) * kStep)});
        }
    }
    for (std::uint32_t z = 0; z < cells; ++z) {
        for (std::uint32_t x = 0; x < cells; ++x) {
            const std::uint32_t kA = (z * (cells + 1)) + x;
            const std::uint32_t kC = kA + cells + 1;
            out.indices.insert(out.indices.end(), {kA, kC, kA + 1, kA + 1, kC, kC + 1});
        }
    }
    const auto kEach = static_cast<std::uint32_t>(out.indices.size() / materials.size());
    for (const std::uint64_t kMaterial : materials) {
        out.parts.push_back({.firstIndex = static_cast<std::uint32_t>(out.parts.size()) * kEach,
                             .indexCount = kEach,
                             .material = kMaterial});
    }
    return std::make_shared<const mesh::Mesh>(*mesh::cooked(out));
}

constexpr std::uint64_t kFloorMesh = 0xF1;

constexpr Body3D kMeshBody{.motion = static_cast<std::uint8_t>(Motion::Static),
                           .shape = static_cast<std::uint8_t>(Shape::Mesh),
                           .friction = 0.6F};

world::EntityHandle meshBody(Scene& scene, const Pose3D& pose, std::uint64_t mesh, const Body3D& body = kMeshBody) {
    const world::EntityHandle kEntity = scene.body(body, pose);
    RAWFRAME_EXPECT(scene.world.insert(kEntity, *scene.schema->key<Mesh3D>(), Mesh3D{.mesh = mesh}).has_value());
    return kEntity;
}

/// A World's physics with the ground as its floor's mesh, one mesh shape at most.
Physics3DSettings floorOf(const terrain::Ground& land) {
    auto drawn = std::make_shared<const mesh::Mesh>(*terrain::meshOf(land));
    return {.meshCapacity = 1,
            .meshes = {{.id = kFloorMesh, .mesh = drawn, .ground = std::make_shared<const terrain::Ground>(land)}}};
}

} // namespace

RAWFRAME_TEST(TheTrunksOfAStandAreMet) {
    // A post half a meter thick, and a dome wider than it is high.
    const auto kTrunks = std::make_shared<const std::vector<Trunk>>(std::vector<Trunk>{
        {.at = {10, 0, 0}, .radius = 0.5F, .height = 9}, {.at = {0, 0, 20}, .radius = 3, .height = 1}});
    Scene scene{{.gravityY = 0, .shapeCapacity = 2, .stands = {{.id = kFloorMesh, .trunks = kTrunks}}}};
    // Turned a quarter, which leaves the trunks where they are drawn.
    const float kHalf = std::sqrt(0.5F);
    const world::EntityHandle kWood =
        meshBody(scene, {.x = 1000, .y = 5, .z = -40, .qy = kHalf, .qw = kHalf}, kFloorMesh);
    const world::EntityHandle kRolling =
        scene.body({.motion = static_cast<std::uint8_t>(Motion::Dynamic), .width = 0.25F, .density = 1},
                   {.x = 1006, .y = 5.25, .z = -40});
    scene.velocity(kRolling) = Velocity3D{.x = 5};
    scene.run(120);
    // Against the post's side, as wide near its foot as above.
    RAWFRAME_EXPECT(std::abs(scene.pose(kRolling).x - 1009.25) < 0.02);
    const auto kDown = [&scene](double x, double z) {
        return scene.physics->castRay(x, 20, z, 0, -30, 0, physics::kEveryClass);
    };
    // Which stays the entity's own, and makes no body again.
    RAWFRAME_EXPECT(scene.pose(kWood).qy == kHalf && scene.pose(kWood).qw == kHalf &&
                    scene.physics->statistics().bodiesMade == 2);
    const RayHit3D kTop = kDown(1010, -40);
    RAWFRAME_EXPECT(kTop.hit && kTop.entity == kWood && std::abs(kTop.y - 14) < 0.001);
    const RayHit3D kDome = kDown(1000, -20);
    RAWFRAME_EXPECT(kDome.hit && kDome.entity == kWood && std::abs(kDome.y - 6) < 0.001);
    // Cast back in time it stands as it does now.
    const RayHit3D kThen = scene.physics->castRayAt(1010, 20, -40, 0, -30, 0, {.base = 90}, physics::kEveryClass);
    RAWFRAME_EXPECT(kThen.hit && kThen.entity == kWood && std::abs(kThen.y - 14) < 0.001);
    // The navmesh's ground has both where they stand, facing up.
    StaticGeometry geometry;
    scene.physics->staticGeometry(geometry);
    RAWFRAME_EXPECT(geometry.shapes.size() == 1 && geometry.shapes[0].entity == kWood);
    const auto& kLow = geometry.shapes[0].low;
    const auto& kHigh = geometry.shapes[0].high;
    RAWFRAME_EXPECT(std::abs(kLow[0] - 997) < 0.001 && std::abs(kLow[2] + 40.5) < 0.001);
    RAWFRAME_EXPECT(std::abs(kHigh[0] - 1010.5) < 0.001 && std::abs(kHigh[1] - 14) < 0.001 &&
                    std::abs(kHigh[2] + 17) < 0.001);
    double facing = 0;
    for (std::size_t at = 0; at + 2 < geometry.indices.size(); at += 3) {
        const auto& kA = geometry.vertices[static_cast<std::size_t>(geometry.indices[at])];
        const auto& kB = geometry.vertices[static_cast<std::size_t>(geometry.indices[at + 1])];
        const auto& kC = geometry.vertices[static_cast<std::size_t>(geometry.indices[at + 2])];
        facing += ((kB[2] - kA[2]) * (kC[0] - kA[0])) - ((kB[0] - kA[0]) * (kC[2] - kA[2]));
    }
    // Twice the areas of both octagons, seen from above.
    RAWFRAME_EXPECT(std::abs(facing - (4 * std::sqrt(2.0) * (0.25 + 9))) < 0.01);
    // More than there may be, one without a size, and one past 10 km.
    const auto kRefused = [](std::vector<Trunk> trunks) {
        const auto kMade = Physics3D::create(
            {.stands = {{.id = 1, .trunks = std::make_shared<const std::vector<Trunk>>(std::move(trunks))}},
             .trunkCapacity = 1});
        return kMade.has_value() ? std::optional<result::ErrorCode>{} : std::optional{kMade.error().code()};
    };
    const Trunk kOne{.radius = 1, .height = 1};
    RAWFRAME_EXPECT(!kRefused({kOne}).has_value() && kRefused({kOne, kOne}) == code(Physics3DError::Capacity));
    RAWFRAME_EXPECT(kRefused({{.radius = 1, .height = 0}}) == code(Physics3DError::InvalidSettings) &&
                    kRefused({{.at = {10'001, 0, 0}, .radius = 1, .height = 1}}) ==
                        code(Physics3DError::InvalidSettings));
}

RAWFRAME_TEST(ATerrainIsMetWhereItIsSampled) {
    // 301 by 151 samples, more along X than one height field takes, so rough
    // that a cell split the other way would be centimeters off in its middle,
    // with one hole; more triangles than one mesh shape may have.
    terrain::Ground land;
    land.terrain.columns = 301;
    land.terrain.rows = 151;
    for (std::uint32_t row = 0; row < 151; ++row) {
        for (std::uint32_t column = 0; column < 301; ++column) {
            land.terrain.heights.push_back(static_cast<std::int32_t>(((column * 7919U) + (row * 104729U)) % 1500U));
        }
    }
    land.terrain.holes.assign(std::size_t{300} * 150, 0);
    land.terrain.holes[(std::size_t{20} * 300) + 280] = 1;
    Scene scene{floorOf(land)};
    const world::EntityHandle kFloor = meshBody(scene, {.x = 1000, .y = 5, .z = -40}, kFloorMesh);
    scene.run(1);
    const auto kDown = [&scene](double across, double along) {
        return scene.physics->castRay(1000 + across, 10, -40 + along, 0, -10, 0, physics::kEveryClass);
    };
    // A ray meets the ground where heightAt has it, in cells of both
    // diagonals and off them, on both sides of where the two fields meet.
    std::size_t missed = 0;
    for (std::uint32_t row = 0; row < 150; row += 3) {
        for (std::uint32_t column = 1; column < 280; column += 3) {
            for (const auto& [kX, kZ] : {std::pair{0.2, 0.7}, std::pair{0.7, 0.2}, std::pair{0.45, 0.5}}) {
                const RayHit3D kHit = kDown(column + kX, row + kZ);
                const auto kHeight = terrain::heightAt(land.terrain, column + kX, row + kZ);
                missed += kHit.hit && kHit.entity == kFloor && kHeight.has_value() &&
                                  std::abs(kHit.y - (5 + *kHeight)) < 0.002
                              ? 0
                              : 1;
            }
        }
    }
    // Nor does one pass between the cells or the fields at whole meters.
    for (std::uint32_t row = 1; row < 150; ++row) {
        for (std::uint32_t column = 1; column < 280; ++column) {
            missed += kDown(column, row).hit && kDown(column, row + 0.35).hit && kDown(column + 0.35, row).hit ? 0 : 1;
        }
    }
    RAWFRAME_EXPECT(missed == 0);
    RAWFRAME_EXPECT(!kDown(280.5, 20.5).hit && kDown(281.5, 20.5).hit);
    // The navmesh bakes from the same triangles, the hole's two left out.
    StaticGeometry geometry;
    scene.physics->staticGeometry(geometry);
    RAWFRAME_EXPECT(geometry.shapes.size() == 1 && geometry.indices.size() == ((std::size_t{300} * 150) - 1) * 6);
}

RAWFRAME_TEST(ATerrainOfTheWidestCellsIsMetToItsFarSide) {
    // As many samples as a terrain's document may have, of the widest cells:
    // 25.4 km, past where Maul3D places a second shape on the body.
    terrain::Ground land{.terrain = {.columns = 255, .rows = 2, .cell = 100}};
    land.terrain.heights.assign(510, 1000);
    Scene scene{floorOf(land)};
    const world::EntityHandle kFloor = meshBody(scene, {}, kFloorMesh);
    scene.run(1);
    RAWFRAME_EXPECT(scene.physics->castRay(25'350, 5, 50, 0, -10, 0, physics::kEveryClass).entity == kFloor);
    // One that would need such a second shape is refused, not fallen through.
    land.terrain.columns = 256;
    land.terrain.heights.assign(512, 1000);
    const auto kWider = Physics3D::create(floorOf(land));
    RAWFRAME_EXPECT(!kWider.has_value() && kWider.error().code() == code(Physics3DError::InvalidSettings));
}

RAWFRAME_TEST(AMeshHoldsWhatFallsOnIt) {
    const auto kPlay = [](Scene& scene) {
        const world::EntityHandle kFloor = meshBody(scene, {.y = 1}, kFloorMesh);
        const world::EntityHandle kBallEntity = scene.body(kBall, {.x = 0.3, .y = 4, .z = -0.2});
        scene.run(240);
        return std::tuple{kFloor, kBallEntity, scene.physics->digest()};
    };
    const Physics3DSettings kSettings{.meshes = {{.id = kFloorMesh, .mesh = grid(8, 10)}}};
    Scene scene{kSettings};
    const auto [kFloor, kBallEntity, kDigest] = kPlay(scene);
    // At the body's pose, not the mesh's origin.
    RAWFRAME_EXPECT(std::abs(scene.pose(kBallEntity).y - 1.25) < 0.02);
    const RayHit3D kDown = scene.physics->castRay(2, 3, 2, 0, -5, 0, physics::kEveryClass);
    RAWFRAME_EXPECT(kDown.hit && kDown.entity == kFloor && std::abs(kDown.y - 1) < 0.001 && kDown.normalY > 0.99F);
    // From below, the back of the triangles: nothing.
    RAWFRAME_EXPECT(!scene.physics->castRay(2, 0, 2, 0, 5, 0, physics::kEveryClass).hit);
    RAWFRAME_EXPECT(scene.physics->statistics().bodiesMade == 2);
    // Again to the bit, of what is solid of it alone, as a server holds it.
    Scene again{{.meshes = {{.id = kFloorMesh, .solid = solidOf(kSettings.meshes[0])}}}};
    RAWFRAME_EXPECT(std::get<2>(kPlay(again)) == kDigest);
    // And however fine its triangles are: thousands under one box, which
    // stays level.
    Scene fine{{.meshes = {{.id = kFloorMesh, .mesh = grid(80, 2)}}}};
    static_cast<void>(meshBody(fine, {}, kFloorMesh));
    const world::EntityHandle kWide = fine.body(kCrate, {.y = 0.6});
    fine.run(180);
    RAWFRAME_EXPECT(std::abs(fine.pose(kWide).y - 0.5) < 0.01 && fine.pose(kWide).qw > 0.9999F);
}

RAWFRAME_TEST(AHitSaysWhatTheGroundIsOf) {
    // Two layers in stripes of three cells, with a hole; and a floor of two
    // parts, one of a material and one of none.
    constexpr std::uint64_t kGrass = 0xA1E8;
    constexpr std::uint64_t kRock = 0xD42B;
    terrain::Ground land{.terrain = {.columns = 13, .rows = 13}};
    land.terrain.layers = {{.name = "grass", .material = kGrass}, {.name = "rock", .material = kRock}};
    land.terrain.heights.assign(std::size_t{13} * 13, 0);
    land.terrain.holes.assign(std::size_t{12} * 12, 0);
    land.terrain.holes[14] = 1;
    for (std::uint32_t sample = 0; sample < 13 * 13; ++sample) {
        const std::uint8_t kOfRock = (sample % 13) / 3 % 2 == 1 ? 255 : 0;
        land.terrain.weights.push_back(static_cast<std::uint8_t>(255 - kOfRock));
        land.terrain.weights.push_back(kOfRock);
    }
    constexpr std::uint64_t kParted = 0x77;
    Physics3DSettings settings = floorOf(land);
    settings.historyTicks = 4;
    settings.meshCapacity = 8;
    settings.meshes.push_back({.id = kParted, .mesh = grid(2, 4, {0, kRock})});
    Scene scene{settings};
    static_cast<void>(meshBody(scene, {}, kFloorMesh));
    static_cast<void>(meshBody(scene, {.x = -10}, kParted));
    static_cast<void>(scene.body(kGround, {.y = -20}));
    scene.run(2);
    const auto kRay = [&scene](double x, double z) {
        return scene.physics->castRay(x, 1, z, 0, -40, 0, physics::kEveryClass);
    };
    std::size_t wrong = 0;
    for (std::uint32_t row = 0; row < 12; ++row) {
        for (std::uint32_t column = 0; column < 12; ++column) {
            const std::uint64_t kLayer =
                land.terrain.layers[terrain::strongestLayer(land.terrain, column, row)].material;
            const std::uint64_t kWanted = row == 1 && column == 2 ? 0 : kLayer;
            wrong += kRay(column + 0.3, row + 0.6).material == kWanted ? 0 : 1;
            wrong += kRay(column + 0.6, row + 0.3).material == kWanted ? 0 : 1;
        }
    }
    RAWFRAME_EXPECT(wrong == 0);
    // Swept, and back in time, the same.
    RAWFRAME_EXPECT(scene.physics->castSphere(4.5, 1, 6.5, 0.1F, 0, -4, 0, physics::kEveryClass).material == kRock);
    RAWFRAME_EXPECT(scene.physics->castRayAt(4.5, 1, 6.5, 0, -4, 0, {.base = 0}, physics::kEveryClass).material ==
                    kRock);
    RAWFRAME_EXPECT(kRay(-10.5, -1).material == 0 && kRay(-10.5, 1).material == kRock);
    // Ten materials, in a floor of squares and in a ground.
    std::vector<std::uint64_t> many;
    terrain::Ground wide{.terrain = {.columns = 11, .rows = 2}};
    wide.terrain.heights.assign(22, 0);
    wide.terrain.weights.assign(std::size_t{22} * 10, 0);
    for (std::uint32_t each = 0; each < 10; ++each) {
        many.push_back(100 + each);
        wide.terrain.layers.push_back({.name = {}, .material = 100 + each});
        wide.terrain.weights[(std::size_t{each} * 10) + each] = 255;
        wide.terrain.weights[(std::size_t{11 + each} * 10) + each] = 255;
    }
    wide.terrain.weights[(std::size_t{10} * 10) + 9] = 255;
    wide.terrain.weights[(std::size_t{21} * 10) + 9] = 255;
    settings = floorOf(wide);
    settings.meshCapacity = 8;
    settings.meshes.push_back({.id = kParted, .mesh = grid(10, 10, many)});
    Scene more{settings};
    static_cast<void>(meshBody(more, {}, kFloorMesh));
    static_cast<void>(meshBody(more, {.x = -10}, kParted));
    more.run(1);
    std::size_t other = 0;
    for (std::uint32_t each = 0; each < 10; ++each) {
        const auto kWide = more.physics->castRay(each + 0.3, 1, 0.6, 0, -4, 0, physics::kEveryClass);
        const auto kSquares = more.physics->castRay(-10.3, 1, each - 4.6, 0, -4, 0, physics::kEveryClass);
        other += kSquares.material == 100 + each ? 0 : 1;
        other += kWide.material == wide.terrain.layers[terrain::strongestLayer(wide.terrain, each, 0)].material ? 0 : 1;
    }
    RAWFRAME_EXPECT(other == 0);
}

RAWFRAME_TEST(AMeshThatIsASensorIsAskedAndTouchesNothing) {
    // A river's surface over its bed.
    constexpr std::uint64_t kWater = 0xF7;
    Scene scene{{.meshes = {{.id = kFloorMesh, .mesh = grid(8, 10)}},
                 .collision = {.classes = {{.id = kWater, .name = "water"}}}}};
    Body3D water = kMeshBody;
    water.sensor = true;
    water.collisionClass = kWater;
    const world::EntityHandle kSurface = meshBody(scene, {.y = 2}, kFloorMesh, water);
    static_cast<void>(meshBody(scene, {}, kFloorMesh));
    const world::EntityHandle kBallEntity = scene.body(kBall, {.x = 1, .y = 4, .z = 1});
    std::uint32_t touched = 0;
    for (int tick = 0; tick < 60; ++tick) {
        scene.run(1);
        touched += scene.pose(kBallEntity).y > 1
                       ? scene.contact(kBallEntity).touching + scene.contact(kBallEntity).overlapping
                       : 0;
    }
    scene.run(120);
    RAWFRAME_EXPECT(touched == 0 && std::abs(scene.pose(kBallEntity).y - 0.25) < 0.02);
    const RayHit3D kLevel = scene.physics->castRay(2, 5, 3, 0, -10, 0, kWater);
    RAWFRAME_EXPECT(kLevel.entity == kSurface && std::abs(kLevel.y - 2) < 0.001);
    // From just under it, the bed: how deep it is.
    RAWFRAME_EXPECT(std::abs(scene.physics->castRay(2, kLevel.y - 0.001, 3, 0, -10, 0, physics::kEveryClass).y) <
                    0.001);
    // Nor for a camera's sphere, but for one of a class that collides with it.
    // A ball on the way is none that stands still.
    const auto kClear = [&scene](std::uint64_t as) {
        return scene.physics->clearOf({1, 6, 1}, 0.5F, {0, -10, 0}, as);
    };
    RAWFRAME_EXPECT(std::abs(kClear(0) - 0.55F) < 0.001F && std::abs(kClear(kWater) - 0.35F) < 0.001F);
    RAWFRAME_EXPECT(kClear(0xBAD) == 1 && scene.physics->clearOf({1, 0.2, 1}, 0.5F, {0, 10, 0}, 0) == 0);
    // No ground to walk on, nor for a character that comes from above.
    const world::EntityHandle kWalker = scene.character({.x = -2, .y = 3, .z = -2});
    for (int tick = 0; tick < 120; ++tick) {
        scene.walk(kWalker, 0);
    }
    RAWFRAME_EXPECT(scene.pose(kWalker).y < 1);
    StaticGeometry geometry;
    scene.physics->staticGeometry(geometry);
    RAWFRAME_EXPECT(geometry.shapes.size() == 1);
}

RAWFRAME_TEST(AMeshPastOneShapeIsMadeOfPieces) {
    // 80,000 triangles: more than Maul3D takes in one shape.
    Scene scene{{.meshes = {{.id = kFloorMesh, .mesh = grid(200, 100)}}}};
    const world::EntityHandle kFloor = meshBody(scene, {}, kFloorMesh);
    const world::EntityHandle kNear = scene.body(kBall, {.x = -45, .y = 2, .z = -45});
    const world::EntityHandle kFar = scene.body(kBall, {.x = 45, .y = 2, .z = 45});
    scene.run(180);
    RAWFRAME_EXPECT(std::abs(scene.pose(kNear).y - 0.25) < 0.02 && std::abs(scene.pose(kFar).y - 0.25) < 0.02);
    // Beside each ball, down to the piece under it.
    for (const double kAt : {-44.0, 44.0}) {
        const RayHit3D kHit = scene.physics->castRayAt(kAt, 3, kAt, 0, -5, 0, {.base = 179}, physics::kEveryClass);
        RAWFRAME_EXPECT(kHit.hit && kHit.entity == kFloor);
    }
}

RAWFRAME_TEST(ABodyTellsHowFarItsShapeReachesFromItsOrigin) {
    // A box reaches its far corner, however it is turned; a sphere its
    // radius; a mesh its farthest vertex, here a corner of a square ten
    // meters across. An entity without a body, and a body refused, reach
    // nothing.
    Scene scene{{.meshes = {{.id = kFloorMesh, .mesh = grid(8, 10)}}}};
    Body3D box = kGround;
    box.width = 1;
    box.height = 2;
    box.depth = 2;
    const world::EntityHandle kBox = scene.body(box, {.x = 100, .qy = 0.7071F, .qw = 0.7071F});
    const world::EntityHandle kBallEntity = scene.body(kBall, {.x = -100, .y = 5});
    const world::EntityHandle kFloor = meshBody(scene, {.z = 100}, kFloorMesh);
    Body3D flat = kGround;
    flat.height = 0;
    const world::EntityHandle kRefused = scene.body(flat, {.z = -100});
    const world::EntityHandle kBodiless = *scene.world.create();
    scene.run(1);
    RAWFRAME_EXPECT(scene.physics->statistics().bodiesRefused == 1);
    RAWFRAME_EXPECT(std::abs(scene.physics->reach(kBox) - 3) < 1e-6);
    RAWFRAME_EXPECT(std::abs(scene.physics->reach(kBallEntity) - 0.25) < 1e-6);
    RAWFRAME_EXPECT(std::abs(scene.physics->reach(kFloor) - std::sqrt(50.0)) < 1e-5);
    RAWFRAME_EXPECT(scene.physics->reach(kRefused) == 0);
    RAWFRAME_EXPECT(scene.physics->reach(kBodiless) == 0);
}

RAWFRAME_TEST(AMeshBodyIsStaticAndNamesAKnownMesh) {
    Scene scene{{.meshes = {{.id = kFloorMesh, .mesh = grid(2, 4)}}}};
    scene.meansRefusals = true;
    Body3D moving = kMeshBody;
    moving.motion = static_cast<std::uint8_t>(Motion::Dynamic);
    static_cast<void>(meshBody(scene, {}, kFloorMesh, moving));
    const world::EntityHandle kUnknown = meshBody(scene, {}, 0xF2);
    static_cast<void>(scene.body(kMeshBody, {}));
    static_cast<void>(scene.body(Body3D{.width = 20'000, .height = 1, .depth = 1}, {}));
    // Each said in the log once, since what meets it passes through, and for
    // what it is where Maul3D refused it, like the one of 20 km, not for
    // want of room.
    struct Told final : diagnostics::Sink {
        std::size_t warnings = 0;
        std::size_t own = 0;
        void accept(const diagnostics::Record& record) noexcept override {
            warnings += record.severity == diagnostics::Severity::Warning ? 1 : 0;
            own += record.fields.back().value.text.contains("none a body can have") ? 1 : 0;
        }
    } told;
    diagnostics::Sink* const kSinks[] = {&told};
    diagnostics::Router router{{}, kSinks};
    for (int tick = 0; tick < 2; ++tick) {
        RAWFRAME_EXPECT(
            scene.schedule->runTick(scene.world, scene.tick, *world::TickRate::of(60), router.emitter()).has_value());
    }
    RAWFRAME_EXPECT(told.warnings == 4 && told.own == 4);
    RAWFRAME_EXPECT(scene.physics->statistics().bodiesRefused == 4 && scene.physics->statistics().bodiesMade == 0);
    // Named again, a mesh that is known: made.
    scene.world.get(kUnknown, *scene.schema->key<Mesh3D>())->mesh = kFloorMesh;
    scene.run(1);
    RAWFRAME_EXPECT(scene.physics->statistics().bodiesMade == 1);

    const auto kFlat = grid(2, 4);
    mesh::Mesh broken = *kFlat;
    broken.indices[0] = 99;
    for (const std::vector<BodyMesh>& kMeshes :
         {std::vector<BodyMesh>{{.id = 1, .mesh = kFlat}, {.id = 1, .mesh = kFlat}},
          std::vector<BodyMesh>{{.id = 0, .mesh = kFlat}},
          std::vector<BodyMesh>{{.id = 1, .mesh = nullptr}},
          std::vector<BodyMesh>{{.id = 1, .mesh = std::make_shared<const mesh::Mesh>(broken)}}}) {
        const auto kRefused = Physics3D::create({.meshes = kMeshes});
        RAWFRAME_EXPECT(!kRefused.has_value() && kRefused.error().code() == code(Physics3DError::InvalidSettings));
    }
}

RAWFRAME_TEST(AConstantForceActsEveryStepInTheFrameItIsGiven) {
    // A crate of one kilogram held up against gravity by ten newtons.
    Scene scene;
    const world::EntityHandle kHeld = scene.body(kCrate, {.y = 3, .qw = 1});
    RAWFRAME_EXPECT(scene.world.insert(kHeld, *scene.schema->key<Force3D>(), Force3D{.y = 10}).has_value());
    scene.run(60);
    RAWFRAME_EXPECT(std::abs(scene.pose(kHeld).y - 3) < 0.01 && scene.physics->statistics().forcesApplied == 60);

    // In the body's frame, turned a quarter about z, its +y pushes along -x.
    const float kHalf = std::numbers::pi_v<float> / 4;
    const world::EntityHandle kTurned =
        scene.body(kCrate, {.x = 5, .y = 3, .qz = std::sin(kHalf), .qw = std::cos(kHalf)});
    RAWFRAME_EXPECT(
        scene.world.insert(kTurned, *scene.schema->key<Force3D>(), Force3D{.y = 20, .local = true}).has_value());
    scene.run(30);
    RAWFRAME_EXPECT(scene.pose(kTurned).x < 5 - 0.5 && scene.velocity(kTurned).x < -5);

    // Off its center, a force turns the body as well; a torque turns it alone.
    const world::EntityHandle kPushed = scene.body(kCrate, {.x = -5, .y = 3, .qw = 1});
    RAWFRAME_EXPECT(
        scene.world
            .insert(kPushed, *scene.schema->key<Force3D>(), Force3D{.x = 5, .y = 10, .pointY = 0.5F, .atPoint = true})
            .has_value());
    const world::EntityHandle kSpun = scene.body(kCrate, {.x = -10, .y = 3, .qw = 1});
    RAWFRAME_EXPECT(
        scene.world.insert(kSpun, *scene.schema->key<Force3D>(), Force3D{.y = 10, .torqueY = 1}).has_value());
    scene.run(10);
    RAWFRAME_EXPECT(scene.velocity(kPushed).x > 0.5F && scene.velocity(kPushed).angularZ < -0.5F);
    RAWFRAME_EXPECT(scene.velocity(kSpun).angularY > 0.5F && std::abs(scene.pose(kSpun).y - 3) < 0.01);

    // A kinematic body takes none of it, nor does a force past 1e20.
    const world::EntityHandle kStill = scene.body(Body3D{.motion = static_cast<std::uint8_t>(Motion::Kinematic),
                                                         .shape = static_cast<std::uint8_t>(Shape::Box),
                                                         .width = 0.5F,
                                                         .height = 0.5F,
                                                         .depth = 0.5F},
                                                  {.x = 10, .y = 3, .qw = 1});
    RAWFRAME_EXPECT(scene.world.insert(kStill, *scene.schema->key<Force3D>(), Force3D{.y = 10}).has_value());
    const world::EntityHandle kHuge = scene.body(kCrate, {.x = 15, .y = 3, .qw = 1});
    RAWFRAME_EXPECT(scene.world.insert(kHuge, *scene.schema->key<Force3D>(), Force3D{.y = 1e30F}).has_value());
    const std::uint64_t kBefore = scene.physics->statistics().forcesApplied;
    scene.run(10);
    RAWFRAME_EXPECT(scene.pose(kStill).y == 3 && scene.pose(kHuge).y < 3);
    RAWFRAME_EXPECT(scene.physics->statistics().forcesApplied - kBefore == 40);
}

RAWFRAME_TEST(TheAirTakesABodyUpToItsSpeedAndLetsItSleep) {
    // A wind of 10 m/s along x and no gravity: of the ten, 10 / (1 + 0.6 * 10)
    // are left between a crate of a kilogram and a square meter and the air
    // after a second. One of ten grams comes up to the wind and never past it,
    // and one that holds nothing against the air stands.
    const auto kAir = std::make_shared<wind::Field>(wind::Wind{.velocityX = 10}, std::span<const wind::Placed>{});
    Scene scene{Physics3DSettings{.gravityY = 0, .air = kAir}};
    const auto kDragged = [](Scene& in, const Body3D& body, const Pose3D& pose, float area) {
        const world::EntityHandle kMade = in.body(body, pose);
        RAWFRAME_EXPECT(in.world.insert(kMade, *in.schema->key<AirDrag3D>(), AirDrag3D{.area = area}).has_value());
        return kMade;
    };
    Body3D paper = kCrate;
    paper.density = 0.01F;
    const world::EntityHandle kLoaded = kDragged(scene, kCrate, {.qw = 1}, 1);
    const world::EntityHandle kPaper = kDragged(scene, paper, {.z = 5, .qw = 1}, 1);
    const world::EntityHandle kNothing = kDragged(scene, kCrate, {.z = 10, .qw = 1}, -1);
    float most = 0;
    for (int tick = 0; tick < 60; ++tick) {
        scene.run(1);
        most = std::max(most, scene.velocity(kPaper).x);
    }
    RAWFRAME_EXPECT(std::abs(scene.velocity(kLoaded).x - (10 - (10 / 7.0F))) < 0.01F && scene.pose(kNothing).x == 0);
    RAWFRAME_EXPECT(most > 9.9F && most <= 10.0001F);

    // In a wind that friction holds it against, a crate sleeps, and one that
    // falls has a greatest speed. A little more wind lets the crate sleep on;
    // a storm wakes it and takes it along.
    const auto kShifting = std::make_shared<wind::Field>(wind::Wind{.velocityX = 2}, std::span<const wind::Placed>{});
    Scene ground{Physics3DSettings{.air = kShifting}};
    static_cast<void>(ground.body(kGround, {.y = -0.5, .qw = 1}));
    const world::EntityHandle kRests = kDragged(ground, kCrate, {.y = 0.5, .qw = 1}, 1);
    const world::EntityHandle kFalls = kDragged(ground, kCrate, {.x = 50, .y = 500, .qw = 1}, 1);
    ground.run(180);
    RAWFRAME_EXPECT(std::abs(ground.velocity(kFalls).y + std::sqrt(10 / 0.6F)) < 0.1F);
    RAWFRAME_EXPECT(ground.world.destroy(kFalls).has_value());
    ground.run(1);
    const std::uint64_t kPushes = ground.physics->statistics().airPushes;
    *kShifting = wind::Field{{.velocityX = 2.1F}, {}};
    ground.run(60);
    const Pose3D kSlept = ground.pose(kRests);
    RAWFRAME_EXPECT(ground.physics->statistics().airPushes == kPushes && std::abs(kSlept.x) < 0.01);
    *kShifting = wind::Field{{.velocityX = 12}, {}};
    ground.run(60);
    RAWFRAME_EXPECT(ground.physics->statistics().airWoken == 1 && ground.pose(kRests).x > kSlept.x + 1);
}

RAWFRAME_TEST(AnAlignDrivePullsABodyToItsPoseAndFollowsItWhenItMoves) {
    Scene scene;
    const float kHalf = std::numbers::pi_v<float> / 4;
    const world::EntityHandle kHeld = scene.body(kCrate, {.y = 3, .qw = 1});
    Align3D align{.x = 2,
                  .y = 3,
                  .qy = std::sin(kHalf),
                  .qw = std::cos(kHalf),
                  .hertz = 5,
                  .dampingRatio = 1,
                  .maxForce = 1000,
                  .maxTorque = 1000};
    RAWFRAME_EXPECT(scene.world.insert(kHeld, *scene.schema->key<Align3D>(), align).has_value());
    const auto kNear = [&scene, kHeld](const Align3D& to, double within) {
        const Pose3D& kAt = scene.pose(kHeld);
        const double kTurn = std::abs((double{kAt.qx} * to.qx) + (double{kAt.qy} * to.qy) + (double{kAt.qz} * to.qz) +
                                      (double{kAt.qw} * to.qw));
        return std::abs(kAt.x - to.x) < within && std::abs(kAt.y - to.y) < within && std::abs(kAt.z - to.z) < within &&
               kTurn > 0.999;
    };
    scene.run(120);
    RAWFRAME_EXPECT(kNear(align, 0.03));
    RAWFRAME_EXPECT(scene.physics->statistics().alignsMade == 1);

    // Aimed elsewhere, it follows, with the same drive.
    align.x = -2;
    align.z = 1;
    *scene.world.get(kHeld, *scene.schema->key<Align3D>()) = align;
    scene.run(120);
    RAWFRAME_EXPECT(kNear(align, 0.03));
    RAWFRAME_EXPECT(scene.physics->statistics().alignsMade == 1);

    // With no force toward the position it holds the rotation only, and
    // falls.
    align.maxForce = 0;
    *scene.world.get(kHeld, *scene.schema->key<Align3D>()) = align;
    scene.run(30);
    RAWFRAME_EXPECT(scene.pose(kHeld).y < 3 - 0.5 && scene.velocity(kHeld).y < -2);
    RAWFRAME_EXPECT(scene.physics->statistics().alignsMade == 2);

    // Taken away, nothing holds it.
    RAWFRAME_EXPECT(scene.world.remove(kHeld, *scene.schema->key<Align3D>()).has_value());
    scene.run(1);
}

RAWFRAME_TEST(AnAlignDriveThatCannotBeMadeWaits) {
    Scene scene;
    const world::EntityHandle kLoose = scene.body(kCrate, {.y = 3, .qw = 1});
    RAWFRAME_EXPECT(scene.world
                        .insert(kLoose,
                                *scene.schema->key<Align3D>(),
                                Align3D{.y = 3, .hertz = 0, .dampingRatio = 1, .maxForce = 100, .maxTorque = 100})
                        .has_value());
    scene.run(30);
    RAWFRAME_EXPECT(scene.pose(kLoose).y < 3 - 0.5);
    RAWFRAME_EXPECT(scene.physics->statistics().alignsRefused == 1 && scene.physics->statistics().alignsMade == 0);
    // Mended, it pulls.
    scene.world.get(kLoose, *scene.schema->key<Align3D>())->hertz = 5;
    scene.run(120);
    RAWFRAME_EXPECT(std::abs(scene.pose(kLoose).y - 3) < 0.03 && scene.physics->statistics().alignsMade == 1);
}

namespace {

world::EntityHandle attached(Scene& scene, const Attach3D& attach) {
    const world::EntityHandle kEntity = *scene.world.create();
    RAWFRAME_EXPECT(scene.world.insert(kEntity, *scene.schema->key<Attach3D>(), attach).has_value());
    RAWFRAME_EXPECT(scene.world.insert(kEntity, *scene.schema->key<Pose3D>(), Pose3D{}).has_value());
    return kEntity;
}

} // namespace

RAWFRAME_TEST(AttachedEntitiesFollowTheirParentsInChains) {
    Scene scene{{.gravityY = 0}};
    // A body turning a quarter turn a second about y, moving along x.
    const world::EntityHandle kCart = scene.body(kCrate, {.qw = 1}, {.x = 1, .angularY = 1.5707964F});
    // A child of the arm, made before it: parents first, whatever the order.
    const world::EntityHandle kHand = attached(scene, {.parent = kCart, .x = 1, .qy = 0.7071068F, .qw = 0.7071068F});
    const world::EntityHandle kArm = attached(scene, {.parent = kCart, .z = 2});
    scene.world.get(kHand, *scene.schema->key<Attach3D>())->parent = kArm;
    // One let go names itself: it stays, and what hangs on it still follows.
    const world::EntityHandle kLoose = attached(scene, {.x = 5});
    scene.world.get(kLoose, *scene.schema->key<Attach3D>())->parent = kLoose;
    const world::EntityHandle kOnLoose = attached(scene, {.parent = kLoose, .x = 1});
    scene.run(60);
    RAWFRAME_EXPECT(scene.pose(kLoose).x == 0 && scene.pose(kOnLoose).x == 1);
    // A second on: the cart at x 1, turned a quarter; its +z offset now
    // points along +x, and the hand's +x, turned with it, along -z.
    const Pose3D& kCartPose = scene.pose(kCart);
    const Pose3D& kArmPose = scene.pose(kArm);
    const Pose3D& kHandPose = scene.pose(kHand);
    RAWFRAME_EXPECT(std::abs(kCartPose.x - 1) < 0.02);
    RAWFRAME_EXPECT(std::abs(kArmPose.x - (kCartPose.x + 2)) < 0.05 && std::abs(kArmPose.z - kCartPose.z) < 0.05);
    RAWFRAME_EXPECT(std::abs(kHandPose.x - kArmPose.x) < 0.05 && std::abs(kHandPose.z - (kArmPose.z - 1)) < 0.05);
    // The hand is turned a half turn about y in all: its rotation is y's.
    RAWFRAME_EXPECT(std::abs(std::abs(kHandPose.qy) - 1) < 0.02);
    RAWFRAME_EXPECT(scene.physics->statistics().attachmentsRefused == 0);
}

namespace {

/// Gameplay that runs what a test gives it, once, before the step.
class Once final : public world::System {
public:
    explicit Once(std::function<void(world::SystemContext&)> what) : what_(std::move(what)) {
    }
    result::Status run(world::SystemContext& context) noexcept override {
        if (what_) {
            std::exchange(what_, nullptr)(context);
        }
        return {};
    }

private:
    std::function<void(world::SystemContext&)> what_;
};

} // namespace

RAWFRAME_TEST(WhoIsLetOutOrChangesSeatsIsThereInThatTick) {
    Scene scene{{.gravityY = 0}};
    const auto kAttach = *scene.schema->key<Attach3D>();
    const world::EntityHandle kTrain = scene.body(kCrate, {.qw = 1}, {.x = 6});
    // Two are let out and put elsewhere, by either way of letting out; one is
    // let out where the train is; one goes to another seat; one stays.
    const world::EntityHandle kOff = attached(scene, {.parent = kTrain, .z = 1});
    const world::EntityHandle kNamed = attached(scene, {.parent = kTrain, .z = 2});
    const world::EntityHandle kHere = attached(scene, {.parent = kTrain, .z = 3});
    const world::EntityHandle kOther = attached(scene, {.parent = kTrain, .z = 4});
    const world::EntityHandle kStays = attached(scene, {.parent = kTrain, .z = 5});
    // Whose car is taken away with them still in it.
    const world::EntityHandle kCar = scene.body(kCrate, {.z = 50, .qw = 1}, {.x = 6});
    const world::EntityHandle kCarless = attached(scene, {.parent = kCar, .y = 1});
    // A lamp in the hand of the first.
    const world::EntityHandle kLamp = attached(scene, {.parent = kOff, .y = 1});
    scene.run(60);

    Once leaves{[&](world::SystemContext& context) {
        scene.pose(kOff) = {.x = 100, .qw = 1};
        scene.pose(kNamed) = {.x = 200, .qw = 1};
        scene.pose(kCarless) = {.x = 300, .qw = 1};
        RAWFRAME_EXPECT(context.commands.remove(kOff, kAttach).has_value() &&
                        context.commands.insert(kNamed, kAttach, Attach3D{.parent = kNamed}).has_value() &&
                        context.commands.remove(kHere, kAttach).has_value() &&
                        context.commands.insert(kOther, kAttach, Attach3D{.parent = kTrain, .z = -4}).has_value() &&
                        context.commands.destroy(kCar).has_value());
    }};
    constexpr std::array<std::string_view, 1> kBefore = {kStepSystem};
    std::vector<world::SystemDeclaration> systems;
    RAWFRAME_EXPECT(scene.physics->declareSystems(*scene.schema, systems).has_value());
    systems.push_back({.identity = "game.leaves", .before = kBefore, .system = &leaves});
    scene.schedule.emplace(*world::Schedule::compile(systems, *scene.schema));
    scene.run(1);
    const double kAt = scene.pose(kTrain).x;
    RAWFRAME_EXPECT(scene.pose(kOff).x == 100 && scene.pose(kNamed).x == 200 && scene.pose(kLamp).x == 100 &&
                    scene.pose(kCarless).x == 300);
    RAWFRAME_EXPECT(scene.pose(kHere).x == kAt && scene.pose(kHere).z == 3);
    RAWFRAME_EXPECT(scene.pose(kOther).x == kAt && scene.pose(kOther).z == -4);
    RAWFRAME_EXPECT(scene.pose(kStays).x == kAt && scene.pose(kStays).z == 5);
    // And there they stay, but for who still rides.
    scene.run(1);
    RAWFRAME_EXPECT(scene.pose(kTrain).x > kAt && scene.pose(kOther).x == scene.pose(kTrain).x);
    RAWFRAME_EXPECT(scene.pose(kOff).x == 100 && scene.pose(kNamed).x == 200 && scene.pose(kHere).x == kAt &&
                    scene.pose(kCarless).x == 300);
}

RAWFRAME_TEST(AnAttachmentThatCannotFollowStaysWhereItIs) {
    Scene scene;
    const world::EntityHandle kFloor = scene.body(kGround, {});
    // Its own parent's parent; a parent with no pose; one with a body.
    const world::EntityHandle kFirst = attached(scene, {.x = 1});
    const world::EntityHandle kSecond = attached(scene, {.parent = kFirst, .x = 1});
    scene.world.get(kFirst, *scene.schema->key<Attach3D>())->parent = kSecond;
    const world::EntityHandle kOrphan = attached(scene, {.parent = world::EntityHandle{.slot = 99, .generation = 5}});
    const world::EntityHandle kBodied = scene.body(kCrate, {.y = 3});
    RAWFRAME_EXPECT(
        scene.world.insert(kBodied, *scene.schema->key<Attach3D>(), Attach3D{.parent = kFloor}).has_value());
    scene.run(3);
    RAWFRAME_EXPECT(scene.physics->statistics().attachmentsRefused == 4);
    RAWFRAME_EXPECT(scene.pose(kOrphan).x == 0 && scene.pose(kFirst).x == 0 && scene.pose(kBodied).y < 3);
}

RAWFRAME_TEST(TheStaticBodiesAreTheirTrianglesAndTheirRevisionTellsAChange) {
    Scene scene;
    // A ground box, a turned post, a crate that moves, and a sensor: only
    // the ground and the post are static geometry.
    const world::EntityHandle kGroundBody = scene.body(kGround, Pose3D{.y = -0.5});
    const world::EntityHandle kPost = scene.body(Body3D{.motion = static_cast<std::uint8_t>(Motion::Static),
                                                        .shape = static_cast<std::uint8_t>(Shape::Cylinder),
                                                        .width = 0.5F,
                                                        .height = 1},
                                                 Pose3D{.x = 3, .y = 1});
    scene.body(kCrate, Pose3D{.y = 2});
    scene.body(Body3D{.motion = static_cast<std::uint8_t>(Motion::Static),
                      .shape = static_cast<std::uint8_t>(Shape::Box),
                      .sensor = true,
                      .width = 1,
                      .height = 1,
                      .depth = 1},
               Pose3D{.x = -3});
    const std::uint64_t kBefore = scene.physics->staticRevision();
    scene.run(1);
    const std::uint64_t kMade = scene.physics->staticRevision();
    RAWFRAME_EXPECT(kMade != kBefore);
    StaticGeometry geometry;
    scene.physics->staticGeometry(geometry);
    RAWFRAME_EXPECT(geometry.shapes.size() == 2);
    if (geometry.shapes.size() != 2) {
        return;
    }
    const StaticShape& kFloor = geometry.shapes[0];
    RAWFRAME_EXPECT(kFloor.entity == kGroundBody && kFloor.indexCount == 36);
    RAWFRAME_EXPECT(kFloor.low[0] == -10 && kFloor.high[0] == 10 && kFloor.low[1] == -1 && kFloor.high[1] == 0);
    // The post's prism: sixteen sides, two caps of fourteen triangles.
    const StaticShape& kPrism = geometry.shapes[1];
    RAWFRAME_EXPECT(kPrism.entity == kPost && kPrism.indexCount == (16 * 2 + 14 * 2) * 3);
    RAWFRAME_EXPECT(std::abs(kPrism.low[0] - 2.5) < 1e-6 && std::abs(kPrism.high[1] - 2) < 1e-6);
    RAWFRAME_EXPECT(geometry.indices.size() == kFloor.indexCount + kPrism.indexCount);
    // The ground's top faces up: its first triangle's normal is +Y.
    const auto& kA = geometry.vertices[static_cast<std::size_t>(geometry.indices[0])];
    const auto& kB = geometry.vertices[static_cast<std::size_t>(geometry.indices[1])];
    const auto& kC = geometry.vertices[static_cast<std::size_t>(geometry.indices[2])];
    const double kNormalY = ((kB[2] - kA[2]) * (kC[0] - kA[0])) - ((kB[0] - kA[0]) * (kC[2] - kA[2]));
    RAWFRAME_EXPECT(kNormalY > 0);

    // Steps that change nothing static leave it; removing the post does not.
    scene.run(10);
    RAWFRAME_EXPECT(scene.physics->staticRevision() == kMade);
    RAWFRAME_EXPECT(scene.world.destroy(kPost).has_value());
    scene.run(1);
    RAWFRAME_EXPECT(scene.physics->staticRevision() != kMade);
    scene.physics->staticGeometry(geometry);
    RAWFRAME_EXPECT(geometry.shapes.size() == 1 && geometry.indices.size() == 36);
}

RAWFRAME_TEST(AWorldHasRoomForEachOfItsBodiesAndSaysWhichFoundNone) {
    // Eight crates of a class that triggers, each with a second shape for that, in a World
    // for eight; and two that find none.
    constexpr std::uint64_t kCoin = 0xC1;
    Scene scene{
        {.bodyCapacity = 8,
         .shapeCapacity = 8,
         .collision = {.classes = {{kCoin, "coin"}}, .rules = {{kCoin, kCoin, physics::CollisionRule::Trigger}}}}};
    const Body3D kOne{.motion = static_cast<std::uint8_t>(Motion::Dynamic),
                      .shape = static_cast<std::uint8_t>(Shape::Box),
                      .collisionClass = kCoin,
                      .width = 0.5F,
                      .height = 0.5F,
                      .depth = 0.5F,
                      .density = 1};
    for (int each = 0; each < 10; ++each) {
        scene.body(kOne, {.x = each * 3.0});
    }
    struct Told final : diagnostics::Sink {
        std::vector<std::string> reasons;
        void accept(const diagnostics::Record& record) noexcept override {
            if (record.identity.code == "body_refused") {
                reasons.emplace_back(record.fields[1].value.text);
            }
        }
    } told;
    diagnostics::Sink* const kSinks[] = {&told};
    diagnostics::Router router{{}, kSinks};
    scene.run(3, router.emitter());
    RAWFRAME_EXPECT(scene.physics->statistics().bodiesMade == 8 && scene.physics->statistics().bodiesRefused == 2);
    RAWFRAME_EXPECT(told.reasons == std::vector<std::string>(2, std::string{physics::kNoRoomForBody}));
}
