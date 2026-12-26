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
#include <cstring>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::physics2d;
using namespace rawframe::physics;

namespace {

std::shared_ptr<const schema::SchemaRegistry> registry() {
    schema::RegistryBuilder builder;
    builder.add<Body2D>()
        .add<Pose2D>()
        .add<Velocity2D>()
        .add<Impulse2D>()
        .add<Target2D>()
        .add<Contact2D>()
        .add<Character2D>()
        .add<Joint2D>()
        .add<Attach2D>()
        .add<Tiles2D>()
        .add<Force2D>()
        .add<Align2D>()
        .add<AirDrag2D>();
    return *builder.freeze();
}

/// A World with physics, ticked at 60 Hz.
struct Scene {
    std::shared_ptr<const schema::SchemaRegistry> schema = registry();
    world::World world{schema};
    std::unique_ptr<Physics2D> physics;
    std::optional<world::Schedule> schedule;
    world::TickIndex tick;

    explicit Scene(const Physics2DSettings& settings = {}) {
        physics = *Physics2D::create(settings);
        std::vector<world::SystemDeclaration> declarations;
        RAWFRAME_EXPECT(physics->declareSystems(*schema, declarations).has_value());
        schedule.emplace(*world::Schedule::compile(declarations, *schema));
    }

    world::EntityHandle body(const Body2D& body, const Pose2D& pose, const Velocity2D& velocity = {}) {
        const world::EntityHandle kEntity = *world.create();
        RAWFRAME_EXPECT(world.insert(kEntity, *schema->key<Body2D>(), body).has_value());
        RAWFRAME_EXPECT(world.insert(kEntity, *schema->key<Pose2D>(), pose).has_value());
        RAWFRAME_EXPECT(world.insert(kEntity, *schema->key<Velocity2D>(), velocity).has_value());
        RAWFRAME_EXPECT(world.insert(kEntity, *schema->key<Impulse2D>(), Impulse2D{}).has_value());
        RAWFRAME_EXPECT(world.insert(kEntity, *schema->key<Contact2D>(), Contact2D{}).has_value());
        return kEntity;
    }

    world::EntityHandle character(const Pose2D& pose, float snap = 0) {
        return character(pose, Character2D{.groundNormal = 0.7F, .snap = snap});
    }

    world::EntityHandle character(const Pose2D& pose, const Character2D& controlled) {
        const world::EntityHandle kEntity = body(Body2D{.motion = static_cast<std::uint8_t>(physics::Motion::Kinematic),
                                                        .shape = static_cast<std::uint8_t>(Shape::Capsule),
                                                        .fixedRotation = true,
                                                        .width = 0.3F,
                                                        .height = 0.4F},
                                                 pose);
        RAWFRAME_EXPECT(world.insert(kEntity, *schema->key<Character2D>(), controlled).has_value());
        return kEntity;
    }

    /// A platformer's gameplay for one tick: run at `run` meters a second,
    /// and fall under gravity unless on ground.
    void walk(world::EntityHandle entity, float run) {
        Velocity2D& wanted = velocity(entity);
        const bool kGrounded = character(entity).ground == static_cast<std::uint8_t>(physics::Ground::Grounded);
        wanted = Velocity2D{.x = run, .y = kGrounded ? 0 : wanted.y - (20.0F / 60)};
        this->run(1);
    }

    /// A tiles body naming tilemap `tilemap`, with its map's top-left at
    /// the origin.
    world::EntityHandle tiles(std::uint64_t tilemap, const Body2D& made) {
        const world::EntityHandle kEntity = body(made, {});
        RAWFRAME_EXPECT(world.insert(kEntity, *schema->key<Tiles2D>(), Tiles2D{.tilemap = tilemap}).has_value());
        return kEntity;
    }

    Character2D& character(world::EntityHandle entity) {
        return *world.get(entity, *schema->key<Character2D>());
    }

    void run(int ticks) {
        for (int index = 0; index < ticks; ++index) {
            RAWFRAME_EXPECT(schedule->runTick(world, tick, *world::TickRate::of(60)).has_value());
        }
    }

