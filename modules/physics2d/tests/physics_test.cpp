#include "fixture.h"
#include "rawframe/diagnostics/emitter.h"
#include "rawframe/diagnostics/router.h"
#include "rawframe/physics/body_refusals.h"
#include "rawframe/physics/errors.h"
#include "rawframe/physics2d/components.h"
#include "rawframe/physics2d/errors.h"
#include "rawframe/physics2d/physics.h"
#include "rawframe/test/test.h"
#include "rawframe/tilemap/tilemap.h"
#include "rawframe/world/column_query.h"
#include "rawframe/world/schedule.h"
#include "rawframe/world/world.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::physics2d;
using namespace rawframe::physics;
using namespace rawframe::physics2d_fixture;

namespace {

constexpr Body2D kTiles{.motion = static_cast<std::uint8_t>(physics::Motion::Static),
                        .shape = static_cast<std::uint8_t>(Shape::Tiles),
                        .friction = 0.6F};

/// A level six meters wide: a floor of solid tile 0 three meters down, gapped
/// at its fourth meter, and above its second meter a tile 1, not solid.
std::shared_ptr<const tilemap::Tilemap> level() {
    auto map = tilemap::parseTilemap("tilemap 1\ntileset 00000000000000b2 2 1\ncell 1\nsolid 0\ngrid 6 3\ntiles\n"
                                     ". . . . . .\n. 1 . . . .\n0 0 0 . 0 0\n");
    RAWFRAME_EXPECT(map.has_value());
    return std::make_shared<const tilemap::Tilemap>(map.value_or(tilemap::Tilemap{}));
}

} // namespace

RAWFRAME_TEST(ACrateRestsOnATilemapsSolidTiles) {
    // A tiles body is its solid runs: the floor's two, so a crate falls
    // through the tile that is not solid and rests on the floor.
    Scene scene{{.tilemaps = {BodyTilemap{.id = 7, .map = level()}}}};
    const world::EntityHandle kLevel = scene.tiles(7, kTiles);
    const world::EntityHandle kCrateEntity = scene.body(kCrate, {.x = 1.5, .y = 2});
    scene.run(240);
    const Pose2D& kRest = scene.pose(kCrateEntity);
    RAWFRAME_EXPECT(std::abs(kRest.y + 1.5) < 0.02 && std::abs(kRest.x - 1.5) < 0.01);
    RAWFRAME_EXPECT(scene.physics->statistics().bodiesMade == 2 && scene.physics->statistics().bodiesRefused == 0);
    // Rays meet the second run as the first, now and back in time, and
    // fall through the gap.
    const RayHit2D kRight = scene.physics->castRay(5, 5, 0, -10, kEveryClass);
    RAWFRAME_EXPECT(kRight.hit && kRight.entity == kLevel && std::abs(kRight.y + 2) < 0.001 && kRight.normalY > 0.99F);
    const RayHit2D kBack = scene.physics->castRayAt(5, 5, 0, -10, {.base = 100, .fraction = 0}, kEveryClass);
    RAWFRAME_EXPECT(kBack.hit && kBack.entity == kLevel && std::abs(kBack.y + 2) < 0.001);
    RAWFRAME_EXPECT(!scene.physics->castRay(3.5, 5, 0, -10, kEveryClass).hit);
    // Taken away with its entity, every piece with it.
    RAWFRAME_EXPECT(scene.world.destroy(kLevel).has_value());
    scene.run(1);
    RAWFRAME_EXPECT(!scene.physics->castRay(5, 5, 0, -10, kEveryClass).hit);
}

RAWFRAME_TEST(ALongUnbrokenFloorOfTilesHoldsACrate) {
    // Three hundred solid cells in one row are one run, a box 300 m long
    // and 1 m thick. Maul2D refused a box about 248 times longer than its
    // thickness before 1.5, and the whole tiles body with it, so a crate
    // fell through such a floor.
    std::string text = "tilemap 1\ntileset 00000000000000b2 1 1\ncell 1\nsolid 0\ngrid 300 1\ntiles\n";
    for (int cell = 0; cell < 300; ++cell) {
        text += cell == 0 ? "0" : " 0";
    }
    text += "\n";
    auto map = tilemap::parseTilemap(text);
    RAWFRAME_EXPECT(map.has_value());
    auto shared = std::make_shared<const tilemap::Tilemap>(map.value_or(tilemap::Tilemap{}));
    Scene scene{{.tilemaps = {BodyTilemap{.id = 7, .map = shared}}}};
    scene.tiles(7, kTiles);
    const world::EntityHandle kCrateEntity = scene.body(kCrate, {.x = 150, .y = 3});
    scene.run(240);
    RAWFRAME_EXPECT(scene.physics->statistics().bodiesMade == 2 && scene.physics->statistics().bodiesRefused == 0);
    RAWFRAME_EXPECT(std::abs(scene.pose(kCrateEntity).y - 0.5) < 0.02);
}

RAWFRAME_TEST(ALongThinBoxIsMadeAndHoldsACrate) {
    // A wall 60 m long and 0.2 m thick, 300 times longer than it is thick,
    // which Maul2D refused before 1.5.
    Body2D wall = kGround;
    wall.width = 30;
    wall.height = 0.1F;
    Scene scene;
    scene.body(wall, {});
    const world::EntityHandle kCrateEntity = scene.body(kCrate, {.x = 20, .y = 3});
    scene.run(240);
    RAWFRAME_EXPECT(scene.physics->statistics().bodiesRefused == 0);
    RAWFRAME_EXPECT(std::abs(scene.pose(kCrateEntity).y - 0.6) < 0.02);
}

RAWFRAME_TEST(ABodyTellsHowFarItsShapeReachesFromItsOrigin) {
    // A box three by four from its middle reaches five, however it is
    // turned; a circle its radius; a capsule its radius past its half
    // length; the level's tiles its far floor's bottom corner, six meters
    // along and three down from the map's top-left. An entity without a
    // body, and a body refused, reach nothing.
    Scene scene{{.tilemaps = {BodyTilemap{.id = 7, .map = level()}}}};
    Body2D box = kGround;
    box.width = 3;
    box.height = 4;
    const world::EntityHandle kBox = scene.body(box, {.x = 100, .y = 0, .c = 0.6F, .s = 0.8F});
    const world::EntityHandle kBallEntity = scene.body(kBall, {.x = -100, .y = 5});
    const world::EntityHandle kCharacter = scene.character({.x = 50, .y = 50});
    const world::EntityHandle kLevel = scene.tiles(7, kTiles);
    Body2D flat = kGround;
    flat.height = 0;
    const world::EntityHandle kRefused = scene.body(flat, {.x = -50, .y = 50});
    const world::EntityHandle kBodiless = *scene.world.create();
    scene.run(1);
    RAWFRAME_EXPECT(scene.physics->statistics().bodiesRefused == 1);
    RAWFRAME_EXPECT(std::abs(scene.physics->reach(kBox) - 5) < 1e-6);
    RAWFRAME_EXPECT(std::abs(scene.physics->reach(kBallEntity) - 0.25) < 1e-6);
    RAWFRAME_EXPECT(std::abs(scene.physics->reach(kCharacter) - 0.7) < 1e-6);
    RAWFRAME_EXPECT(std::abs(scene.physics->reach(kLevel) - std::sqrt(45.0)) < 1e-6);
    RAWFRAME_EXPECT(scene.physics->reach(kRefused) == 0);
    RAWFRAME_EXPECT(scene.physics->reach(kBodiless) == 0);
}

