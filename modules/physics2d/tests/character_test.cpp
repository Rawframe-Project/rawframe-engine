#include "fixture.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

using namespace rawframe;
using namespace rawframe::physics;
using namespace rawframe::physics2d;
using namespace rawframe::physics2d_fixture;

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
        // The slope pushes it left and up.
        slid = slid || (steep.character(kSlider).ground == static_cast<std::uint8_t>(physics::Ground::Sliding) &&
                        steep.character(kSlider).groundNormalX < -0.8F);
        RAWFRAME_EXPECT(steep.character(kSlider).ground != static_cast<std::uint8_t>(physics::Ground::Grounded));
    }
    // Down the slope, and off its end.
    RAWFRAME_EXPECT(slid && steep.pose(kSlider).x < -1);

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

    // Up and down: it stays on the lift, grounded every tick once on it,
    // even where the lift goes further in a tick than both are high.
    for (const float kSpeed : {1.0F, 120.0F}) {
        Scene shaft;
        const world::EntityHandle kLift = shaft.body(kPlatform, {.x = 0, .y = 1, .c = 1}, Velocity2D{.y = kSpeed});
        const world::EntityHandle kPassenger = shaft.character({.x = 0, .y = 1.81, .c = 1}, 0.1F);
        shaft.walk(kPassenger, 0);
        for (int tick = 0; tick < 120; ++tick) {
            if (tick == 60) {
                shaft.velocity(kLift) = Velocity2D{.y = -kSpeed};
            }
            shaft.walk(kPassenger, 0);
            RAWFRAME_EXPECT(shaft.character(kPassenger).ground == static_cast<std::uint8_t>(physics::Ground::Grounded));
            RAWFRAME_EXPECT(std::abs((shaft.pose(kPassenger).y - shaft.pose(kLift).y) - 0.8) < 0.03);
        }
    }
}

RAWFRAME_TEST(ACharacterInTheAirKeepsTheSpeedOfTheGroundItLeft) {
    // In a coach at 30 m/s, whose end walls would meet it within a few ticks.
    const auto kJumpIn = [](physics::Keeps keeps, bool stops) {
        Scene scene;
        const auto kPart = [&](float width, float height, double x, double y) {
            return scene.body(Body2D{.motion = static_cast<std::uint8_t>(Motion::Kinematic),
                                     .shape = static_cast<std::uint8_t>(Shape::Box),
                                     .width = width,
                                     .height = height},
                              {.x = x, .y = y},
                              Velocity2D{.x = 30});
        };
        const std::array<world::EntityHandle, 3> kCoach = {
            kPart(2, 0.1F, 0, 1), kPart(0.1F, 1.5F, -2, 2.5), kPart(0.1F, 1.5F, 2, 2.5)};
        const world::EntityHandle kRider = scene.character(
            {.y = 1.81}, Character2D{.groundNormal = 0.7F, .snap = 0.1F, .keeps = static_cast<std::uint8_t>(keeps)});
        for (int tick = 0; tick < 10; ++tick) {
            scene.walk(kRider, 0);
        }
        RAWFRAME_EXPECT(scene.character(kRider).groundSpeedX == 30);
        scene.velocity(kRider).y = 4;
        scene.run(1);
        RAWFRAME_EXPECT(scene.character(kRider).ground == static_cast<std::uint8_t>(physics::Ground::Airborne));
        // A client has no coach, only what the server says of the rider, and
        // goes on from there as the server does, to the bit.
        Scene client;
        const world::EntityHandle kShown = client.character(scene.pose(kRider), scene.character(kRider));
        client.velocity(kShown) = scene.velocity(kRider);
        for (int tick = 0; !stops && keeps == physics::Keeps::All && tick < 15; ++tick) {
            scene.walk(kRider, 0);
            client.walk(kShown, 0);
            RAWFRAME_EXPECT(std::memcmp(&client.pose(kShown), &scene.pose(kRider), sizeof(Pose2D)) == 0);
        }
        for (int tick = 0; stops && tick < 5; ++tick) {
            for (const world::EntityHandle kEach : kCoach) {
                scene.velocity(kEach) = Velocity2D{};
            }
            scene.walk(kRider, 0);
        }
        for (int tick = 0; !stops && tick < 45; ++tick) {
            scene.walk(kRider, 0);
        }
        return std::pair{scene.pose(kRider).x - scene.pose(kCoach[0]).x, scene.character(kRider).groundSpeedX};
    };
    // It lands where it jumped, and its own velocity never had the coach's.
    const auto [kLands, kGoes] = kJumpIn(physics::Keeps::All, false);
    RAWFRAME_EXPECT(std::abs(kLands) < 0.02 && kGoes == 30);
    // Keeping nothing, the coach's end catches up with it.
    RAWFRAME_EXPECT(kJumpIn(physics::Keeps::Nothing, false).first < -1);
    // Where the coach stops at once, it flies on into the end and stays there.
    const auto [kThrown, kLeft] = kJumpIn(physics::Keeps::All, true);
    RAWFRAME_EXPECT(kThrown > 1.5 && kThrown < 1.61 && std::abs(kLeft) < 0.01F);
}