    Pose2D& pose(world::EntityHandle entity) {
        return *world.get(entity, *schema->key<Pose2D>());
    }
    Velocity2D& velocity(world::EntityHandle entity) {
        return *world.get(entity, *schema->key<Velocity2D>());
    }
    Contact2D& contact(world::EntityHandle entity) {
        return *world.get(entity, *schema->key<Contact2D>());
    }
};

constexpr Body2D kGround{.motion = static_cast<std::uint8_t>(physics::Motion::Static),
                         .shape = static_cast<std::uint8_t>(Shape::Box),
                         .width = 10,
                         .height = 0.5F,
                         .friction = 0.6F};

constexpr Body2D kCrate{.motion = static_cast<std::uint8_t>(physics::Motion::Dynamic),
                        .shape = static_cast<std::uint8_t>(Shape::Box),
                        .width = 0.5F,
                        .height = 0.5F,
                        .density = 1,
                        .friction = 0.6F};

constexpr Body2D kBall{.motion = static_cast<std::uint8_t>(physics::Motion::Dynamic),
                       .shape = static_cast<std::uint8_t>(Shape::Circle),
                       .width = 0.25F,
                       .density = 1,
                       .friction = 0.3F,
                       .restitution = 0.5F};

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
    RAWFRAME_EXPECT(scene.physics->digest() == 0x4ea426009e6edfeaULL);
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
    RAWFRAME_EXPECT(first.physics->digest() == 0x0d50be4a7298ba4eULL);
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
        }
        RAWFRAME_EXPECT(told);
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

RAWFRAME_TEST(ACharacterRunsLandsAndStopsAtAWall) {
    Scene scene;
    const world::EntityHandle kFloor = scene.body(kGround, {.x = 0, .y = 0});
    scene.body(Body2D{.motion = static_cast<std::uint8_t>(physics::Motion::Static),
                      .shape = static_cast<std::uint8_t>(Shape::Box),
                      .width = 0.5F,
                      .height = 2},
               {.x = 3, .y = 2.5});
    // Dropped from a meter up, running right at 4 m/s.
    const world::EntityHandle kRunner = scene.character({.x = 0, .y = 2.2});
    bool landed = false;
    for (int tick = 0; tick < 120; ++tick) {
        scene.walk(kRunner, 4);
        landed = landed || scene.character(kRunner).ground == static_cast<std::uint8_t>(physics::Ground::Grounded);
        // Never into the floor or the wall.
        RAWFRAME_EXPECT(scene.pose(kRunner).y > 1.2 - 0.001 && scene.pose(kRunner).x < 2.2 + 0.001);
    }
    RAWFRAME_EXPECT(landed);
    // Stood on the floor, pressed against the wall, still.
    const Pose2D& kAt = scene.pose(kRunner);
    RAWFRAME_EXPECT(std::abs(kAt.x - 2.2) < 0.02 && std::abs(kAt.y - 1.2) < 0.02);
    const Character2D& kOn = scene.character(kRunner);
    RAWFRAME_EXPECT(kOn.ground == static_cast<std::uint8_t>(physics::Ground::Grounded));
    RAWFRAME_EXPECT(scene.physics->castRay(kAt.x, kAt.y - 0.75, 0, -1, kEveryClass).entity == kFloor);
    RAWFRAME_EXPECT(kOn.groundNormalY > 0.99F);
    RAWFRAME_EXPECT(std::abs(scene.velocity(kRunner).x) < 0.05F && std::abs(scene.velocity(kRunner).y) < 0.05F);
    RAWFRAME_EXPECT(scene.physics->statistics().characterMoves == 120);
}