RAWFRAME_TEST(AStepLeavesAtRestWhatItOnlyReads) {
    // An impulse of nought, no target, and what its shape is made of: none is
    // handed out to be written, so replication has nothing to look at again.
    Scene scene;
    const world::EntityHandle kBody = scene.body(kCrate, {.x = 0, .y = 0});
    RAWFRAME_EXPECT(scene.world.insert(kBody, *scene.schema->key<Target2D>(), Target2D{}).has_value());
    RAWFRAME_EXPECT(scene.world.insert(kBody, *scene.schema->key<Tiles2D>(), Tiles2D{}).has_value());
    const std::array<world::ColumnTerm, 3> kTerms = {
        world::ColumnTerm{*scene.schema->find(Impulse2D::kComponentTypeId)},
        world::ColumnTerm{*scene.schema->find(Target2D::kComponentTypeId)},
        world::ColumnTerm{*scene.schema->find(Tiles2D::kComponentTypeId)}};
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
    const Body2D kStands{.motion = static_cast<std::uint8_t>(physics::Motion::Static),
                         .shape = static_cast<std::uint8_t>(Shape::Box),
                         .width = 0.5F,
                         .height = 0.5F};
    for (std::size_t index = 0; index < world::ColumnChunk::kBlockRows; ++index) {
        many.body(kStands, {.x = 2.0 * static_cast<double>(index)});
    }
    many.body(kCrate, {.y = 50});
    const std::array<world::ColumnTerm, 2> kPlace = {
        world::ColumnTerm{*many.schema->find(Pose2D::kComponentTypeId)},
        world::ColumnTerm{*many.schema->find(Velocity2D::kComponentTypeId)}};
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

RAWFRAME_TEST(ATilesBodyIsStaticSolidAndOfAKnownTilemap) {
    Scene scene{{.tilemaps = {BodyTilemap{.id = 7, .map = level()}}}};
    Body2D moving = kTiles;
    moving.motion = static_cast<std::uint8_t>(physics::Motion::Dynamic);
    Body2D sensing = kTiles;
    sensing.sensor = true;
    scene.tiles(7, moving);
    scene.tiles(7, sensing);
    const world::EntityHandle kUnknown = scene.tiles(9, kTiles);
    scene.body(kTiles, {});
    scene.run(1);
    RAWFRAME_EXPECT(scene.physics->statistics().bodiesRefused == 4 && scene.physics->statistics().bodiesMade == 0);
    // Naming a tilemap the settings hold makes it.
    scene.world.get(kUnknown, *scene.schema->key<Tiles2D>())->tilemap = 7;
    scene.run(1);
    RAWFRAME_EXPECT(scene.physics->statistics().bodiesMade == 1);
    RAWFRAME_EXPECT(scene.physics->castRay(0.5, 5, 0, -10, kEveryClass).entity == kUnknown);
    // Every tilemap present, each once and none nought.
    for (const Physics2DSettings& kSettings : {Physics2DSettings{.tilemaps = {BodyTilemap{.id = 0, .map = level()}}},
                                               Physics2DSettings{.tilemaps = {BodyTilemap{.id = 7}}},
                                               Physics2DSettings{.tilemaps = {BodyTilemap{.id = 7, .map = level()},
                                                                              BodyTilemap{.id = 7, .map = level()}}}}) {
        const auto kMade = Physics2D::create(kSettings);
        RAWFRAME_EXPECT(!kMade.has_value() && kMade.error().code() == code(Physics2DError::InvalidSettings));
    }
}

RAWFRAME_TEST(ABodyOfHigherDominanceIsNotPushedByWhatItMeets) {
    // Three carts of a crate's weight sliding at 4 m/s into resting crates
    // as heavy: one that dominates the crate keeps its speed and drives it
    // ahead; one that does not shares its speed with it; and one meeting a
    // crate below the default dominates it as much.
    Scene scene{{.gravityY = 0}};
    Body2D dominant = kCrate;
    dominant.dominance = 1;
    Body2D below = kCrate;
    below.dominance = -1;
    const world::EntityHandle kDominant = scene.body(dominant, {.c = 1}, {.x = 4});
    const world::EntityHandle kDriven = scene.body(kCrate, {.x = 2, .c = 1});
    const world::EntityHandle kPlain = scene.body(kCrate, {.y = 5, .c = 1}, {.x = 4});
    const world::EntityHandle kShared = scene.body(kCrate, {.x = 2, .y = 5, .c = 1});
    const world::EntityHandle kOver = scene.body(kCrate, {.y = 10, .c = 1}, {.x = 4});
    const world::EntityHandle kUnder = scene.body(below, {.x = 2, .y = 10, .c = 1});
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
    RAWFRAME_EXPECT(scene.physics->digest() == 0x310edfc897f4693dULL);
}

RAWFRAME_TEST(AKinematicBodyIsCarriedToItsTargetPushingWhatItMeets) {
    Scene scene{{.gravityY = 0}};
    const world::EntityHandle kPaddle =
        scene.body(Body2D{.motion = static_cast<std::uint8_t>(physics::Motion::Kinematic),
                          .shape = static_cast<std::uint8_t>(Shape::Box),
                          .width = 0.5F,
                          .height = 0.5F},
                   {.c = 1});
    const world::EntityHandle kBallEntity = scene.body(kBall, {.x = 2});
    for (const world::EntityHandle kEntity : {kPaddle, kBallEntity}) {
        RAWFRAME_EXPECT(scene.world.insert(kEntity, *scene.schema->key<Target2D>(), Target2D{}).has_value());
    }
    const auto kTarget = [&scene](world::EntityHandle entity) -> Target2D& {
        return *scene.world.get(entity, *scene.schema->key<Target2D>());
    };
    scene.run(1);
    // A tenth of a meter a tick along x for half a second: the paddle lands
    // on each target, which the step clears, and the ball it meets on the
    // way is pushed ahead of it, where teleports would pass through.
    for (int tick = 1; tick <= 30; ++tick) {
        kTarget(kPaddle) = Target2D{.x = tick * 0.1, .c = 1, .set = true};
        scene.run(1);
        RAWFRAME_EXPECT(std::abs(scene.pose(kPaddle).x - (tick * 0.1)) < 1e-4 && !kTarget(kPaddle).set);
    }
    RAWFRAME_EXPECT(scene.pose(kBallEntity).x > scene.pose(kPaddle).x + 0.7 && scene.velocity(kBallEntity).x > 1);
    // Turned a quarter, as the target is.
    kTarget(kPaddle) = Target2D{.x = 3, .c = 0, .s = 1, .set = true};
    scene.run(1);
    RAWFRAME_EXPECT(std::abs(scene.pose(kPaddle).s - 1) < 1e-3F && std::abs(scene.pose(kPaddle).c) < 1e-3F);
    // A body that is not kinematic ignores its target, which is cleared.
    kTarget(kBallEntity) = Target2D{.x = -5, .c = 1, .set = true};
    scene.run(1);
    RAWFRAME_EXPECT(scene.pose(kBallEntity).x > 2 && !kTarget(kBallEntity).set);
    // A target too far to reach in one tick within Maul2D's speed limit,
    // 100 km/s, is cleared and not carried out: the paddle stays.
    kTarget(kPaddle) = Target2D{.x = 3000, .c = 0, .s = 1, .set = true};
    scene.run(1);
    RAWFRAME_EXPECT(std::abs(scene.pose(kPaddle).x - 3) < 1e-4 && !kTarget(kPaddle).set);
    const Physics2DStatistics kStatistics = scene.physics->statistics();
    RAWFRAME_EXPECT(kStatistics.targets == 31 && kStatistics.teleports == 0);
}

RAWFRAME_TEST(ACrateFallsAndRestsOnTheGround) {
    Scene scene;
    scene.body(kGround, {.x = 0, .y = 0});
    const world::EntityHandle kCrateEntity = scene.body(kCrate, {.x = 0, .y = 5});
    scene.run(1);
    // Falling: gravity has taken hold after one tick.
    RAWFRAME_EXPECT(scene.velocity(kCrateEntity).y < 0 && scene.pose(kCrateEntity).y < 5);
    scene.run(239);
    const Pose2D& kRest = scene.pose(kCrateEntity);
    RAWFRAME_EXPECT(std::abs(kRest.y - 1.0) < 0.02 && std::abs(kRest.x) < 0.001);
    RAWFRAME_EXPECT(std::abs(scene.velocity(kCrateEntity).y) < 0.01);
    // Unrotated, as it was dropped.
    RAWFRAME_EXPECT(std::abs(kRest.c - 1.0F) < 0.001F && std::abs(kRest.s) < 0.001F);
    const Physics2DStatistics kStatistics = scene.physics->statistics();
    RAWFRAME_EXPECT(kStatistics.steps == 240 && kStatistics.bodiesMade == 2 && kStatistics.bodiesRefused == 0);
}

RAWFRAME_TEST(TheSameWorldAndWritesGiveTheSameBits) {
    const auto kPlay = [](Scene& scene) {
        scene.body(kGround, {.x = 0, .y = 0});
        std::vector<world::EntityHandle> balls;
        for (int index = 0; index < 20; ++index) {
            balls.push_back(scene.body(kBall, {.x = (index % 5) * 0.4 - 1.0, .y = 2.0 + (index / 5) * 0.6}));
        }
        for (int tick = 0; tick < 120; ++tick) {
            if (tick % 30 == 0) {
                scene.world.get(balls[static_cast<std::size_t>(tick / 30)], *scene.schema->key<Impulse2D>())->x = 0.2F;
            }
            scene.run(1);
        }
        std::vector<Pose2D> poses;
        for (const world::EntityHandle kEach : balls) {
            poses.push_back(scene.pose(kEach));
        }
        return poses;
    };
    Scene first;
    Scene second;
    const std::vector<Pose2D> kFirst = kPlay(first);
    const std::vector<Pose2D> kSecond = kPlay(second);
    RAWFRAME_EXPECT(first.physics->digest() == second.physics->digest());
    // The same bits on every compiler and target the check builds, x86-64
    // and wasm32 alike: a moved digest says why in its commit.
    std::printf("same writes digest %016llx\n", static_cast<unsigned long long>(first.physics->digest()));
    RAWFRAME_EXPECT(first.physics->digest() == 0x9f4b0e3b58087dafULL);
    RAWFRAME_EXPECT(kFirst.size() == kSecond.size() &&
                    std::memcmp(kFirst.data(), kSecond.data(), kFirst.size() * sizeof(Pose2D)) == 0);
    // And something did happen: the balls moved and bounced apart.
    RAWFRAME_EXPECT(first.physics->statistics().impulses == 4);
    RAWFRAME_EXPECT(!(std::memcmp(&kFirst[0], &kFirst[1], sizeof(Pose2D)) == 0));
}

RAWFRAME_TEST(GameplayWritesTeleportPushAndSetVelocity) {
    Scene scene{{.gravityY = 0}};
    const world::EntityHandle kCrateEntity = scene.body(kCrate, {.x = 0, .y = 0});
    scene.run(1);
    // A teleport: the pose written is where the body is.
    scene.pose(kCrateEntity) = Pose2D{.x = 3, .y = -2, .c = 1, .s = 0};
    scene.run(1);
    RAWFRAME_EXPECT(scene.pose(kCrateEntity).x == 3 && scene.pose(kCrateEntity).y == -2);
    // A velocity written is kept, with nothing to slow it.
    scene.velocity(kCrateEntity) = Velocity2D{.x = 1, .y = 0, .angular = 0};
    scene.run(60);
    RAWFRAME_EXPECT(std::abs(scene.pose(kCrateEntity).x - 4.0) < 0.001);
    // An impulse is applied once and cleared: one kilogram (a one meter
    // square of density one) pushed by one newton second gains one meter a
    // second.
    Impulse2D& impulse = *scene.world.get(kCrateEntity, *scene.schema->key<Impulse2D>());
    impulse = Impulse2D{.x = 0, .y = 1, .angular = 0};
    scene.run(1);
    RAWFRAME_EXPECT(std::abs(scene.velocity(kCrateEntity).y - 1.0F) < 0.001F);
    RAWFRAME_EXPECT(impulse.y == 0);
    scene.run(1);
    RAWFRAME_EXPECT(std::abs(scene.velocity(kCrateEntity).y - 1.0F) < 0.001F);
    const Physics2DStatistics kStatistics = scene.physics->statistics();
    RAWFRAME_EXPECT(kStatistics.teleports == 1 && kStatistics.velocitiesSet == 1 && kStatistics.impulses == 1);
}

RAWFRAME_TEST(BodiesFollowTheirEntities) {
    Scene scene{{.gravityY = 0}};
    const world::EntityHandle kFirst = scene.body(kCrate, {.x = 0, .y = 0});
    // Not makeable: no size. Refused once, not every tick.
    Body2D broken = kBall;
    broken.width = 0;
    const world::EntityHandle kBroken = scene.body(broken, {.x = 5, .y = 0}, {.x = 1});
    scene.run(10);
    RAWFRAME_EXPECT(scene.physics->statistics().bodiesRefused == 1);
    RAWFRAME_EXPECT(scene.pose(kBroken).x == 5);
    // Mended, it is made and moves.
    scene.world.get(kBroken, *scene.schema->key<Body2D>())->width = 0.25F;
    scene.run(1);
    RAWFRAME_EXPECT(scene.physics->statistics().bodiesMade == 2 && scene.pose(kBroken).x > 5);
    // A changed Body2D makes the body again where it is.
    scene.world.get(kFirst, *scene.schema->key<Body2D>())->shape = static_cast<std::uint8_t>(Shape::Circle);
    scene.run(1);
    RAWFRAME_EXPECT(scene.physics->statistics().bodiesMade == 3 && scene.physics->statistics().bodiesRemoved == 1);
    // An entity that is gone takes its body with it.
    RAWFRAME_EXPECT(scene.world.destroy(kFirst).has_value());
    scene.run(1);
    RAWFRAME_EXPECT(scene.physics->statistics().bodiesRemoved == 2);
}

RAWFRAME_TEST(ABodyIsToldWhatItTouches) {
    Scene scene;
    const world::EntityHandle kGroundEntity = scene.body(kGround, {.x = 0, .y = 0});
    const world::EntityHandle kBallEntity = scene.body(kBall, {.x = 0, .y = 2});
    int landed = -1;
    for (int tick = 0; tick < 120 && landed < 0; ++tick) {
        scene.run(1);
        landed = scene.contact(kBallEntity).began == 1 ? tick : -1;
    }
    RAWFRAME_EXPECT(landed > 0);
    // Both sides are told, each of the other, with the normal from itself
    // toward the other: the ball's points down, the ground's up.
    const Contact2D kBallContact = scene.contact(kBallEntity);
    const Contact2D kGroundContact = scene.contact(kGroundEntity);
    RAWFRAME_EXPECT(kBallContact.hit == kGroundEntity && kGroundContact.hit == kBallEntity);
    RAWFRAME_EXPECT(kBallContact.hitSpeed > 1 && kBallContact.hitNormalY < -0.99F && kGroundContact.hitNormalY > 0.99F);
    RAWFRAME_EXPECT(kBallContact.touching == 1 && kGroundContact.touching == 1);
    // A step later nothing new began, and they still touch (or the ball has
    // bounced off and the end is counted).
    scene.run(1);
    const Contact2D kAfter = scene.contact(kBallEntity);
    RAWFRAME_EXPECT(kAfter.began == 0 && kAfter.hit.isNull() && kAfter.touching + kAfter.ended == 1);
    RAWFRAME_EXPECT(scene.physics->statistics().contactsBegun >= 1);
}

RAWFRAME_TEST(ASensorIsToldWhatPassesThroughIt) {
    Scene scene;
    Body2D zone = kGround;
    zone.sensor = true;
    zone.height = 1;
    const world::EntityHandle kZone = scene.body(zone, {.x = 0, .y = 5});
    const world::EntityHandle kBallEntity = scene.body(kBall, {.x = 0, .y = 8});
    std::uint32_t entered = 0;
    std::uint32_t exited = 0;
    std::uint32_t mostInside = 0;
    world::EntityHandle visitor;
    for (int tick = 0; tick < 120; ++tick) {
        scene.run(1);
        const Contact2D& zoneContact = scene.contact(kZone);
        entered += zoneContact.entered;
        exited += zoneContact.exited;
        mostInside = std::max(mostInside, zoneContact.overlapping);
        visitor = zoneContact.visitor.isNull() ? visitor : zoneContact.visitor;
    }
    // The ball fell through untouched: one entry, one exit, told to both.
    RAWFRAME_EXPECT(entered == 1 && exited == 1 && mostInside == 1 && visitor == kBallEntity);
    RAWFRAME_EXPECT(scene.pose(kBallEntity).y < 0);
    RAWFRAME_EXPECT(scene.physics->statistics().overlapsBegun == 1 && scene.physics->statistics().contactsBegun == 0);
    // A ray stops at it.
    RAWFRAME_EXPECT(scene.physics->castRay(5, 8, 0, -4, physics::kEveryClass).entity == kZone);
}

RAWFRAME_TEST(ASensorEnteredByTwoInOneStepKeepsTheFirstInShapeOrder) {
    // Two balls dropped side by side enter the zone in the same step. The
    // zone's one visitor is the ball whose shape comes first in Maul2D's
    // shape order, whichever side it is on; with no slot reused here, that
    // is the ball made first. Each ball's visitor is the zone.
    for (const bool kRightFirst : {false, true}) {
        Scene scene;
        Body2D zone = kGround;
        zone.sensor = true;
        zone.height = 1;
        const world::EntityHandle kZone = scene.body(zone, {.x = 0, .y = 5});
        world::EntityHandle left;
        world::EntityHandle right;
        if (kRightFirst) {
            right = scene.body(kBall, {.x = 1, .y = 8});
            left = scene.body(kBall, {.x = -1, .y = 8});
        } else {
            left = scene.body(kBall, {.x = -1, .y = 8});
            right = scene.body(kBall, {.x = 1, .y = 8});
        }
        bool told = false;
        for (int tick = 0; tick < 120 && !told; ++tick) {
            scene.run(1);
            const Contact2D kZoneContact = scene.contact(kZone);
            if (kZoneContact.entered == 0) {
                continue;
            }
            told = true;
            RAWFRAME_EXPECT(kZoneContact.entered == 2);
            RAWFRAME_EXPECT(kZoneContact.visitor == (kRightFirst ? right : left));
            RAWFRAME_EXPECT(scene.contact(left).visitor == kZone && scene.contact(right).visitor == kZone);
            // Each of them by its place, and the zone by either.
            const Physics2D& kPhysics = *scene.physics;
            RAWFRAME_EXPECT(kPhysics.entered(kZone, 0) == (kRightFirst ? right : left) &&
                            kPhysics.entered(kZone, 1) == (kRightFirst ? left : right) &&
                            kPhysics.entered(kZone, 2).isNull());
            RAWFRAME_EXPECT(kPhysics.entered(left, 0) == kZone && kPhysics.entered(left, 1).isNull() &&
                            kPhysics.exited(kZone, 0).isNull());
        }
        RAWFRAME_EXPECT(told);
        // Out through its floor, in one step too; and none a step later.
        while (scene.contact(kZone).exited == 0 && scene.contact(kZone).overlapping > 0) {
            scene.run(1);
        }
        RAWFRAME_EXPECT(scene.contact(kZone).exited == 2 && scene.physics->entered(kZone, 0).isNull());
        const world::EntityHandle kFirst = scene.physics->exited(kZone, 0);
        const world::EntityHandle kSecond = scene.physics->exited(kZone, 1);
        RAWFRAME_EXPECT((kFirst == left && kSecond == right) || (kFirst == right && kSecond == left));
        scene.run(1);
        RAWFRAME_EXPECT(scene.physics->exited(kZone, 0).isNull());
        // One put elsewhere has a name still, and is told on its own side; two
        // that are destroyed in one step are two, without a name.
        const auto kPut = [&scene](world::EntityHandle ball, double x) {
            scene.pose(ball) = {.x = x, .y = 5};
        };
        kPut(left, -1);
        kPut(right, 1);
        scene.run(1);
        kPut(left, -100);
        scene.run(1);
        RAWFRAME_EXPECT(scene.contact(kZone).exited == 1 && scene.physics->exited(kZone, 0) == left &&
                        scene.contact(left).exited == 1 && scene.physics->exited(left, 0) == kZone);
        kPut(left, -1);
        scene.run(1);
        RAWFRAME_EXPECT(scene.contact(kZone).overlapping == 2);
        RAWFRAME_EXPECT(scene.world.destroy(left).has_value() && scene.world.destroy(right).has_value());
        scene.run(1);
        RAWFRAME_EXPECT(scene.contact(kZone).exited == 2 && scene.contact(kZone).overlapping == 0 &&
                        scene.physics->exited(kZone, 0).isNull());
    }
}

RAWFRAME_TEST(ARayFindsTheClosestBody) {
    Scene scene;
    const world::EntityHandle kGroundEntity = scene.body(kGround, {.x = 0, .y = 0});
    const world::EntityHandle kBallEntity = scene.body(kBall, {.x = 3, .y = 5});
    scene.run(1);
    // Straight down onto the ground's top, half a meter up.
    const RayHit2D kDown = scene.physics->castRay(0, 5, 0, -10, kEveryClass);
    RAWFRAME_EXPECT(kDown.hit && !kDown.inside && kDown.entity == kGroundEntity);
    RAWFRAME_EXPECT(std::abs(kDown.y - 0.5) < 0.001 && kDown.normalY > 0.99F &&
                    std::abs(kDown.fraction - 0.45F) < 0.001F);
    // Sideways into the ball, where it was after the last step.
    const RayHit2D kAcross = scene.physics->castRay(0, scene.pose(kBallEntity).y, 10, 0, kEveryClass);
    RAWFRAME_EXPECT(kAcross.hit && kAcross.entity == kBallEntity && std::abs(kAcross.x - 2.75) < 0.001);
    // Starting inside the ground, and missing everything.
    const RayHit2D kInside = scene.physics->castRay(0, 0, 0, -1, kEveryClass);
    RAWFRAME_EXPECT(kInside.hit && kInside.inside && kInside.entity == kGroundEntity);
    const RayHit2D kMiss = scene.physics->castRay(0, 5, 0, 10, kEveryClass);
    RAWFRAME_EXPECT(!kMiss.hit && kMiss.entity.isNull());
}

RAWFRAME_TEST(CollisionClassesDecideWhatMeets) {
    constexpr std::uint64_t kPlayer = 0x7a31c0de00000001;
    constexpr std::uint64_t kGhost = 0x7a31c0de00000002;
    constexpr std::uint64_t kCoin = 0x7a31c0de00000003;
    constexpr std::uint64_t kWall = 0x7a31c0de00000004;
    Scene scene{{.gravityY = 0,
                 .collision = {.classes = {{kPlayer, "player"}, {kGhost, "ghost"}, {kCoin, "coin"}, {kWall, "wall"}},
                               .rules = {{kPlayer, kGhost, CollisionRule::Ignore},
                                         {kCoin, kPlayer, CollisionRule::Trigger},
                                         {kCoin, kCoin, CollisionRule::Trigger}},
                               .fallback = CollisionRule::Collide}}};
    const auto kOf = [](Body2D body, std::uint64_t collisionClass) {
        body.collisionClass = collisionClass;
        return body;
    };
    Body2D still = kCrate;
    still.motion = static_cast<std::uint8_t>(physics::Motion::Static);
    const world::EntityHandle kRunner = scene.body(kOf(kBall, kPlayer), {.x = 0, .y = 0}, {.x = 4});
    const world::EntityHandle kGhostEntity = scene.body(kOf(still, kGhost), {.x = 2, .y = 0});
    const world::EntityHandle kCoinEntity = scene.body(kOf(still, kCoin), {.x = 4, .y = 0});
    const world::EntityHandle kWallEntity = scene.body(kOf(still, kWall), {.x = 7, .y = 0});
    Body2D unknown = kBall;
    unknown.collisionClass = 0x7a31c0de000000ff;
    scene.body(unknown, {.x = 0, .y = 10});
    std::uint32_t ghostTouches = 0;
    std::uint32_t coinEntered = 0;
    std::uint32_t runnerEntered = 0;
    world::EntityHandle wallHit;
    for (int tick = 0; tick < 120; ++tick) {
        scene.run(1);
        ghostTouches += scene.contact(kGhostEntity).began + scene.contact(kGhostEntity).entered;
        coinEntered += scene.contact(kCoinEntity).entered;
        runnerEntered += scene.contact(kRunner).entered;
        wallHit = scene.contact(kWallEntity).hit.isNull() ? wallHit : scene.contact(kWallEntity).hit;
    }
    // Through the ghost unaware, through the coin and told of it once on
    // each side, and stopped by the wall.
    RAWFRAME_EXPECT(ghostTouches == 0);
    RAWFRAME_EXPECT(coinEntered == 1 && runnerEntered == 1);
    RAWFRAME_EXPECT(wallHit == kRunner && scene.pose(kRunner).x < 6.5);
    // A body of a class the document does not declare is not made.
    RAWFRAME_EXPECT(scene.physics->statistics().bodiesRefused == 1 && scene.physics->statistics().bodiesMade == 4);

    // A document that is not well formed is refused, as rawframe.collision
    // says.
    const auto kMade = Physics2D::create({.collision = {.classes = {{kPlayer, "player"}, {kPlayer, "again"}}}});
    RAWFRAME_EXPECT(!kMade.has_value() &&
                    kMade.error().code() == physics::code(physics::PhysicsError::InvalidDocument));
}

RAWFRAME_TEST(ARayCastBackInTimeFindsWhereBodiesWere) {
    Scene scene{{.gravityY = 0, .historyTicks = 16}};
    const world::EntityHandle kTarget = scene.body(kCrate, {.x = 0, .y = 0}, {.x = 6});
    std::vector<double> xAt;
    for (int tick = 0; tick < 30; ++tick) {
        scene.run(1);
        xAt.push_back(scene.pose(kTarget).x);
    }
    const double kThen = xAt[20];
    // Where it was at tick 20 it is no longer: a ray there now misses, and
    // cast back to tick 20 it hits, with the hit where the body was.
    RAWFRAME_EXPECT(!scene.physics->castRay(kThen, 5, 0, -10, kEveryClass).hit);
    const RayHit2D kBack = scene.physics->castRayAt(kThen, 5, 0, -10, {.base = 20, .fraction = 0}, kEveryClass);
    RAWFRAME_EXPECT(kBack.hit && kBack.entity == kTarget && !kBack.discontinuous);
    RAWFRAME_EXPECT(std::abs(kBack.x - kThen) < 1e-9 && std::abs(kBack.y - 0.5) < 1e-6 && kBack.normalY > 0.99F);
    // Between two ticks, as a client shows it: half way from 20 to 21, a
    // ray just past the right edge at 20 hits, and at 20 itself misses.
    const double kEdge = ((xAt[20] + xAt[21]) / 2) + 0.49;
    RAWFRAME_EXPECT(scene.physics->castRayAt(kEdge, 5, 0, -10, {.base = 20, .fraction = 32768}, kEveryClass).hit);
    RAWFRAME_EXPECT(!scene.physics->castRayAt(kEdge, 5, 0, -10, {.base = 20, .fraction = 0}, kEveryClass).hit);
    // Older than the history keeps: clamped to its oldest tick, and counted.
    const RayHit2D kOld = scene.physics->castRayAt(xAt[29 - 15], 5, 0, -10, {.base = 2, .fraction = 0}, kEveryClass);
    RAWFRAME_EXPECT(kOld.hit && kOld.entity == kTarget);
    RAWFRAME_EXPECT(scene.physics->statistics().rewindsClamped == 1 && scene.physics->statistics().raysRewound == 4);
    // A body made since has no trail back: tried where it is, and marked.
    const world::EntityHandle kLate = scene.body(kBall, {.x = -5, .y = 0});
    scene.run(1);
    const RayHit2D kNew = scene.physics->castRayAt(-5, 5, 0, -10, {.base = 20, .fraction = 0}, kEveryClass);
    RAWFRAME_EXPECT(kNew.hit && kNew.entity == kLate && kNew.discontinuous);
}

RAWFRAME_TEST(SettingsAndWorldsOutOfRangeAreRefused) {
    for (const Physics2DSettings& kSettings : {Physics2DSettings{.substeps = 0},
                                               Physics2DSettings{.bodyCapacity = 0},
                                               Physics2DSettings{.gravityY = std::nanf("")},
                                               // A history past 64 MiB.
                                               Physics2DSettings{.historyTicks = 1024}}) {
        const auto kMade = Physics2D::create(kSettings);
        RAWFRAME_EXPECT(!kMade.has_value() && kMade.error().code() == code(Physics2DError::InvalidSettings));
    }
    RAWFRAME_EXPECT(Physics2D::create({.bodyCapacity = 1024, .historyTicks = 1024}).has_value());
    // A tick Maul2D cannot step, a minute or a two-millionth of a second
    // long, is refused before anything changes; a tick of ten seconds steps.
    {
        Scene scene;
        const world::EntityHandle kFalling = scene.body(kCrate, {.y = 1, .c = 1});
        for (const world::TickRate kRate : {*world::TickRate::of(1, 60), *world::TickRate::of(2'000'000)}) {
            const auto kRan = scene.schedule->runTick(scene.world, scene.tick, kRate);
            RAWFRAME_EXPECT(kRan.has_value() && kRan->failures.size() == 1 && kRan->failures[0].system == kStepSystem &&
                            kRan->failures[0].error.code() == code(Physics2DError::InvalidSettings));
        }
        RAWFRAME_EXPECT(scene.physics->statistics().steps == 0 && scene.physics->statistics().bodiesMade == 0);
        const auto kRan = scene.schedule->runTick(scene.world, scene.tick, *world::TickRate::of(1, 10));
        RAWFRAME_EXPECT(kRan.has_value() && kRan->failures.empty());
        RAWFRAME_EXPECT(scene.physics->statistics().steps == 1 && scene.pose(kFalling).y < 1);
    }
    // A World without the physics components.
    schema::RegistryBuilder builder;
    builder.add<Pose2D>();
    const auto kSchema = *builder.freeze();
    auto physics = *Physics2D::create({});
    std::vector<world::SystemDeclaration> declarations;
    RAWFRAME_EXPECT(!physics->declareSystems(*kSchema, declarations).has_value());
}

RAWFRAME_TEST(ARayAmongOneClassSeesThroughTheRest) {
    constexpr std::uint64_t kPlayer = 0x51;
    constexpr std::uint64_t kUndeclared = 0x52;
    Scene scene({.gravityY = 0, .historyTicks = 8, .collision = {.classes = {{kPlayer, "player"}}}});
    // A wall of no class between the origin and a player moving up.
    const world::EntityHandle kWall = scene.body(Body2D{.motion = static_cast<std::uint8_t>(physics::Motion::Static),
                                                        .shape = static_cast<std::uint8_t>(Shape::Box),
                                                        .width = 0.5F,
                                                        .height = 2},
                                                 {.x = 2});
    const world::EntityHandle kTarget =
        scene.body(Body2D{.motion = static_cast<std::uint8_t>(physics::Motion::Kinematic),
                          .shape = static_cast<std::uint8_t>(Shape::Circle),
                          .collisionClass = kPlayer,
                          .width = 0.5F},
                   {.x = 5},
                   {.y = 3});
    scene.run(10);
    RAWFRAME_EXPECT(scene.physics->castRay(0, 0.5, 10, 0, kEveryClass).entity == kWall);
    // Where the player is now, and not where it was.
    const double kNowY = scene.pose(kTarget).y;
    const RayHit2D kNow = scene.physics->castRay(0, kNowY, 10, 0, kPlayer);
    RAWFRAME_EXPECT(kNow.entity == kTarget && std::abs(kNow.x - 4.5) < 0.001);
    RAWFRAME_EXPECT(!scene.physics->castRay(0, -0.3, 10, 0, kPlayer).hit);
    RAWFRAME_EXPECT(!scene.physics->castRay(0, kNowY, 10, 0, kUndeclared).hit);
    // Back to tick 2, when it was about the origin.
    RAWFRAME_EXPECT(scene.physics->castRayAt(0, -0.3, 10, 0, {.base = 2, .fraction = 0}, kPlayer).entity == kTarget);
    RAWFRAME_EXPECT(scene.physics->castRayAt(0, -0.3, 10, 0, {.base = 2, .fraction = 0}, kEveryClass).entity == kWall);
    RAWFRAME_EXPECT(!scene.physics->castRayAt(0, -0.3, 10, 0, {.base = 2, .fraction = 0}, kUndeclared).hit);
}

RAWFRAME_TEST(AShapeSweptAndAShapeOverlappedFindTheirBodies) {
    constexpr std::uint64_t kMarked = 0x61;
    Scene scene({.gravityY = 0,
                 .collision = {.classes = {{kMarked, "marked"}},
                               .rules = {{kMarked, kMarked, physics::CollisionRule::Trigger}}}});
    const Body2D kBlock{.motion = static_cast<std::uint8_t>(physics::Motion::Static),
                        .shape = static_cast<std::uint8_t>(Shape::Box),
                        .width = 0.5F,
                        .height = 0.5F};
    Body2D marked = kBlock;
    marked.collisionClass = kMarked;
    const world::EntityHandle kFirst = scene.body(kBlock, {.x = 2});
    const world::EntityHandle kSecond = scene.body(marked, {.x = 5});
    scene.run(1);
    // A ray over the first block misses it; a circle of a quarter meter along
    // the same line grazes its top.
    RAWFRAME_EXPECT(!scene.physics->castRay(-2, 0.7, 10, 0, physics::kEveryClass).hit);
    const RayHit2D kSwept = scene.physics->castCircle(-2, 0.7, 0.25F, 10, 0, physics::kEveryClass);
    RAWFRAME_EXPECT(kSwept.hit && kSwept.entity == kFirst && !kSwept.inside && kSwept.fraction < 0.5F);
    // Among the marked class it passes the first.
    RAWFRAME_EXPECT(scene.physics->castCircle(-2, 0.7, 0.25F, 10, 0, kMarked).entity == kSecond);
    // Started inside: met there, with no normal.
    const RayHit2D kInside = scene.physics->castCircle(2, 0, 0.1F, 1, 0, physics::kEveryClass);
    RAWFRAME_EXPECT(kInside.hit && kInside.inside && kInside.entity == kFirst && kInside.fraction == 0);
    // Between the two: a meter from each face, so a circle of 1.2 meets both,
    // in entity order, and one of 0.8 neither.
    std::vector<world::EntityHandle> found;
    scene.physics->overlapCircle(3.5, 0, 1.2F, physics::kEveryClass, found);
    RAWFRAME_EXPECT(found.size() == 2 && found[0] == kFirst && found[1] == kSecond);
    scene.physics->overlapCircle(3.5, 0, 0.8F, physics::kEveryClass, found);
    RAWFRAME_EXPECT(found.empty());
    scene.physics->overlapCircle(3.5, 0, 1.2F, kMarked, found);
    RAWFRAME_EXPECT(found.size() == 1 && found[0] == kSecond);
    scene.physics->overlapCircle(3.5, 0, 1.2F, 0x62, found);
    RAWFRAME_EXPECT(found.empty());
    // A stick two meters long, upright a meter and more before the first block:
    // lying down it reaches the block, and going up it meets its underside.
    constexpr Pose2D kLying{.x = 0.7, .c = 0, .s = 1};
    for (const Shape kShape : {Shape::Box, Shape::Capsule}) {
        const Probe2D kStick{.shape = static_cast<std::uint8_t>(kShape), .width = 0.1F, .height = 1};
        scene.physics->overlapShape(kStick, {.x = 0.7}, physics::kEveryClass, found);
        RAWFRAME_EXPECT(found.empty());
        scene.physics->overlapShape(kStick, kLying, physics::kEveryClass, found);
        RAWFRAME_EXPECT(found.size() == 1 && found[0] == kFirst);
        RAWFRAME_EXPECT(!scene.physics->castShape(kStick, {.x = 0.7, .y = -3}, {0, 6}, physics::kEveryClass).hit);
        Pose2D under = kLying;
        under.y = -3;
        const RayHit2D kUp = scene.physics->castShape(kStick, under, {0, 6}, physics::kEveryClass);
        RAWFRAME_EXPECT(kUp.entity == kFirst && std::abs(kUp.fraction - 0.4F) < 0.01F && kUp.normalY < -0.9F);
    }
    // Everything along a ray, the nearest first and each body once, though the
    // second has a sensor twin.
    std::vector<RayHit2D> hits;
    const auto kEach = [&](std::uint64_t among, std::uint32_t index) {
        scene.physics->castRayEach(-2, 0, 10, 0, among, hits);
        return index < hits.size() ? hits[index] : RayHit2D{};
    };
    RAWFRAME_EXPECT(kEach(physics::kEveryClass, 0).entity == kFirst);
    RAWFRAME_EXPECT(kEach(physics::kEveryClass, 1).entity == kSecond);
    RAWFRAME_EXPECT(std::abs(kEach(physics::kEveryClass, 1).fraction - 0.65F) < 0.001F);
    RAWFRAME_EXPECT(!kEach(physics::kEveryClass, 2).hit && kEach(kMarked, 0).entity == kSecond);
    // And along the sweep of a shape, met as much sooner as it is wide.
    const Probe2D kRound{.width = 0.5F};
    const auto kAlong = [&](std::uint32_t index) {
        scene.physics->castShapeEach(kRound, {.x = -2}, {10, 0}, physics::kEveryClass, hits);
        return index < hits.size() ? hits[index] : RayHit2D{};
    };
    RAWFRAME_EXPECT(kAlong(0).entity == kFirst && kAlong(1).entity == kSecond && !kAlong(2).hit);
    // But for the one that asks, which would be the first.
    const Probe2D kSelf{.width = 0.5F, .without = kFirst};
    RAWFRAME_EXPECT(scene.physics->castShape(kSelf, {.x = -2}, {10, 0}, physics::kEveryClass).entity == kSecond);
    RAWFRAME_EXPECT(scene.physics->toldLast() == 3);
    scene.physics->overlapShape(kSelf, {.x = 1.4}, physics::kEveryClass, found);
    RAWFRAME_EXPECT(found.empty() && scene.physics->toldLast() == 1);
    RAWFRAME_EXPECT(std::abs(kAlong(1).fraction - 0.6F) < 0.001F);
}

namespace {

constexpr auto kFree = static_cast<std::uint8_t>(JointAxis::Free);
constexpr auto kLimited = static_cast<std::uint8_t>(JointAxis::Limited);

constexpr Body2D kPostBody{.motion = static_cast<std::uint8_t>(Motion::Static),
                           .shape = static_cast<std::uint8_t>(Shape::Box),
                           .width = 0.1F,
                           .height = 0.1F};

/// A bar a meter long along x, its own middle at its origin.
constexpr Body2D kBar{.motion = static_cast<std::uint8_t>(Motion::Dynamic),
                      .shape = static_cast<std::uint8_t>(Shape::Box),
                      .width = 0.5F,
                      .height = 0.05F,
                      .density = 100};

world::EntityHandle joint(Scene& scene, const Joint2D& joint) {
    const world::EntityHandle kEntity = *scene.world.create();
    RAWFRAME_EXPECT(scene.world.insert(kEntity, *scene.schema->key<Joint2D>(), joint).has_value());
    return kEntity;
}

/// A bar whose left end is held at the post's middle.
Joint2D heldAtItsEnd(world::EntityHandle post, world::EntityHandle bar) {
    return Joint2D{.a = post, .b = bar, .anchorBX = -0.5F};
}

double distance(const Pose2D& from, double x, double y) {
    return std::sqrt(((from.x - x) * (from.x - x)) + ((from.y - y) * (from.y - y)));
}

} // namespace

RAWFRAME_TEST(AHingeSwingsAWeldHoldsAndASliderStopsAtItsLimit) {
    Scene scene;
    const world::EntityHandle kPost = scene.body(kPostBody, {.y = 5});
    const world::EntityHandle kSwinging = scene.body(kBar, {.x = 0.5, .y = 5});
    Joint2D hinge = heldAtItsEnd(kPost, kSwinging);
    hinge.angular = kFree;
    static_cast<void>(joint(scene, hinge));
    const world::EntityHandle kOtherPost = scene.body(kPostBody, {.x = 5, .y = 5});
    const world::EntityHandle kWelded = scene.body(kBar, {.x = 5.5, .y = 5});
    static_cast<void>(joint(scene, heldAtItsEnd(kOtherPost, kWelded)));
    // Free along the frame's y, up and down with the axis along x, until
    // half a meter below.
    const world::EntityHandle kThirdPost = scene.body(kPostBody, {.x = -5, .y = 5});
    const world::EntityHandle kSliding = scene.body(kBar, {.x = -4.5, .y = 5});
    Joint2D slider = heldAtItsEnd(kThirdPost, kSliding);
    slider.linearY = kLimited;
    slider.linearLowerY = -0.5F;
    slider.linearUpperY = 0.5F;
    static_cast<void>(joint(scene, slider));
    scene.run(90);

    const Pose2D& kSwung = scene.pose(kSwinging);
    RAWFRAME_EXPECT(std::abs(distance(kSwung, 0, 5) - 0.5) < 0.02 && kSwung.y < 4.9);
    RAWFRAME_EXPECT(distance(scene.pose(kWelded), 5.5, 5) < 0.01);
    const Pose2D& kSlid = scene.pose(kSliding);
    RAWFRAME_EXPECT(std::abs(kSlid.y - 4.5) < 0.02 && std::abs(kSlid.x + 4.5) < 0.01);
    RAWFRAME_EXPECT(scene.physics->statistics().jointsMade == 3 && scene.physics->statistics().jointsRefused == 0);
}

RAWFRAME_TEST(AMotorTurnsAHingeAndAJointFollowsItsBodies) {
    Scene scene{{.gravityY = 0}};
    const world::EntityHandle kPost = scene.body(kPostBody, {});
    const world::EntityHandle kWheel = scene.body(kBar, {.x = 0.5});
    Joint2D driven = heldAtItsEnd(kPost, kWheel);
    driven.angular = kFree;
    driven.motor = 3;
    driven.motorSpeed = 2;
    driven.motorEffort = 1000;
    const world::EntityHandle kJoint = joint(scene, driven);
    scene.run(30);
    RAWFRAME_EXPECT(std::abs(scene.velocity(kWheel).angular - 2.0F) < 0.05F);
    // The post moved is made again, and the joint with it.
    scene.pose(kPost).x = 3;
    scene.run(30);
    RAWFRAME_EXPECT(scene.physics->statistics().jointsMade == 2 &&
                    std::abs(distance(scene.pose(kWheel), 3, 0) - 0.5) < 0.05);
    RAWFRAME_EXPECT(scene.world.destroy(kJoint).has_value());
    scene.run(1);
    RAWFRAME_EXPECT(scene.physics->statistics().jointsRemoved == 1);
}

RAWFRAME_TEST(AJointOfAShapeMaul2DHasNotIsRefused) {
    Scene scene{{.jointCapacity = 1}};
    scene.meansRefusals = true;
    const world::EntityHandle kPost = scene.body(kPostBody, {.y = 5});
    const world::EntityHandle kBarEntity = scene.body(kBar, {.x = 0.5, .y = 5});
    Joint2D bothLinear = heldAtItsEnd(kPost, kBarEntity);
    bothLinear.linearX = kFree;
    bothLinear.linearY = kFree;
    Joint2D wheel = heldAtItsEnd(kPost, kBarEntity);
    wheel.linearY = kFree;
    wheel.angular = kFree;
    Joint2D lockedMotor = heldAtItsEnd(kPost, kBarEntity);
    lockedMotor.angular = kFree;
    lockedMotor.motor = 1;
    Joint2D noMode = heldAtItsEnd(kPost, kBarEntity);
    noMode.angular = 3;
    // Not a number, where a hinge does not read it.
    Joint2D noNumber = Joint2D{.a = kPost, .b = kBarEntity, .angular = kFree};
    noNumber.maxLength = std::numeric_limits<float>::infinity();
    for (const Joint2D& kRefused :
         {bothLinear, wheel, lockedMotor, noMode, Joint2D{.a = kPost, .b = kPost}, noNumber}) {
        static_cast<void>(joint(scene, kRefused));
    }
    // Named in the log once each, by what is at fault.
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
    RAWFRAME_EXPECT(told.fields == std::vector<std::string>({"", "", "", "angular", "", "maxLength"}));
    RAWFRAME_EXPECT(scene.physics->statistics().jointsRefused == 6 && scene.physics->statistics().jointsMade == 0);
    // Of two sound ones, one past the room for them says so.
    told.fields.clear();
    const world::EntityHandle kFirst = joint(scene, heldAtItsEnd(kPost, kBarEntity));
    static_cast<void>(joint(scene, heldAtItsEnd(kPost, kBarEntity)));
    scene.run(1, router.emitter());
    RAWFRAME_EXPECT(told.fields == std::vector<std::string>({"no room"}));
    // It is made in the step in which the other goes.
    RAWFRAME_EXPECT(scene.world.destroy(kFirst).has_value());
    scene.run(1, router.emitter());
    RAWFRAME_EXPECT(scene.physics->statistics().jointsMade == 2 && told.fields.size() == 1);
}

RAWFRAME_TEST(AJointBreaksPastItsLimitAndWaitsToBeMended) {
    Scene scene;
    const world::EntityHandle kPost = scene.body(kPostBody, {.y = 5});
    const world::EntityHandle kHung = scene.body(kBar, {.x = 0.5, .y = 5});
    // Ten kilograms a meter of bar weigh a hundred newtons, far past one.
    Joint2D weak = heldAtItsEnd(kPost, kHung);
    weak.breakForce = 1;
    const world::EntityHandle kJoint = joint(scene, weak);
    scene.run(30);
    Joint2D& held = *scene.world.get(kJoint, *scene.schema->key<Joint2D>());
    RAWFRAME_EXPECT(held.broken && scene.physics->statistics().jointsBroken == 1 && scene.pose(kHung).y < 4.5);
    held.broken = false;
    held.breakForce = 0;
    scene.run(1);
    RAWFRAME_EXPECT(scene.physics->statistics().jointsMade == 2 && !held.broken);
}

RAWFRAME_TEST(ARodARopeAndASpringHoldWhatHangsFromThem) {
    constexpr auto kDistance = static_cast<std::uint8_t>(physics::JointKind::Distance);
    const auto kHang = [](const Pose2D& start, const Joint2D& made) {
        Scene scene;
        const world::EntityHandle kPost = scene.body(kPostBody, {.y = 5});
        const world::EntityHandle kBob = scene.body(kBall, start);
        Joint2D held = made;
        held.a = kPost;
        held.b = kBob;
        static_cast<void>(joint(scene, held));
        double farthest = 0;
        for (int tick = 0; tick < 240; ++tick) {
            scene.run(1);
            farthest = std::max(farthest, distance(scene.pose(kBob), 0, 5));
        }
        RAWFRAME_EXPECT(scene.physics->statistics().jointsMade == 1);
        return std::pair{distance(scene.pose(kBob), 0, 5), farthest};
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
    Body2D heavy = kCrate;
    heavy.density = 2;
    const world::EntityHandle kHeavy = scene.body(heavy, {.x = -1, .y = 3});
    const world::EntityHandle kLight = scene.body(kCrate, {.x = 1, .y = 3});
    static_cast<void>(joint(scene,
                            Joint2D{.a = kHeavy,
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
    const world::EntityHandle kDriver = scene.body(kCrate, {.x = -1, .y = 5});
    const world::EntityHandle kDriven = scene.body(kCrate, {.x = 1, .y = 5});
    Joint2D driving{.a = kFrame, .b = kDriver, .anchorAX = -1, .motorSpeed = 2, .motorEffort = 1000};
    driving.angular = kFree;
    driving.motor = 3;
    static_cast<void>(joint(scene, driving));
    Joint2D driven{.a = kFrame, .b = kDriven, .anchorAX = 1};
    driven.angular = kFree;
    static_cast<void>(joint(scene, driven));
    // Meshed: the driven cog turns the other way, as fast with a ratio of 1.
    static_cast<void>(joint(
        scene,
        Joint2D{.a = kDriver, .b = kDriven, .kind = static_cast<std::uint8_t>(physics::JointKind::Gear), .ratio = 1}));
    scene.run(60);
    RAWFRAME_EXPECT(std::abs(scene.velocity(kDriver).angular - 2) < 0.05);
    RAWFRAME_EXPECT(std::abs(scene.velocity(kDriven).angular + 2) < 0.05);

    // A wheel below a fixed chassis: its spring holds it under gravity's sag,
    // and its motor spins it.
    Scene car;
    const world::EntityHandle kChassis = car.body(kPostBody, {.y = 5});
    const world::EntityHandle kWheel = car.body(kBall, {.y = 4.5});
    static_cast<void>(joint(car,
                            Joint2D{.a = kChassis,
                                    .b = kWheel,
                                    .anchorAY = -0.5F,
                                    .axisY = 1,
                                    .motorSpeed = 3,
                                    .motorEffort = 100,
                                    .motor = 3,
                                    .kind = static_cast<std::uint8_t>(physics::JointKind::Wheel),
                                    .minLength = -0.3F,
                                    .maxLength = 0.3F,
                                    .springHertz = 4,
                                    .springDampingRatio = 1}));
    car.run(120);
    const double kSag = 10 / ((2 * std::numbers::pi * 4) * (2 * std::numbers::pi * 4));
    RAWFRAME_EXPECT(std::abs(car.pose(kWheel).y - (4.5 - kSag)) < 0.02 && std::abs(car.pose(kWheel).x) < 0.01);
    RAWFRAME_EXPECT(std::abs(car.velocity(kWheel).angular) > 2.5F);
    RAWFRAME_EXPECT(car.physics->statistics().jointsMade == 1);

    // A kind there is none of is refused.
    static_cast<void>(joint(car, Joint2D{.a = kChassis, .b = kWheel, .kind = 9}));
    car.run(1);
    RAWFRAME_EXPECT(car.physics->statistics().jointsRefused == 1);
}

RAWFRAME_TEST(AHingesSpringPullsItBackToWhereItWasMade) {
    Scene scene;
    const world::EntityHandle kPost = scene.body(kPostBody, {.y = 5});
    const world::EntityHandle kSprung = scene.body(kBar, {.x = 0.5, .y = 5});
    Joint2D hinge = heldAtItsEnd(kPost, kSprung);
    hinge.angular = kFree;
    hinge.springHertz = 3;
    hinge.springDampingRatio = 1;
    static_cast<void>(joint(scene, hinge));
    scene.run(120);
    // Gravity bends it down a little; the spring holds it near level.
    RAWFRAME_EXPECT(scene.pose(kSprung).y > 4.8 && scene.pose(kSprung).x > 0.45);
}

RAWFRAME_TEST(ASlidersSpringHoldsItsTravelNearWhereItWasMade) {
    // A bar held by its middle half a meter below a post, free up and down
    // it on a spring of 2 Hz: it sags by g over the spring's angular
    // frequency squared, and no further. Held by its middle, so the spring
    // pulls on the bar's mass alone, with no lever to turn it.
    Scene scene;
    const world::EntityHandle kPost = scene.body(kPostBody, {.y = 5});
    const world::EntityHandle kSprung = scene.body(kBar, {.y = 4.5});
    Joint2D slider{.a = kPost, .b = kSprung, .anchorAY = -0.5F};
    slider.linearY = kFree;
    slider.springHertz = 2;
    slider.springDampingRatio = 1;
    static_cast<void>(joint(scene, slider));
    // And one without a spring, which falls.
    const world::EntityHandle kOtherPost = scene.body(kPostBody, {.x = 5, .y = 5});
    const world::EntityHandle kLoose = scene.body(kBar, {.x = 5, .y = 4.5});
    Joint2D loose{.a = kOtherPost, .b = kLoose, .anchorAY = -0.5F};
    loose.linearY = kFree;
    static_cast<void>(joint(scene, loose));
    scene.run(120);
    const double kSag = 10 / ((2 * std::numbers::pi * 2) * (2 * std::numbers::pi * 2));
    RAWFRAME_EXPECT(std::abs(scene.pose(kSprung).y - (4.5 - kSag)) < 0.02 && std::abs(scene.pose(kSprung).x) < 0.01);
    RAWFRAME_EXPECT(scene.pose(kLoose).y < 3);
}

RAWFRAME_TEST(TheAirTakesABodyUpToItsSpeedAndLetsItSleep) {
    // A crate of a kilogram falls until the air holds it. One that friction
    // holds against a light wind sleeps, and a storm takes it along.
    const auto kAir = std::make_shared<wind::Field>(wind::Wind{.velocityX = 2}, std::span<const wind::Placed>{});
    Scene scene{Physics2DSettings{.air = kAir}};
    static_cast<void>(scene.body(kGround, {.y = -0.5, .c = 1}));
    const world::EntityHandle kRests = scene.body(kCrate, {.y = 0.5, .c = 1});
    const world::EntityHandle kFalls = scene.body(kCrate, {.x = 50, .y = 500, .c = 1});
    for (const world::EntityHandle kEach : {kRests, kFalls}) {
        RAWFRAME_EXPECT(scene.world.insert(kEach, *scene.schema->key<AirDrag2D>(), AirDrag2D{.area = 1}).has_value());
    }
    scene.run(180);
    RAWFRAME_EXPECT(std::abs(scene.velocity(kFalls).y + std::sqrt(10 / 0.6F)) < 0.1F && scene.velocity(kFalls).x <= 2);
    RAWFRAME_EXPECT(scene.world.destroy(kFalls).has_value());
    scene.run(1);
    const std::uint64_t kPushes = scene.physics->statistics().airPushes;
    scene.run(60);
    RAWFRAME_EXPECT(scene.physics->statistics().airPushes == kPushes && std::abs(scene.pose(kRests).x) < 0.01);
    *kAir = wind::Field{{.velocityX = 12}, {}};
    scene.run(60);
    RAWFRAME_EXPECT(scene.physics->statistics().airWoken == 1 && scene.pose(kRests).x > 1);
}

RAWFRAME_TEST(AConstantForceActsEveryStepInTheFrameItIsGiven) {
    // A crate of one kilogram held up against gravity by ten newtons.
    Scene scene;
    const world::EntityHandle kHeld = scene.body(kCrate, {.x = 0, .y = 3, .c = 1});
    RAWFRAME_EXPECT(scene.world.insert(kHeld, *scene.schema->key<Force2D>(), Force2D{.y = 10}).has_value());
    scene.run(60);
    RAWFRAME_EXPECT(std::abs(scene.pose(kHeld).y - 3) < 0.01 && scene.physics->statistics().forcesApplied == 60);

    // In the body's frame, turned a quarter, its +y pushes along -x.
    const world::EntityHandle kTurned = scene.body(kCrate, {.x = 5, .y = 3, .c = 0, .s = 1});
    RAWFRAME_EXPECT(
        scene.world.insert(kTurned, *scene.schema->key<Force2D>(), Force2D{.y = 20, .local = true}).has_value());
    scene.run(30);
    RAWFRAME_EXPECT(scene.pose(kTurned).x < 5 - 0.5 && scene.velocity(kTurned).x < -5);

    // Off its center, a force turns the body as well; a torque turns it alone.
    const world::EntityHandle kPushed = scene.body(kCrate, {.x = -5, .y = 3, .c = 1});
    RAWFRAME_EXPECT(
        scene.world
            .insert(kPushed, *scene.schema->key<Force2D>(), Force2D{.x = 5, .y = 10, .pointY = 0.5F, .atPoint = true})
            .has_value());
    const world::EntityHandle kSpun = scene.body(kCrate, {.x = -10, .y = 3, .c = 1});
    RAWFRAME_EXPECT(
        scene.world.insert(kSpun, *scene.schema->key<Force2D>(), Force2D{.y = 10, .torque = 1}).has_value());
    scene.run(10);
    RAWFRAME_EXPECT(scene.velocity(kPushed).x > 0.5F && scene.velocity(kPushed).angular < -0.5F);
    RAWFRAME_EXPECT(scene.velocity(kSpun).angular > 0.5F && std::abs(scene.pose(kSpun).y - 3) < 0.01);

    // A kinematic body takes none of it, nor does a force past 1e20.
    const world::EntityHandle kStill =
        scene.body(Body2D{.motion = static_cast<std::uint8_t>(physics::Motion::Kinematic),
                          .shape = static_cast<std::uint8_t>(Shape::Box),
                          .width = 0.5F,
                          .height = 0.5F},
                   {.x = 10, .y = 3, .c = 1});
    RAWFRAME_EXPECT(scene.world.insert(kStill, *scene.schema->key<Force2D>(), Force2D{.y = 10}).has_value());
    const world::EntityHandle kHuge = scene.body(kCrate, {.x = 15, .y = 3, .c = 1});
    RAWFRAME_EXPECT(scene.world.insert(kHuge, *scene.schema->key<Force2D>(), Force2D{.y = 1e30F}).has_value());
    const std::uint64_t kBefore = scene.physics->statistics().forcesApplied;
    scene.run(10);
    RAWFRAME_EXPECT(scene.pose(kStill).y == 3 && scene.pose(kHuge).y < 3);
    RAWFRAME_EXPECT(scene.physics->statistics().forcesApplied - kBefore == 40);
}

RAWFRAME_TEST(AnAlignDrivePullsABodyToItsPoseAndFollowsItWhenItMoves) {
    Scene scene;
    const world::EntityHandle kHeld = scene.body(kCrate, {.x = 0, .y = 3, .c = 1});
    Align2D align{.x = 2, .y = 3, .c = 0, .s = 1, .hertz = 5, .dampingRatio = 1, .maxForce = 1000, .maxTorque = 1000};
    RAWFRAME_EXPECT(scene.world.insert(kHeld, *scene.schema->key<Align2D>(), align).has_value());
    const auto kNear = [&scene, kHeld](const Align2D& to, double within) {
        const Pose2D& kAt = scene.pose(kHeld);
        const double kTurn = (double{kAt.c} * to.c) + (double{kAt.s} * to.s);
        return std::abs(kAt.x - to.x) < within && std::abs(kAt.y - to.y) < within && kTurn > 0.999;
    };
    scene.run(120);
    RAWFRAME_EXPECT(kNear(align, 0.03));
    RAWFRAME_EXPECT(scene.physics->statistics().alignsMade == 1);

    // Aimed elsewhere, it follows, with the same drive.
    align.x = -2;
    align.y = 4;
    *scene.world.get(kHeld, *scene.schema->key<Align2D>()) = align;
    scene.run(120);
    RAWFRAME_EXPECT(kNear(align, 0.03));
    RAWFRAME_EXPECT(scene.physics->statistics().alignsMade == 1);

    // With no force toward the position it holds the angle only, and falls.
    align.maxForce = 0;
    *scene.world.get(kHeld, *scene.schema->key<Align2D>()) = align;
    scene.run(30);
    RAWFRAME_EXPECT(scene.pose(kHeld).y < 4 - 0.5 && scene.velocity(kHeld).y < -2);
    RAWFRAME_EXPECT(scene.physics->statistics().alignsMade == 2);

    // Taken away, nothing holds it.
    RAWFRAME_EXPECT(scene.world.remove(kHeld, *scene.schema->key<Align2D>()).has_value());
    scene.run(1);
}

RAWFRAME_TEST(AnAlignDriveThatCannotBeMadeWaits) {
    Scene scene;
    const world::EntityHandle kLoose = scene.body(kCrate, {.x = 0, .y = 3, .c = 1});
    RAWFRAME_EXPECT(scene.world
                        .insert(kLoose,
                                *scene.schema->key<Align2D>(),
                                Align2D{.y = 3, .hertz = 0, .dampingRatio = 1, .maxForce = 100, .maxTorque = 100})
                        .has_value());
    scene.run(30);
    RAWFRAME_EXPECT(scene.pose(kLoose).y < 3 - 0.5);
    RAWFRAME_EXPECT(scene.physics->statistics().alignsRefused == 1 && scene.physics->statistics().alignsMade == 0);
    // Mended, it pulls.
    scene.world.get(kLoose, *scene.schema->key<Align2D>())->hertz = 5;
    scene.run(120);
    RAWFRAME_EXPECT(std::abs(scene.pose(kLoose).y - 3) < 0.03 && scene.physics->statistics().alignsMade == 1);
}

RAWFRAME_TEST(AttachedEntitiesFollowTheirParents) {
    Scene scene{{.gravityY = 0}};
    // A body turning a quarter turn a second, moving along x.
    const world::EntityHandle kCart = scene.body(kBall, {.c = 1}, {.x = 1, .angular = 1.5707964F});
    const world::EntityHandle kHand = *scene.world.create();
    const world::EntityHandle kArm = *scene.world.create();
    RAWFRAME_EXPECT(
        scene.world.insert(kHand, *scene.schema->key<Attach2D>(), Attach2D{.parent = kArm, .x = 1}).has_value());
    RAWFRAME_EXPECT(scene.world.insert(kHand, *scene.schema->key<Pose2D>(), Pose2D{}).has_value());
    RAWFRAME_EXPECT(
        scene.world.insert(kArm, *scene.schema->key<Attach2D>(), Attach2D{.parent = kCart, .x = 2}).has_value());
    RAWFRAME_EXPECT(scene.world.insert(kArm, *scene.schema->key<Pose2D>(), Pose2D{}).has_value());
    scene.run(60);
    // A second on: the cart at x 1, turned a quarter; the arm's +x offset
    // now points along +y, and the hand a meter further along it.
    const Pose2D& kCartPose = scene.pose(kCart);
    const Pose2D& kHandPose = scene.pose(kHand);
    RAWFRAME_EXPECT(std::abs(kHandPose.x - kCartPose.x) < 0.05 && std::abs(kHandPose.y - (kCartPose.y + 3)) < 0.05);
    RAWFRAME_EXPECT(std::abs(kHandPose.s - 1) < 0.02 && scene.physics->statistics().attachmentsRefused == 0);
}

RAWFRAME_TEST(AWorldHasRoomForEachOfItsBodiesAndSaysWhichFoundNone) {
    // Eight crates of a class that triggers, each with a second shape for that, in a World
    // for eight; and two that find none.
    constexpr std::uint64_t kCoin = 0xC1;
    Scene scene{
        {.bodyCapacity = 8,
         .shapeCapacity = 8,
         .collision = {.classes = {{kCoin, "coin"}}, .rules = {{kCoin, kCoin, physics::CollisionRule::Trigger}}}}};
    const Body2D kOne{.motion = static_cast<std::uint8_t>(Motion::Dynamic),
                      .shape = static_cast<std::uint8_t>(Shape::Box),
                      .collisionClass = kCoin,
                      .width = 0.5F,
                      .height = 0.5F,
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