RAWFRAME_TEST(ACharacterWithNoRoomIsToldWhatPressesIt) {
    // A lift comes down on it at half a meter a second, onto a floor 0.2 thick.
    Scene scene;
    const auto kSlab = [&](Motion motion, double y, float down) {
        return scene.body(Body2D{.motion = static_cast<std::uint8_t>(motion),
                                 .shape = static_cast<std::uint8_t>(Shape::Box),
                                 .width = 2,
                                 .height = 0.1F},
                          {.y = y},
                          Velocity2D{.y = -down});
    };
    kSlab(Motion::Static, -0.1, 0);
    const world::EntityHandle kLift = kSlab(Motion::Kinematic, 1.8, 0.5F);
    const world::EntityHandle kUnder = scene.character({.y = 0.71}, 0.1F);
    const auto kKey = *scene.schema->key<Pressed2D>();
    RAWFRAME_EXPECT(scene.world.insert(kUnder, kKey, Pressed2D{}).has_value());
    // The lift's underside is 0.3 above its head, 0.2 m further down it is not.
    for (int tick = 0; tick < 24; ++tick) {
        scene.walk(kUnder, 0);
    }
    RAWFRAME_EXPECT(scene.world.get(kUnder, kKey)->depth == 0 && scene.world.get(kUnder, kKey)->by.isNull());
    for (int tick = 0; tick < 60; ++tick) {
        scene.walk(kUnder, 0);
    }
    RAWFRAME_EXPECT(scene.world.get(kUnder, kKey)->depth > 0.1F && scene.world.get(kUnder, kKey)->by == kLift);
    RAWFRAME_EXPECT(scene.pose(kUnder).y > 0);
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

RAWFRAME_TEST(ACharacterOfAnySizeStandsUpAgain) {
    // On an open floor, by the radius and the half length of its segment.
    for (const float kRadius : {0.15F, 0.35F, 0.6F, 0.8F, 1.0F, 1.5F, 2.0F, 3.0F}) {
        for (const float kRatio : {0.5F, 1.5F}) {
            Scene scene;
            scene.body(kGround, {});
            const float kHalf = kRadius * kRatio;
            const world::EntityHandle kWho = scene.character({.y = 0.5 + kRadius + kHalf});
            Body2D& made = *scene.world.get(kWho, *scene.schema->key<Body2D>());
            made.width = kRadius;
            made.height = kHalf;
            scene.character(kWho).stance = kHalf / 2;
            for (int tick = 0; tick < 30; ++tick) {
                scene.walk(kWho, 0);
            }
            RAWFRAME_EXPECT(scene.character(kWho).stanceHeight == kHalf / 2);
            scene.character(kWho).stance = 0;
            scene.walk(kWho, 0);
            RAWFRAME_EXPECT(scene.character(kWho).stanceHeight == kHalf);
        }
    }
}

RAWFRAME_TEST(ACharacterPressedByAWallDoesNotFallThroughTheFloor) {
    // A thin floor, and a wall that moves into the character as it falls:
    // from twenty heights, since only some of them meet the floor in a tick
    // that begins inside the wall.
    for (int start = 0; start < 20; ++start) {
        Scene scene;
        scene.body(Body2D{.motion = static_cast<std::uint8_t>(physics::Motion::Static),
                          .shape = static_cast<std::uint8_t>(Shape::Box),
                          .width = 20,
                          .height = 0.05F},
                   {.y = 0, .c = 1});
        scene.body(Body2D{.motion = static_cast<std::uint8_t>(physics::Motion::Kinematic),
                          .shape = static_cast<std::uint8_t>(Shape::Box),
                          .width = 0.5F,
                          .height = 20},
                   {.x = -0.8, .y = 20.1, .c = 1},
                   Velocity2D{.x = 3});
        const world::EntityHandle kPressed = scene.character({.y = 5 + (start * 0.05), .c = 1});
        for (int tick = 0; tick < 30; ++tick) {
            scene.velocity(kPressed) = Velocity2D{.y = -30};
            scene.run(1);
        }
        RAWFRAME_EXPECT(scene.pose(kPressed).y > 0.7);
    }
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
    RAWFRAME_EXPECT(digest == 0x6fa21665477e1794ULL);
}