RAWFRAME_TEST(ACharacterSlidesDownASteepSlopeAndStandsOnAGentleOne) {
    // Two slopes rising to the right, of 60 and of 20 degrees.
    const auto kSlope = [](Scene& scene, double x, float degrees) {
        const float kRadians = degrees * 3.14159265F / 180;
        scene.body(Body2D{.motion = static_cast<std::uint8_t>(physics::Motion::Static),
                          .shape = static_cast<std::uint8_t>(Shape::Box),
                          .width = 5,
                          .height = 0.5F},
                   {.x = x, .y = 0, .c = std::cos(kRadians), .s = std::sin(kRadians)});
    };
    Scene steep;
    kSlope(steep, 0, 60);
    const world::EntityHandle kSlider = steep.character({.x = -0.5, .y = 2.5});
    bool slid = false;
    for (int tick = 0; tick < 60; ++tick) {
        steep.walk(kSlider, 0);
        slid = slid || steep.character(kSlider).ground == static_cast<std::uint8_t>(physics::Ground::Sliding);
        RAWFRAME_EXPECT(steep.character(kSlider).ground != static_cast<std::uint8_t>(physics::Ground::Grounded));
    }
    // Down the slope, which pushes it left and up.
    RAWFRAME_EXPECT(slid && steep.pose(kSlider).x < -1);
    RAWFRAME_EXPECT(steep.character(kSlider).groundNormalX < -0.8F);

    Scene gentle;
    kSlope(gentle, 0, 20);
    const world::EntityHandle kStander = gentle.character({.x = 0, .y = 2});
    for (int tick = 0; tick < 60; ++tick) {
        gentle.walk(kStander, 0);
    }
    const Pose2D kStood = gentle.pose(kStander);
    gentle.walk(kStander, 0);
    RAWFRAME_EXPECT(gentle.character(kStander).ground == static_cast<std::uint8_t>(physics::Ground::Grounded));
    RAWFRAME_EXPECT(std::abs(gentle.pose(kStander).x - kStood.x) < 1e-6);
}

RAWFRAME_TEST(ACharacterRunningDownhillSnapsToTheSlope) {
    // Downhill at 6 m/s, a tenth of a meter a tick, leaves a 20 degree slope
    // a little each tick; a character that snaps stays on it.
    const auto kRun = [](float snap) {
        Scene scene;
        const float kRadians = 20 * 3.14159265F / 180;
        scene.body(Body2D{.motion = static_cast<std::uint8_t>(physics::Motion::Static),
                          .shape = static_cast<std::uint8_t>(Shape::Box),
                          .width = 8,
                          .height = 0.5F},
                   {.c = std::cos(kRadians), .s = std::sin(kRadians)});
        const world::EntityHandle kRunner = scene.character({.x = 4, .y = 3.5}, snap);
        for (int tick = 0; tick < 60; ++tick) {
            scene.walk(kRunner, 0);
        }
        int airborne = 0;
        for (int tick = 0; tick < 40; ++tick) {
            scene.walk(kRunner, -6);
            airborne += scene.character(kRunner).ground == static_cast<std::uint8_t>(physics::Ground::Airborne) ? 1 : 0;
        }
        return airborne;
    };
    RAWFRAME_EXPECT(kRun(0.2F) == 0);
    RAWFRAME_EXPECT(kRun(0) > 5);
}

RAWFRAME_TEST(CharactersPassThroughEachOtherAndBlockNothingOfTheirOwn) {
    Scene scene;
    scene.body(kGround, {.x = 0, .y = 0});
    const world::EntityHandle kLeft = scene.character({.x = -2, .y = 1.2});
    const world::EntityHandle kRight = scene.character({.x = 2, .y = 1.2});
    for (int tick = 0; tick < 90; ++tick) {
        Velocity2D& right = scene.velocity(kRight);
        right = Velocity2D{.x = -3};
        scene.walk(kLeft, 3);
    }
    RAWFRAME_EXPECT(scene.pose(kLeft).x > 2 && scene.pose(kRight).x < -2);
    RAWFRAME_EXPECT(scene.character(kRight).ground == static_cast<std::uint8_t>(physics::Ground::Grounded));
}

RAWFRAME_TEST(ACharacterClimbsAStepButNotAWallOrARamp) {
    // A riser 0.2 high from x = 1, a wall 0.5 high from x = 1: a
    // character climbing 0.3 walks up the one and stops at the other.
    const auto kRun = [](float riser, float stepHeight, float speed = 3) {
        Scene scene;
        scene.body(kGround, {.x = 0, .y = 0, .c = 1});
        scene.body(Body2D{.motion = static_cast<std::uint8_t>(physics::Motion::Static),
                          .shape = static_cast<std::uint8_t>(Shape::Box),
                          .width = 2,
                          .height = riser / 2},
                   {.x = 3, .y = 0.5 + (riser / 2), .c = 1});
        const world::EntityHandle kRunner = scene.character(
            {.x = 0, .y = 1.2, .c = 1}, Character2D{.groundNormal = 0.7F, .snap = 0.1F, .stepHeight = stepHeight});
        for (int tick = 0; static_cast<float>(tick) * speed < 270; ++tick) {
            scene.walk(kRunner, speed);
        }
        return scene.pose(kRunner);
    };
    const Pose2D kClimbed = kRun(0.2F, 0.3F);
    RAWFRAME_EXPECT(kClimbed.x > 3 && std::abs(kClimbed.y - 1.4) < 0.03);
    // As high a riser as it may, however slowly, and none a centimeter higher.
    RAWFRAME_EXPECT(kRun(0.3F, 0.3F, 0.1F).x > 3 && kRun(0.3F, 0.3F, 0.5F).x > 3 && kRun(0.31F, 0.3F).x < 0.72);
    const Pose2D kStopped = kRun(0.2F, 0);
    RAWFRAME_EXPECT(std::abs(kStopped.x - 0.72) < 0.02 && std::abs(kStopped.y - 1.2) < 0.03);
    const Pose2D kWalled = kRun(0.5F, 0.3F);
    RAWFRAME_EXPECT(std::abs(kWalled.x - 0.7) < 0.02 && std::abs(kWalled.y - 1.2) < 0.03);

    // A ramp too steep to stand on is never climbed, a step at a time or by
    // sliding up its face.
    Scene ramp;
    ramp.body(kGround, {.x = 0, .y = 0, .c = 1});
    const float kRadians = 60 * 3.14159265F / 180;
    ramp.body(Body2D{.motion = static_cast<std::uint8_t>(physics::Motion::Static),
                     .shape = static_cast<std::uint8_t>(Shape::Box),
                     .width = 5,
                     .height = 0.5F},
              {.x = 3, .y = 0, .c = std::cos(kRadians), .s = std::sin(kRadians)});
    const world::EntityHandle kRunner =
        ramp.character({.x = 0, .y = 1.2, .c = 1}, Character2D{.groundNormal = 0.7F, .snap = 0.1F, .stepHeight = 0.3F});
    for (int tick = 0; tick < 120; ++tick) {
        ramp.walk(kRunner, 3);
        RAWFRAME_EXPECT(ramp.pose(kRunner).y < 1.2 + 0.35);
    }
    RAWFRAME_EXPECT(ramp.physics->statistics().stepsClimbed < 3);
}

RAWFRAME_TEST(ACharacterRidesAPlatformAndALift) {
    constexpr Body2D kPlatform{.motion = static_cast<std::uint8_t>(physics::Motion::Kinematic),
                               .shape = static_cast<std::uint8_t>(Shape::Box),
                               .width = 1.5F,
                               .height = 0.1F};
    // Sideways: it stays over the same point of the platform.
    Scene scene;
    const world::EntityHandle kSideways = scene.body(kPlatform, {.x = 0, .y = 1, .c = 1}, Velocity2D{.x = 2});
    const world::EntityHandle kRider = scene.character({.x = 0.5, .y = 1.81, .c = 1}, 0.1F);
    for (int tick = 0; tick < 120; ++tick) {
        scene.walk(kRider, 0);
    }
    RAWFRAME_EXPECT(scene.pose(kSideways).x > 3.9);
    RAWFRAME_EXPECT(std::abs((scene.pose(kRider).x - scene.pose(kSideways).x) - 0.5) < 0.01);
    RAWFRAME_EXPECT(scene.character(kRider).ground == static_cast<std::uint8_t>(physics::Ground::Grounded));
    RAWFRAME_EXPECT(std::abs(scene.velocity(kRider).x) < 0.001F);
    RAWFRAME_EXPECT(scene.physics->statistics().charactersCarried > 100);

    // Up and down: it stays on the lift, grounded every tick once on it.
    Scene shaft;
    const world::EntityHandle kLift = shaft.body(kPlatform, {.x = 0, .y = 1, .c = 1}, Velocity2D{.y = 1});
    const world::EntityHandle kPassenger = shaft.character({.x = 0, .y = 1.81, .c = 1}, 0.1F);
    shaft.walk(kPassenger, 0);
    for (int tick = 0; tick < 120; ++tick) {
        if (tick == 60) {
            shaft.velocity(kLift) = Velocity2D{.y = -1};
        }
        shaft.walk(kPassenger, 0);
        RAWFRAME_EXPECT(shaft.character(kPassenger).ground == static_cast<std::uint8_t>(physics::Ground::Grounded));
        RAWFRAME_EXPECT(std::abs((shaft.pose(kPassenger).y - shaft.pose(kLift).y) - 0.8) < 0.03);
    }
}

RAWFRAME_TEST(ACharacterPushesALightCrateButNotAHeavyOne) {
    const auto kRun = [](float density, float mass) {
        Scene scene;
        scene.body(kGround, {.x = 0, .y = 0, .c = 1});
        Body2D crate = kCrate;
        crate.density = density;
        const world::EntityHandle kBox = scene.body(crate, {.x = 2, .y = 1.0, .c = 1});
        const world::EntityHandle kPusher = scene.character(
            {.x = 0, .y = 1.2, .c = 1}, Character2D{.groundNormal = 0.7F, .mass = mass, .pushRatio = 2});
        for (int tick = 0; tick < 120; ++tick) {
            scene.walk(kPusher, 2);
        }
        return std::array<double, 3>{scene.pose(kBox).x,
                                     scene.pose(kPusher).x,
                                     static_cast<double>(scene.physics->statistics().characterPushes)};
    };
    // A crate of 1 kg before a character of 80: pushed along.
    const auto kLight = kRun(1, 80);
    RAWFRAME_EXPECT(kLight[0] > 3 && kLight[1] > 2 && kLight[2] > 0);
    // Of 1,000 kg, past twice the character's weight: a wall.
    const auto kHeavy = kRun(1000, 80);
    RAWFRAME_EXPECT(std::abs(kHeavy[0] - 2) < 0.01 && std::abs(kHeavy[1] - 1.2) < 0.02 && kHeavy[2] == 0);
    // A character of no weight pushes nothing.
    const auto kWeightless = kRun(1, 0);
    RAWFRAME_EXPECT(std::abs(kWeightless[0] - 2) < 0.01 && kWeightless[2] == 0);
}

RAWFRAME_TEST(ACharacterCrouchesUnderALedgeAndStandsWhereThereIsRoom) {
    // A ledge from x = 1 to x = 3 whose underside is 1.1 above the ground:
    // a character 1.4 tall crouched to 0.8 walks under it, and stands only
    // once out from under it.
    Scene scene;
    scene.body(kGround, {.x = 0, .y = 0, .c = 1});
    scene.body(Body2D{.motion = static_cast<std::uint8_t>(physics::Motion::Static),
                      .shape = static_cast<std::uint8_t>(Shape::Box),
                      .width = 1,
                      .height = 0.25F},
               {.x = 2, .y = 1.85, .c = 1});
    const world::EntityHandle kRunner =
        scene.character({.x = -1, .y = 1.2, .c = 1}, Character2D{.groundNormal = 0.7F, .snap = 0.1F, .stance = 0.1F});
    scene.walk(kRunner, 0);
    RAWFRAME_EXPECT(scene.character(kRunner).stanceHeight == 0.1F);
    // Its feet stay where they were.
    RAWFRAME_EXPECT(std::abs(scene.pose(kRunner).y - 0.9) < 0.02);
    for (int tick = 0; tick < 60; ++tick) {
        scene.walk(kRunner, 3);
    }
    RAWFRAME_EXPECT(scene.pose(kRunner).x > 1.5 && scene.pose(kRunner).x < 2.5);
    scene.character(kRunner).stance = 0;
    scene.walk(kRunner, 0);
    RAWFRAME_EXPECT(scene.character(kRunner).stanceHeight == 0.1F);
    RAWFRAME_EXPECT(scene.physics->statistics().stancesWaiting > 0);
    for (int tick = 0; tick < 60; ++tick) {
        scene.walk(kRunner, 3);
    }
    RAWFRAME_EXPECT(scene.pose(kRunner).x > 3.4 && scene.character(kRunner).stanceHeight == 0.4F);
    RAWFRAME_EXPECT(std::abs(scene.pose(kRunner).y - 1.2) < 0.02);
}

RAWFRAME_TEST(StepsPlatformsPushesAndStancesMoveByTheSameBitsEverywhere) {
    // Stairs, a platform going to and fro, a crate, and a crouch on the
    // way: what a browser predicts must be what a native server steps.
    Scene scene;
    scene.body(kGround, {.x = 0, .y = 0, .c = 1});
    for (int stair = 0; stair < 3; ++stair) {
        const float kHigh = 0.15F * static_cast<float>(stair + 1);
        scene.body(Body2D{.motion = static_cast<std::uint8_t>(physics::Motion::Static),
                          .shape = static_cast<std::uint8_t>(Shape::Box),
                          .width = 0.2F,
                          .height = kHigh / 2},
                   {.x = 1.2 + (0.4 * stair), .y = 0.5 + (kHigh / 2), .c = 1});
    }
    const world::EntityHandle kPlatform =
        scene.body(Body2D{.motion = static_cast<std::uint8_t>(physics::Motion::Kinematic),
                          .shape = static_cast<std::uint8_t>(Shape::Box),
                          .width = 1,
                          .height = 0.1F},
                   {.x = -4, .y = 2.6, .c = 1},
                   Velocity2D{.x = 1});
    scene.body(kCrate, {.x = -2, .y = 1.0, .c = 1});
    const world::EntityHandle kClimber = scene.character(
        {.x = 0, .y = 1.2, .c = 1},
        Character2D{.groundNormal = 0.7F, .snap = 0.2F, .stepHeight = 0.2F, .mass = 80, .pushRatio = 2});
    const world::EntityHandle kRider =
        scene.character({.x = -4, .y = 3.41, .c = 1}, Character2D{.groundNormal = 0.7F, .snap = 0.1F});
    const world::EntityHandle kPusher =
        scene.character({.x = -3, .y = 1.2, .c = 1}, Character2D{.groundNormal = 0.7F, .mass = 80, .pushRatio = 2});
    std::uint64_t digest = 0xcbf29ce484222325ULL;
    const auto kMix = [&digest](const void* bytes, std::size_t size) {
        for (std::size_t at = 0; at < size; ++at) {
            digest = (digest ^ static_cast<const unsigned char*>(bytes)[at]) * 0x100000001b3ULL;
        }
    };
    for (int tick = 0; tick < 240; ++tick) {
        if (tick % 60 == 0) {
            scene.velocity(kPlatform) = Velocity2D{.x = (tick / 60) % 2 == 0 ? 1.0F : -1.0F};
        }
        scene.character(kClimber).stance = tick >= 120 && tick < 180 ? 0.2F : 0;
        for (const auto& [kWho, kRun] :
             {std::pair{kClimber, 2.0F}, std::pair{kPusher, 1.5F}, std::pair{kRider, 0.0F}}) {
            Velocity2D& wanted = scene.velocity(kWho);
            const bool kGrounded = scene.character(kWho).ground == static_cast<std::uint8_t>(physics::Ground::Grounded);
            wanted = Velocity2D{.x = kRun, .y = kGrounded ? 0 : wanted.y - (20.0F / 60)};
        }
        scene.run(1);
        for (const world::EntityHandle kWho : {kClimber, kRider, kPusher}) {
            kMix(&scene.pose(kWho), sizeof(Pose2D));
            kMix(&scene.character(kWho).stanceHeight, sizeof(float));
        }
    }
    const Physics2DStatistics& kCounted = scene.physics->statistics();
    RAWFRAME_EXPECT(kCounted.stepsClimbed > 0 && kCounted.characterPushes > 0 && kCounted.charactersCarried > 0);
    // The same bits on every compiler and target the check builds, x86-64
    // and wasm32 alike: a moved digest says why in its commit.
    std::printf("character digest %016llx\n", static_cast<unsigned long long>(digest));
    RAWFRAME_EXPECT(digest == 0x497f548a5249b35fULL);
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

RAWFRAME_TEST(ACircleSweptAndACircleOverlappedFindTheirBodies) {
    constexpr std::uint64_t kMarked = 0x61;
    Scene scene({.gravityY = 0, .collision = {.classes = {{kMarked, "marked"}}}});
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
    Scene scene;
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
    for (const Joint2D& kRefused : {bothLinear, wheel, lockedMotor, noMode, Joint2D{.a = kPost, .b = kPost}}) {
        static_cast<void>(joint(scene, kRefused));
    }
    scene.run(1);
    RAWFRAME_EXPECT(scene.physics->statistics().jointsRefused == 5 && scene.physics->statistics().jointsMade == 0);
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
