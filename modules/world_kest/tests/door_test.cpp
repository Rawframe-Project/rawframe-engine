// Hostile calls into the engine's doors (the rules' fuzzing duty for
// Kest-facing doors): a program passes each physics query NaN, the
// infinities, the largest and smallest numbers, negative sizes, classes and
// indices past any there are, and moments far from any kept, argument by
// argument and all at once; and makes, marks, and destroys entities twice
// over. Every call answers, the World keeps stepping, and the sanitizers
// of the full check find nothing. A server's systems log through the
// host's diagnostics. A predictor with 3D physics lends a client its
// level's static bodies while it lives.

#include "../src/analyses.h"
#include "../src/game_plans.h"
#include "../src/navigation.h"
#include "../src/predictor.h"
#include "game_harness.h"
#include "rawframe/diagnostics/router.h"
#include "rawframe/diagnostics/sink.h"
#include "rawframe/physics/motion.h"
#include "rawframe/physics2d/components.h"
#include "rawframe/physics2d/registrar.h"
#include "rawframe/physics3d/components.h"
#include "rawframe/physics3d/registrar.h"
#include "rawframe/test/executors.h"
#include "rawframe/test/test.h"
#include "rawframe/tilemap/tilemap.h"
#include "rawframe/world/persistent.h"
#include "rawframe/world/query.h"
#include "rawframe/world_kest/game_files.h"
#include "rawframe/world_kest/layouts.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace rawframe;
using namespace rawframe::game_test;

namespace {

const std::array<composition::RegistrarEntry, 5> kWithPhysics = {
    kRegistrars[0],
    kRegistrars[1],
    composition::RegistrarEntry{"physics2d", &physics2d::registerParticipants, physics2d::kScopes},
    composition::RegistrarEntry{"physics3d", &physics3d::registerParticipants, physics3d::kScopes},
    composition::RegistrarEntry{"test", &registerWatcher, world_runtime::kScopes}};

/// Plays the test game `name`, held as a web client holds its files, for
/// `ticks` ticks at 60 Hz, its records through `emitter`, and hands its World
/// to `check` before it stops.
template <typename Check>
void play(std::string_view name, std::uint64_t ticks, const Check& check, diagnostics::Emitter emitter = {}) {
    std::vector<composition::Problem> problems;
    auto plan = composition::compose(
        composition::CompositionRequest{.registrars = kWithPhysics,
                                        .shutdownBudget = execution::MonotonicDuration::fromSeconds(1)},
        problems);
    const std::string kText = "kest.game = game/" + std::string{name} + "\n" + "world.tick_rate = 60\n" +
                              "world.maximum_ticks_per_iteration = 1\n";
    const auto kConfiguration = composition::Configuration::parse(kText);
    execution::ManualClock clock;
    execution::CancellationScope root{clock};
    composition::Composition composition{*plan,
                                         composition::HostServices{.clock = &clock,
                                                                   .scope = &root,
                                                                   .cpu = &test::cpuExecutor(),
                                                                   .blockingIo = &test::blockingIoExecutor(),
                                                                   .emitter = emitter,
                                                                   .configuration = &*kConfiguration,
                                                                   .files = &heldGames()}};
    auto started = composition.start();
    if (!started.has_value()) {
        std::fprintf(stderr, "%s\n", std::string{started.error().description()}.c_str());
        for (const auto& field : started.error().context()) {
            std::fprintf(stderr, "  %s: %s\n", std::string{field.key}.c_str(), std::string{field.value}.c_str());
        }
    }
    RAWFRAME_EXPECT(started.has_value());
    if (!started.has_value()) {
        return;
    }
    for (std::uint64_t tick = 0; tick < ticks; ++tick) {
        clock.advance(execution::MonotonicDuration{16'666'667});
        composition.runHostPhase(composition::HostPhase::RunWorlds,
                                 composition::HostFrame{.iteration = tick, .now = clock.now()});
    }
    check(*simulation->world());
    composition.stop();
    simulation = nullptr;
}

constexpr auto kPokes = schema::ComponentTypeId::fromText("13fbb802-8fea-4b06-a6c7-01d749ff4b0e");

/// The calls the system that writes `component`, the poke unless told, made on
/// its last run that ended.
std::uint32_t callsMade(world::World& world, schema::ComponentTypeId component = kPokes) {
    const auto kPoke = world.registry().find(component);
    const std::array<world::ColumnTerm, 1> kTerms = {world::ColumnTerm{*kPoke, world::Access::Read}};
    auto query = world::ColumnQuery::resolve(kTerms, world.registry());
    std::uint32_t calls = 0;
    query->forEachChunk(world, [&calls](const world::ColumnChunk& chunk) {
        if (!chunk.entities.empty()) {
            std::memcpy(&calls, chunk.columns[0], sizeof calls);
        }
    });
    return calls;
}

} // namespace

RAWFRAME_TEST(TheTypesOfAGameAreCountedBeforeTheyAreLaidOut) {
    const auto kFiles =
        world_kest::GameFiles::fromHeld("g.game",
                                        {{"g.game",
                                          "program g.kest\n"
                                          "component 0d3f8a3e-7c55-4b8e-9d0e-000000000001 g.first Walker\n"
                                          "component 0d3f8a3e-7c55-4b8e-9d0e-000000000002 g.second Walker\n"},
                                         {"g.kest",
                                          "module g\n\nenum Gait {\n    Standing\n    Walking\n    Running\n}\n\n"
                                          "struct Walker {\n    x: f32\n    gait: Gait\n}\n\n"
                                          "fn go(count: i32, all: [Walker]) {\n    all[0].x = f32(count)\n}\n"}});
    RAWFRAME_EXPECT(kFiles.has_value());
    const auto kCompiled = kFiles->compile("g.kest", {});
    RAWFRAME_EXPECT(kCompiled.has_value());
    // Two fields and three cases for each of the two components.
    const auto kBounded = [&](std::size_t most) {
        return world_kest::boundedTypes(kFiles->description(), **kCompiled, most).has_value();
    };
    RAWFRAME_EXPECT(kBounded(10) && !kBounded(9) && !kBounded(5) && !kBounded(0));

    // A spawn's values are counted whole, and for each of its entities.
    const world_kest::GameDescription& kGame = kFiles->description();
    std::vector<kest::TypeLayout> layouts(kGame.components.size());
    layouts[0].size = 1000;
    const world_kest::GameScenes kScenes{kGame, layouts};
    const std::vector<world_kest::GameSpawn> kSpawns{
        {.count = 3, .components = {{.component = "g.first", .fields = {}}}}};
    constexpr std::uint64_t kAll = 3 * (1000 + sizeof(world_kest::SpawnValues::value_type) + 16);
    scene::ResolvedScenes enough{kAll};
    RAWFRAME_EXPECT(kScenes.takeValues(kSpawns, enough).has_value());
    scene::ResolvedScenes less{kAll - 1};
    const auto kRefused = kScenes.takeValues(kSpawns, less);
    RAWFRAME_EXPECT(!kRefused.has_value() && kRefused.error().context()[0].value == std::to_string(kAll));
}

RAWFRAME_TEST(EveryThreeDimensionalQueryAnswersHostileValues) {
    play("hostile3d.game", 30, [](world::World& world) {
        // Ten kinds of value, in each of seven arguments and in all at once,
        // through ten doors, and those that tell where a body was and what went
        // into it.
        RAWFRAME_EXPECT(callsMade(world) == 10 * 8 * 14);
        // One that asks without end pays for what it is told of, and is stopped.
        RAWFRAME_EXPECT(callsMade(world, schema::ComponentTypeId::fromText("5d1c0f6e-0c5b-4c0f-9d5e-6a2f1b7e8c31")) ==
                        0);
        auto bodies =
            *world::Query<world::Read<physics3d::Body3D>, world::Read<physics3d::Pose3D>>::resolve(world.registry());
        bodies.forEach(world, [](world::EntityHandle, const physics3d::Body3D& body, const physics3d::Pose3D& pose) {
            RAWFRAME_EXPECT(body.motion != 2 || pose.y < 3);
        });
    });
}

RAWFRAME_TEST(EveryTwoDimensionalQueryAnswersHostileValues) {
    play("hostile2d.game", 30, [](world::World& world) {
        RAWFRAME_EXPECT(callsMade(world) == 10 * 6 * 14);
        auto bodies =
            *world::Query<world::Read<physics2d::Body2D>, world::Read<physics2d::Pose2D>>::resolve(world.registry());
        bodies.forEach(world, [](world::EntityHandle, const physics2d::Body2D& body, const physics2d::Pose2D& pose) {
            RAWFRAME_EXPECT(body.motion != 2 || pose.y < 3);
        });
    });
}

RAWFRAME_TEST(AnAnalysisIsReadInSecondsFromItsSoundsStart) {
    // Two seconds at 48 kHz, a beat every half second, two onsets, and a
    // curve loudest in its fifth tenth of a second.
    auto made = std::make_shared<sound_analysis::SoundAnalysis>(
        sound_analysis::SoundAnalysis{.rate = 48'000,
                                      .frames = 96'000,
                                      .tempo = 120,
                                      .tempoConfidence = 0.9F,
                                      .loudness = -14,
                                      .beats = {0, 24'000, 48'000, 72'000},
                                      .onsets = {{.frame = 12'000, .strength = 2.5F}, {.frame = 60'000, .strength = 4}},
                                      .curve = std::vector<float>(20, -20.0F)});
    made->curve[4] = -9;
    const std::array<world_kest::GameAnalysisResource, 2> kRead = {
        world_kest::GameAnalysisResource{.id = 0xd1, .path = "song.ogg", .analysis = made},
        world_kest::GameAnalysisResource{.id = 0xd2, .path = "unread.ogg"}};
    const world_kest::GameAnalyses kAnalyses{kRead};
    RAWFRAME_EXPECT(kAnalyses.tempo(0xd1) == 120 && kAnalyses.confidence(0xd1) == 0.9F && kAnalyses.length(0xd1) == 2 &&
                    kAnalyses.beats(0xd1) == 4 && kAnalyses.beat(0xd1, 1) == 0.5 && kAnalyses.beat(0xd1, 4) == -1);
    // The first beat at a time or after it, past the last, and before the
    // sound's start; a time not a number finds none.
    RAWFRAME_EXPECT(kAnalyses.beatAfter(0xd1, 0.5) == 1 && kAnalyses.beatAfter(0xd1, 0.51) == 2 &&
                    kAnalyses.beatAfter(0xd1, 1.6) == 4 && kAnalyses.beatAfter(0xd1, -3) == 0 &&
                    kAnalyses.beatAfter(0xd1, std::nan("")) == 4);
    RAWFRAME_EXPECT(kAnalyses.onsets(0xd1) == 2 && kAnalyses.onset(0xd1, 0) == 0.25 && kAnalyses.onset(0xd1, 2) == -1 &&
                    kAnalyses.onsetAfter(0xd1, 0.3) == 1 && kAnalyses.strength(0xd1, 1) == 4 &&
                    kAnalyses.strength(0xd1, 2) == 0);
    RAWFRAME_EXPECT(kAnalyses.loudness(0xd1, 0.45) == -9 && kAnalyses.loudness(0xd1, 0.05) == -20 &&
                    kAnalyses.loudness(0xd1, 5) == sound_analysis::kSilentLoudness &&
                    kAnalyses.loudness(0xd1, -1) == sound_analysis::kSilentLoudness);
    // One not read, and one not named: a silent sound with no beats.
    for (const std::uint64_t kNone : {std::uint64_t{0xd2}, std::uint64_t{0xd3}}) {
        RAWFRAME_EXPECT(kAnalyses.tempo(kNone) == 0 && kAnalyses.confidence(kNone) == 0 &&
                        kAnalyses.length(kNone) == 0 && kAnalyses.beats(kNone) == 0 && kAnalyses.beat(kNone, 0) == -1 &&
                        kAnalyses.beatAfter(kNone, 1) == 0 && kAnalyses.onsets(kNone) == 0 &&
                        kAnalyses.strength(kNone, 0) == 0 &&
                        kAnalyses.loudness(kNone, 1) == sound_analysis::kSilentLoudness);
    }
}

RAWFRAME_TEST(AWalkerAsksItsWayAcrossATilemapsCells) {
    // A wall down the middle column, with a gap in the bottom row, each cell
    // a meter; tile 2 costs nine a meter.
    constexpr std::string_view kMap = "tilemap 1\ntileset 0000000000000001 4 1\ncell 1\nsolid 1\ncost 9 2\n"
                                      "grid 5 4\ntiles\n. . 1 . .\n. . 1 . .\n. . 1 . .\n. . . . .\n";
    auto parsed = tilemap::parseTilemap(kMap);
    RAWFRAME_EXPECT(parsed.has_value());
    if (!parsed.has_value()) {
        return;
    }
    world_kest::GameGrids grids{{world_kest::GameTilemapResource{
        .id = 0xc1, .path = "walled.tilemap", .map = std::make_shared<const tilemap::Tilemap>(std::move(*parsed))}}};
    // On eight, down the wall's left to its gap: the next turn is the middle
    // of a cell left of the wall and below the start, the way longer than
    // straight across.
    const world_kest::GridStep kEight = grids.step(0xc1, 0.5, -0.5, 4.5, -0.5, true);
    RAWFRAME_EXPECT(kEight.found && kEight.remaining > 4 && kEight.x < 2 && kEight.y < -0.5 &&
                    std::fmod(kEight.x, 1.0) == 0.5);
    // On four: ten meters, round the wall by its gap, the next turn the
    // middle of a cell on the wall's left (which of the ways of ten it takes
    // is Maul Nav's).
    const world_kest::GridStep kFour = grids.step(0xc1, 0.5, -0.5, 4.5, -0.5, false);
    RAWFRAME_EXPECT(kFour.found && kFour.remaining == 10 && kFour.x < 2 && std::fmod(kFour.x, 1.0) == 0.5 &&
                    std::fmod(-kFour.y, 1.0) == 0.5);
    // Beside the end, the end itself.
    const world_kest::GridStep kLast = grids.step(0xc1, 3.5, -0.5, 4.25, -0.75, true);
    RAWFRAME_EXPECT(kLast.found && kLast.x == 4.25 && kLast.y == -0.75);
    // From inside the wall, off the map, and on a tilemap the game lacks: the
    // point itself, not found.
    for (const world_kest::GridStep& kNone : {grids.step(0xc1, 2.5, -0.5, 4.5, -0.5, true),
                                              grids.step(0xc1, -1, 0.5, 4.5, -0.5, true),
                                              grids.step(0xc2, 0.5, -0.5, 4.5, -0.5, true)}) {
        RAWFRAME_EXPECT(!kNone.found && kNone.remaining == 0);
    }
    RAWFRAME_EXPECT(grids.step(0xc1, 2.5, -0.5, 4.5, -0.5, true).x == 2.5);
}

RAWFRAME_TEST(WalkersFollowOneFlowFieldAcrossATilemapsCells) {
    // The walled map of the test before.
    constexpr std::string_view kMap = "tilemap 1\ntileset 0000000000000001 4 1\ncell 1\nsolid 1\ncost 9 2\n"
                                      "grid 5 4\ntiles\n. . 1 . .\n. . 1 . .\n. . 1 . .\n. . . . .\n";
    auto parsed = tilemap::parseTilemap(kMap);
    // A map one row past what a flow field is built for.
    std::string wide = "tilemap 1\ntileset 0000000000000001 4 1\ncell 1\ngrid 256 257\ntiles\n";
    for (int row = 0; row < 257; ++row) {
        for (int column = 0; column < 256; ++column) {
            wide += column == 0 ? "." : " .";
        }
        wide += "\n";
    }
    auto wideParsed = tilemap::parseTilemap(wide);
    RAWFRAME_EXPECT(parsed.has_value() && wideParsed.has_value());
    if (!parsed.has_value() || !wideParsed.has_value()) {
        return;
    }
    world_kest::GameGrids grids{
        {world_kest::GameTilemapResource{
             .id = 0xc1, .path = "walled.tilemap", .map = std::make_shared<const tilemap::Tilemap>(std::move(*parsed))},
         world_kest::GameTilemapResource{.id = 0xc3,
                                         .path = "wide.tilemap",
                                         .map = std::make_shared<const tilemap::Tilemap>(std::move(*wideParsed))}}};
    // On four, ten meters round the wall, one cell a step to the goal's
    // cell, then the goal itself within it.
    double x = 0.5;
    double y = -0.5;
    const world_kest::GridStep kFirst = grids.flowStep(0xc1, x, y, 4.25, -0.75, false);
    RAWFRAME_EXPECT(kFirst.found && kFirst.remaining == 10);
    std::size_t steps = 0;
    for (; steps < 20; ++steps) {
        const world_kest::GridStep kStep = grids.flowStep(0xc1, x, y, 4.25, -0.75, false);
        if (!kStep.found) {
            break;
        }
        RAWFRAME_EXPECT(std::abs(kStep.x - x) + std::abs(kStep.y - y) <= 1.0);
        x = kStep.x;
        y = kStep.y;
        if (x == 4.25 && y == -0.75) {
            ++steps;
            break;
        }
    }
    RAWFRAME_EXPECT(steps == 11 && x == 4.25 && y == -0.75);
    RAWFRAME_EXPECT(grids.flowBuilds() == 1);
    // A tick answers its first four goals and builds no field for a fifth,
    // however often it is asked; those it had are answered still.
    const auto kToward = [&grids](double goalX) {
        return grids.flowStep(0xc1, 0.5, -3.5, goalX, -0.5, true).found;
    };
    RAWFRAME_EXPECT(kToward(0.5) && kToward(1.5) && kToward(3.5));
    for (int asking = 0; asking < 10; ++asking) {
        RAWFRAME_EXPECT(!kToward(4.5) && kToward(0.5));
    }
    RAWFRAME_EXPECT(grids.flowBuilds() == 4 && grids.flowsSpent() == 10);
    // The next tick's first goal is answered, its field in the place of the
    // least lately asked; asked again, that one is built again and answers
    // the same.
    grids.beginTick();
    RAWFRAME_EXPECT(kToward(4.5) && grids.flowBuilds() == 5);
    const world_kest::GridStep kAgain = grids.flowStep(0xc1, 0.5, -0.5, 4.25, -0.75, false);
    RAWFRAME_EXPECT(kAgain.found && kAgain.x == kFirst.x && kAgain.y == kFirst.y &&
                    kAgain.remaining == kFirst.remaining);
    // From inside the wall, off the map, on a tilemap the game lacks, and on
    // one too large for a field (where gridNext still answers): not found.
    for (const world_kest::GridStep& kNone : {grids.flowStep(0xc1, 2.5, -0.5, 4.5, -0.5, true),
                                              grids.flowStep(0xc1, -1, 0.5, 4.5, -0.5, true),
                                              grids.flowStep(0xc2, 0.5, -0.5, 4.5, -0.5, true),
                                              grids.flowStep(0xc3, 0.5, -0.5, 10.5, -0.5, true)}) {
        RAWFRAME_EXPECT(!kNone.found && kNone.remaining == 0);
    }
    RAWFRAME_EXPECT(grids.step(0xc3, 0.5, -0.5, 10.5, -0.5, true).found);
}

RAWFRAME_TEST(AWalkerAsksItsWayAcrossTheWaypoints) {
    // roads.kest's Ask, as the program lays it out.
    struct Ask {
        std::uint32_t nextId = 0;
        double nextX = 0;
        float remaining = 0;
        bool found = false;
        bool unknownFound = false;
        std::uint32_t unknownId = 0;
    };
    // A sink keeping the refusals told.
    class Refusals final : public diagnostics::Sink {
    public:
        void accept(const diagnostics::Record& record) noexcept override {
            if (record.identity.code == "navigation_road_refused") {
                ++told;
            }
        }
        std::size_t told = 0;
    };
    Refusals refusals;
    const std::array<diagnostics::Sink*, 1> kSinks = {&refusals};
    diagnostics::Router router{diagnostics::RouterSettings{}, kSinks};
    play(
        "roads.game",
        3,
        [](world::World& world) {
            const auto kAsk =
                world.registry().find(schema::ComponentTypeId::fromText("6f2d8a41-9c7e-4b15-a3d0-58e1b2c7f904"));
            RAWFRAME_EXPECT(kAsk.has_value());
            if (!kAsk.has_value()) {
                return;
            }
            const std::array<world::ColumnTerm, 1> kTerms = {world::ColumnTerm{*kAsk, world::Access::Read}};
            auto query = world::ColumnQuery::resolve(kTerms, world.registry());
            Ask asked;
            query->forEachChunk(world, [&asked](const world::ColumnChunk& chunk) {
                if (!chunk.entities.empty()) {
                    std::memcpy(&asked, chunk.columns[0], sizeof asked);
                }
            });
            // By the cheap road round the east: waypoint 2 next, twenty meters.
            RAWFRAME_EXPECT(asked.found && asked.nextId == 2 && asked.nextX == 10 && asked.remaining == 20);
            // To a waypoint no one placed: the start, not found.
            RAWFRAME_EXPECT(!asked.unknownFound && asked.unknownId == 1);
        },
        router.emitter());
    // The road too dear to take is left out, told once over three ticks,
    // and the rest of the graph stands.
    RAWFRAME_EXPECT(refusals.told == 1);
}

namespace {

/// What a predicting client's boat of the engine's own components is told of
/// the wind along x, and how fast it goes along x and y, after one tick in a
/// wind of 4 m/s and before a fan at `fan`; its game has the physics of
/// `Body`'s dimensions, whose server has another wind.
template <typename Body, typename Pose, typename Drag>
std::array<float, 3> sailed(const Body& body, const Pose& pose, const Drag& drag, const Pose& fan) {
    constexpr bool kFlat = std::is_same_v<Body, physics2d::Body2D>;
    const std::string kOf = kFlat ? "rawframe.physics2d." : "rawframe.physics3d.";
    const std::string kParts = " sail.boat " + kOf + "body " + kOf + "pose " + kOf + "velocity " + kOf + "air_drag\n";
    const auto kFiles = world_kest::GameFiles::fromHeld(
        "sail.game",
        {{"sail.game",
          "program sail.kest\n" + std::string{kFlat ? "physics2d gravity 0 0\n" : "physics3d gravity 0 0 0\n"} +
              "component 5b0e93c7-21d6-4a8f-b7e4-0c69f2a18d35 sail.wind rawframe.model.Wind\n"
              "component d6a3f210-8b47-4e9c-a05d-17c2e84b9f36 sail.fan rawframe.model.WindSource\n"
              "component e1c47a28-9f50-4b36-8d12-73a5be0f6c94 sail.boat Boat\n"
              "replicate sail.wind sail.fan" +
              kParts + "player" + kParts + "nearby sail.wind sail.fan " + kOf +
              "pose\n"
              "input sail.boat\n"
              "system sail.go simulation go write sail.boat predicted\n"},
         {"sail.kest",
          "module sail\n\nimport rawframe.model\nimport rawframe.wind\n\nstruct Boat {\n    speed: f32\n}\n\n"
          "fn go(count: i32, boats: [Boat]) {\n    boats[0].speed = wind.at(90.0, 0.0, 0.0).x\n}\n\n"
          "fn blow(winds: [model.Wind], fans: [model.WindSource]) {\n}\n"}});
    RAWFRAME_EXPECT(kFiles.has_value());
    const auto kCompiled = kFiles->compile("sail.kest", {});
    RAWFRAME_EXPECT(kCompiled.has_value());
    const world_kest::GameDescription& game = kFiles->description();
    std::vector<schema::ComponentDescriptor> descriptors;
    for (const world_kest::GameComponent& component : game.components) {
        const auto kLayout = world_kest::componentLayout(game, **kCompiled, component);
        descriptors.push_back({.id = component.id,
                               .name = component.name,
                               .size = kLayout->size,
                               .alignment = kLayout->alignment,
                               .plainData = true});
    }
    world_kest::PredictorSettings settings{.program = *kCompiled,
                                           .game = &game,
                                           .descriptors = descriptors,
                                           .limits = {.heapBytes = std::size_t{1} << 20U, .fuelPerCall = 100'000}};
    const auto kElsewhere =
        std::make_shared<wind::Field>(wind::Wind{.velocityX = -50}, std::span<const wind::Placed>{});
    if constexpr (kFlat) {
        settings.physics = world_kest::physics2dSettingsOf(game, kFiles->tilemaps());
        settings.physics->air = kElsewhere;
    } else {
        settings.physics3d = world_kest::physics3dSettingsOf(game, *kFiles);
        settings.physics3d->air = kElsewhere;
    }
    auto predictor = world_kest::makePredictor(settings);
    RAWFRAME_EXPECT(predictor.has_value());
    const auto kPut = [&](const auto& value) {
        RAWFRAME_EXPECT((*predictor)
                            ->set(std::decay_t<decltype(value)>::kComponentTypeId, std::as_bytes(std::span{&value, 1}))
                            .has_value());
    };
    kPut(body);
    kPut(pose);
    kPut(drag);
    const wind::Wind kWind{.velocityX = 4};
    const wind::WindSource kFan{.radius = 1, .reach = 4, .along = 8};
    const std::array<world_replication::NeighborValue, 3> kSent = {{
        {.entity = 1,
         .component = schema::ComponentTypeId::fromText("5b0e93c7-21d6-4a8f-b7e4-0c69f2a18d35"),
         .value = std::as_bytes(std::span{&kWind, 1})},
        {.entity = 2,
         .component = schema::ComponentTypeId::fromText("d6a3f210-8b47-4e9c-a05d-17c2e84b9f36"),
         .value = std::as_bytes(std::span{&kFan, 1})},
        {.entity = 2, .component = Pose::kComponentTypeId, .value = std::as_bytes(std::span{&fan, 1})},
    }};
    const std::array<float, 1> kStill{};
    RAWFRAME_EXPECT((*predictor)->place(kSent).has_value());
    RAWFRAME_EXPECT((*predictor)->step(std::as_bytes(std::span{kStill}), world::TickIndex{1}).has_value());
    std::array<float, 3> found{};
    const auto kBoat = schema::ComponentTypeId::fromText("e1c47a28-9f50-4b36-8d12-73a5be0f6c94");
    const auto kGoes = kFlat ? physics2d::Velocity2D::kComponentTypeId : physics3d::Velocity3D::kComponentTypeId;
    std::memcpy(found.data(), (*predictor)->get(kBoat)->data(), sizeof(float));
    std::memcpy(&found[1], (*predictor)->get(kGoes)->data(), 2 * sizeof(float));
    // The fan taken off its entity, which stays: nothing blows the boat on along
    // y, and the still air there slows it.
    RAWFRAME_EXPECT((*predictor)->place(std::array{kSent[0], kSent[2]}).has_value());
    RAWFRAME_EXPECT((*predictor)->step(std::as_bytes(std::span{kStill}), world::TickIndex{2}).has_value());
    std::array<float, 2> after{};
    std::memcpy(after.data(), (*predictor)->get(kGoes)->data(), sizeof after);
    RAWFRAME_EXPECT(found[2] > 0 && after[1] < found[2]);
    return found;
}

} // namespace

RAWFRAME_TEST(ARuleAsksHowTheAirMoves) {
    // A sink keeping where a source was told of that has no velocity.
    class Unmoved final : public diagnostics::Sink {
    public:
        void accept(const diagnostics::Record& record) noexcept override {
            told += record.identity.code == "wind_source_without_velocity" ? 1U : 0U;
        }
        std::size_t told = 0;
    };
    Unmoved unmoved;
    const std::array<diagnostics::Sink*, 1> kSinks = {&unmoved};
    diagnostics::Router router{diagnostics::RouterSettings{}, kSinks};
    // One tick alone: a rule that runs as it begins, before the gathering by
    // its name, is told of the air of this one.
    const auto kCheck = [](world::World& world) {
        const auto kFelt =
            world.registry().find(schema::ComponentTypeId::fromText("c83b16d4-50f9-47e2-a1d8-f4092e7b6c15"));
        const std::array<world::ColumnTerm, 1> kTerms = {world::ColumnTerm{*kFelt, world::Access::Read}};
        auto query = world::ColumnQuery::resolve(kTerms, world.registry());
        // breeze.kest's Felt: before the fan, behind it, and far from it.
        std::array<std::array<float, 3>, 3> felt{};
        query->forEachChunk(world, [&felt](const world::ColumnChunk& chunk) {
            if (!chunk.entities.empty()) {
                std::memcpy(&felt, chunk.columns[0], sizeof felt);
            }
        });
        // Three meters before a fan of 8 m/s, a radius of one and a reach of
        // six, some three tenths are left; and half of its own way up.
        RAWFRAME_EXPECT(std::abs(felt[0][0] - 3) < 0.01F && felt[0][1] > 0.1F && felt[0][1] < 0.5F);
        RAWFRAME_EXPECT(felt[0][2] < -2 && felt[0][2] > -3);
        RAWFRAME_EXPECT((felt[1] == std::array<float, 3>{3, 0, 0}) && (felt[2] == std::array<float, 3>{3, 0, 0}));
        // A velocity with no body is what a game says it is: it moves nothing.
        auto poses = world::Query<world::Read<physics3d::Pose3D>>::resolve(world.registry());
        poses->forEach(world, [](world::EntityHandle, const physics3d::Pose3D& pose) {
            RAWFRAME_EXPECT(pose.x != 10 || pose.y == 1);
        });
        // The crate goes along with it.
        float fastest = 0;
        auto moves = world::Query<world::Read<physics3d::Velocity3D>>::resolve(world.registry());
        moves->forEach(world, [&fastest](world::EntityHandle, const physics3d::Velocity3D& velocity) {
            fastest = std::max(fastest, velocity.x);
        });
        RAWFRAME_EXPECT(fastest > 0.05F);
    };
    play("breeze.game", 1, kCheck, router.emitter());
    play("breeze.game", 3, kCheck);
    RAWFRAME_EXPECT(unmoved.told == 1);
    // A client that predicts feels what it was sent as neighbors, a wind along
    // x and a fan that blows up, in its rules and its bodies, and not the
    // server's own air; in three dimensions and in two.
    const float kHalf = std::sqrt(0.5F);
    const std::array<float, 3> kSolid =
        sailed(physics3d::Body3D{.motion = 2, .shape = 1, .width = 0.5F, .height = 0.5F, .depth = 0.5F, .density = 1},
               physics3d::Pose3D{.qw = 1},
               physics3d::AirDrag3D{.area = 1},
               physics3d::Pose3D{.y = -2, .qx = kHalf, .qw = kHalf});
    const std::array<float, 3> kFlat =
        sailed(physics2d::Body2D{.motion = 2, .shape = 1, .width = 0.5F, .height = 0.5F, .density = 1},
               physics2d::Pose2D{.c = 1},
               physics2d::AirDrag2D{.area = 1},
               physics2d::Pose2D{.y = -2, .s = 1});
    for (const std::array<float, 3>& kBoat : {kSolid, kFlat}) {
        RAWFRAME_EXPECT(kBoat[0] == 4 && kBoat[1] > 0.1F && kBoat[2] > 0.1F);
    }
}

RAWFRAME_TEST(AWaypointGraphOverCapacityIsRefusedAndSaysSo) {
    // A sink keeping the whole-graph refusals told, and their counts.
    class Refusals final : public diagnostics::Sink {
    public:
        void accept(const diagnostics::Record& record) noexcept override {
            if (record.identity.code != "navigation_graph_refused") {
                return;
            }
            ++told;
            error = record.severity == diagnostics::Severity::Error;
            for (const diagnostics::Field& field : record.fields) {
                if (field.key.text == "roads") {
                    roads = field.value.integer;
                }
            }
        }
        std::size_t told = 0;
        bool error = false;
        std::int64_t roads = 0;
    };
    Refusals refusals;
    const std::array<diagnostics::Sink*, 1> kSinks = {&refusals};
    diagnostics::Router router{diagnostics::RouterSettings{}, kSinks};
    play("crowded.game", 3, [](world::World&) {}, router.emitter());
    // Told once, as an error, with the roads gathered: what is gathered
    // does not change over the three ticks.
    RAWFRAME_EXPECT(refusals.told == 1 && refusals.error && refusals.roads == 16385);
}

namespace {

/// Plays a game with mudfield.kest's walker and checks it goes round the
/// mud, whether a surface or a volume makes it.
void expectRoundTheMud(std::string_view game) {
    // mudfield.kest's Ask, as the program lays it out.
    struct Ask {
        float remaining = 0;
        bool found = false;
        float keptOffRemaining = 0;
        bool keptOffFound = false;
        std::uint32_t mud = 0;
        std::uint32_t unnamed = 0;
    };
    play(game, 3, [](world::World& world) {
        const auto kAsk =
            world.registry().find(schema::ComponentTypeId::fromText("2a9d4c71-5e38-4f0b-b6a2-91c7e3d8f540"));
        RAWFRAME_EXPECT(kAsk.has_value());
        if (!kAsk.has_value()) {
            return;
        }
        const std::array<world::ColumnTerm, 1> kTerms = {world::ColumnTerm{*kAsk, world::Access::Read}};
        auto query = world::ColumnQuery::resolve(kTerms, world.registry());
        Ask asked;
        query->forEachChunk(world, [&asked](const world::ColumnChunk& chunk) {
            if (!chunk.entities.empty()) {
                std::memcpy(&asked, chunk.columns[0], sizeof asked);
            }
        });
        // The mud is area 2, at ten a meter: straight across would be about
        // sixteen meters, round by the road is past thirty.
        RAWFRAME_EXPECT(asked.mud == 2 && asked.unnamed == 0);
        RAWFRAME_EXPECT(asked.found && asked.remaining > 30);
        // Kept to plain ground, round by the road too.
        RAWFRAME_EXPECT(asked.keptOffFound && asked.keptOffRemaining > 30);
    });
}

} // namespace

RAWFRAME_TEST(AWalkerGoesRoundTheMudItsAreaMakesDear) {
    expectRoundTheMud("mudfield.game");
}

RAWFRAME_TEST(AVolumeMakesTheGroundItHoldsMud) {
    // One plain floor, the mud a navigation volume named by its area.
    expectRoundTheMud("mudpool.game");
}

RAWFRAME_TEST(AgentsSteerRoundTheObstaclesInTheirWayButThoseTheyPassThrough) {
    // A sink keeping the last navigation summary's obstacle counts.
    class Summaries final : public diagnostics::Sink {
    public:
        void accept(const diagnostics::Record& record) noexcept override {
            if (record.identity.code != "navigation_summary") {
                return;
            }
            for (const diagnostics::Field& field : record.fields) {
                if (field.key.text == "obstacles") {
                    obstacles = field.value.integer;
                } else if (field.key.text == "obstaclesLeftOut") {
                    leftOut = field.value.integer;
                }
            }
        }
        std::int64_t obstacles = -1;
        std::int64_t leftOut = -1;
    };
    Summaries summaries;
    const std::array<diagnostics::Sink*, 1> kSinks = {&summaries};
    diagnostics::Router router{diagnostics::RouterSettings{}, kSinks};
    play(
        "crossing.game",
        3,
        [](world::World& world) {
            auto walkers = world::Query<world::Read<physics3d::Pose3D>,
                                        world::Read<physics3d::Velocity3D>,
                                        world::With<world_kest::NavigationAgent>>::resolve(world.registry());
            RAWFRAME_EXPECT(walkers.has_value());
            if (!walkers.has_value()) {
                return;
            }
            // Each lane's walker's velocity, by its lane.
            std::array<std::array<double, 2>, 5> lanes{};
            std::size_t seen = 0;
            walkers->forEach(world,
                             [&lanes, &seen](world::EntityHandle,
                                             const physics3d::Pose3D& pose,
                                             const physics3d::Velocity3D& velocity) {
                                 const auto kLane = static_cast<std::size_t>(std::lround(pose.z / 10));
                                 if (kLane < lanes.size()) {
                                     lanes[kLane] = {velocity.x, velocity.z};
                                     ++seen;
                                 }
                             });
            RAWFRAME_EXPECT(seen == 5);
            const auto kStraight = [&lanes](std::size_t lane) {
                return std::abs(lanes[lane][0] - 2) < 1e-3 && std::abs(lanes[lane][1]) < 1e-3;
            };
            const auto kSteered = [&lanes](std::size_t lane) {
                return lanes[lane][0] < 1.9 || std::abs(lanes[lane][1]) > 0.1;
            };
            // Round the circle; through the one in the layer it passes
            // through; round the turned box.
            RAWFRAME_EXPECT(kSteered(0) && kStraight(1) && kSteered(2));
            // Round the circle coming at it, but not yet round the same
            // circle standing as far ahead.
            RAWFRAME_EXPECT(kSteered(3) && kStraight(4));
        },
        router.emitter());
    // Five obstacles each step, and three left out each step: the one of no
    // size, and the two boxes Maul Nav would refuse, which would otherwise
    // fail every agent's avoidance and leave the walkers unsteered.
    RAWFRAME_EXPECT(summaries.leftOut > 0 && 3 * summaries.obstacles == 5 * summaries.leftOut);
}

RAWFRAME_TEST(AHerdFollowsOneFlowFieldPastTheWall) {
    // herd.kest's Ask, as the program lays it out.
    struct Ask {
        float fromX = 0;
        float fromZ = 0;
        bool found = false;
        float remaining = 0;
        float towardX = 0;
        float towardZ = 0;
        float nextRemaining = 0;
        std::uint32_t othersFound = 0;
    };
    // A sink keeping the last navigation summary's flow counts.
    class Summaries final : public diagnostics::Sink {
    public:
        void accept(const diagnostics::Record& record) noexcept override {
            if (record.identity.code != "navigation_summary") {
                return;
            }
            for (const diagnostics::Field& field : record.fields) {
                if (field.key.text == "flowBuilds") {
                    builds = field.value.integer;
                } else if (field.key.text == "flowsSpent") {
                    spent = field.value.integer;
                } else if (field.key.text == "flowsRefused") {
                    refused = field.value.integer;
                }
            }
        }
        std::int64_t builds = -1;
        std::int64_t spent = -1;
        std::int64_t refused = -1;
    };
    Summaries summaries;
    const std::array<diagnostics::Sink*, 1> kSinks = {&summaries};
    diagnostics::Router router{diagnostics::RouterSettings{}, kSinks};
    play(
        "herd.game",
        3,
        [](world::World& world) {
            const auto kAsk =
                world.registry().find(schema::ComponentTypeId::fromText("29cdd574-324f-41fe-af0c-3de108c08acb"));
            RAWFRAME_EXPECT(kAsk.has_value());
            if (!kAsk.has_value()) {
                return;
            }
            const std::array<world::ColumnTerm, 1> kTerms = {world::ColumnTerm{*kAsk, world::Access::Read}};
            auto query = world::ColumnQuery::resolve(kTerms, world.registry());
            std::vector<Ask> asked;
            query->forEachChunk(world, [&asked](const world::ColumnChunk& chunk) {
                for (std::size_t row = 0; row < chunk.entities.size(); ++row) {
                    Ask one;
                    std::memcpy(&one, chunk.columns[0] + (row * sizeof one), sizeof one);
                    asked.push_back(one);
                }
            });
            RAWFRAME_EXPECT(asked.size() == 3);
            for (const Ask& kAsked : asked) {
                std::printf("herd: from %.1f %.1f toward %.2f %.2f, %.2f m by the field, %.2f m by next, %u more\n",
                            kAsked.fromX,
                            kAsked.fromZ,
                            kAsked.towardX,
                            kAsked.towardZ,
                            kAsked.remaining,
                            kAsked.nextRemaining,
                            kAsked.othersFound);
                // Every one finds the way, round the wall's north end: as
                // long as the path pulled tight or a little longer.
                RAWFRAME_EXPECT(kAsked.found && kAsked.remaining >= kAsked.nextRemaining - 0.01F &&
                                kAsked.remaining < kAsked.nextRemaining * 1.5F);
            }
            // Of the first one's twenty goals more, six find their way:
            // with the herd's own and the scout's they are the tick's eight,
            // however many fields the ticks before left.
            const auto kFirst = std::ranges::find(asked, 2.0F, &Ask::fromZ);
            RAWFRAME_EXPECT(kFirst != asked.end() && kFirst->othersFound == 6);
            // The scout asks before the step, first in its tick, and is not
            // counted after the goals the herd asked past the last bake.
            const auto kScout =
                world.registry().find(schema::ComponentTypeId::fromText("6f1d3b0c-8a57-4e92-9c44-d2b7a1e05f38"));
            RAWFRAME_EXPECT(kScout.has_value());
            if (!kScout.has_value()) {
                return;
            }
            const std::array<world::ColumnTerm, 1> kScouts = {world::ColumnTerm{*kScout, world::Access::Read}};
            auto scouts = world::ColumnQuery::resolve(kScouts, world.registry());
            std::size_t found = 0;
            scouts->forEachChunk(world, [&found](const world::ColumnChunk& chunk) {
                for (std::size_t row = 0; row < chunk.entities.size(); ++row) {
                    found += std::to_integer<std::size_t>(chunk.columns[0][row]);
                }
            });
            RAWFRAME_EXPECT(found == 1);
        },
        router.emitter());
    // Eight fields a tick at most, and none once a tick asks for the goals
    // the one before asked for: the first tick has no navmesh when the
    // scout asks, so its goals differ. The askings past them are told.
    RAWFRAME_EXPECT(summaries.builds == 16 && summaries.spent > 0 && summaries.refused == 0);
}

RAWFRAME_TEST(MoreAgentsThanAvoidanceStartsWithRoomForAreSteered) {
    // Sinks the last navigation summary's count of agents steered.
    class Summaries final : public diagnostics::Sink {
    public:
        void accept(const diagnostics::Record& record) noexcept override {
            for (const diagnostics::Field& field : record.fields) {
                if (record.identity.code == "navigation_summary" && field.key.text == "avoided") {
                    avoided = field.value.integer;
                }
            }
        }
        std::int64_t avoided = -1;
    };
    Summaries summaries;
    const std::array<diagnostics::Sink*, 1> kSinks = {&summaries};
    diagnostics::Router router{diagnostics::RouterSettings{}, kSinks};
    play("throng.game", 2, [](world::World&) {}, router.emitter());
    RAWFRAME_EXPECT(summaries.avoided == 2 * 4200);
}

RAWFRAME_TEST(StructuralDoorsTwiceOverAreSkippedAtTheBarrier) {
    play("churn.game", 3, [](world::World& world) {
        // The four marked entities are gone, their second destroy and the
        // mark inserted on them skipped; each run's new entity keeps no mark.
        const auto kMark =
            world.registry().find(schema::ComponentTypeId::fromText("f4faaf4f-ceb6-4c26-b31c-6740919259a9"));
        const std::array<world::ColumnTerm, 1> kTerms = {world::ColumnTerm{*kMark, world::Access::Read}};
        auto marks = world::ColumnQuery::resolve(kTerms, world.registry());
        std::size_t marked = 0;
        marks->forEachChunk(world, [&marked](const world::ColumnChunk& chunk) {
            marked += chunk.entities.size();
        });
        RAWFRAME_EXPECT(marked == 0 && world.entityCount() == 4);
    });
}

RAWFRAME_TEST(LookupsOfWhatIsNotThereAnswerWithoutHarm) {
    play("peek.game", 3, [](world::World& world) {
        // Of thirteen asked, the three marks alone are found, at their
        // places; the count is right; nothing failed.
        const auto kProbe =
            world.registry().find(schema::ComponentTypeId::fromText("3d6c1e2a-8f47-4b09-a5d1-7c2e9f0b4a63"));
        const std::array<world::ColumnTerm, 1> kTerms = {world::ColumnTerm{*kProbe, world::Access::Read}};
        auto probes = world::ColumnQuery::resolve(kTerms, world.registry());
        std::array<std::uint32_t, 3> seen{};
        probes->forEachChunk(world, [&seen](const world::ColumnChunk& chunk) {
            std::memcpy(seen.data(), chunk.columns[0], sizeof seen);
        });
        RAWFRAME_EXPECT(seen[0] == 14 && seen[1] == 3 && seen[2] == 21);
    });
    // Asked for in three runs or in six, the marks are not handed out to be
    // written, so replication lets them sleep.
    const auto kVersionAfter = [](int ticks) {
        std::uint64_t version = 0;
        play("peek.game", ticks, [&version](world::World& world) {
            const auto kMark =
                world.registry().find(schema::ComponentTypeId::fromText("9a41f7c5-2e6d-4b38-91fa-0c5d8e3b7a12"));
            const std::array<world::ColumnTerm, 1> kTerms = {world::ColumnTerm{*kMark, world::Access::Read}};
            world::ColumnQuery::resolve(kTerms, world.registry())
                ->forEachChunk(world, [&version](const world::ColumnChunk& chunk) {
                    version = chunk.version(0);
                });
        });
        return version;
    };
    RAWFRAME_EXPECT(kVersionAfter(3) != 0 && kVersionAfter(3) == kVersionAfter(6));
}

RAWFRAME_TEST(LifespansEndAndTimersFireAsTheEngineCountsThem) {
    play("fuse.game", 7, [](world::World& world) {
        // Lifespans of two and five ticks are both spent, their entities
        // gone; the lamps are left.
        const auto kLife = schema::ComponentTypeId::fromText("ca6ab7bf-286c-4b1f-b99d-a206b78927f8");
        const auto kBlink = schema::ComponentTypeId::fromText("a3977daa-795c-4b87-90ac-ffee606220e7");
        const auto kCount = schema::ComponentTypeId::fromText("50918e2c-1773-45a7-8f31-c144f1b15ef4");
        RAWFRAME_EXPECT(holding(world, kLife).empty() && world.entityCount() == 2);
        struct Timer {
            std::uint32_t left;
            std::uint32_t period;
            bool fired;
        };
        // The lamp of period three fired on ticks three and six and has two
        // to go; the lamp of four fired once and stopped. Neither fired on
        // the seventh, and the simulation phase saw every firing.
        std::vector<std::pair<std::uint32_t, std::uint32_t>> seen;
        for (const world::EntityHandle kLamp : holding(world, kBlink)) {
            const Timer* const kTimer = valueOf<Timer>(world, kLamp, kBlink);
            const auto* const kFired = valueOf<std::uint32_t>(world, kLamp, kCount);
            RAWFRAME_EXPECT(kTimer != nullptr && kFired != nullptr && !kTimer->fired);
            if (kTimer != nullptr && kFired != nullptr) {
                seen.emplace_back(kTimer->left, *kFired);
            }
        }
        std::ranges::sort(seen);
        RAWFRAME_EXPECT(seen == (std::vector<std::pair<std::uint32_t, std::uint32_t>>{{0, 1}, {2, 2}}));
    });
}

RAWFRAME_TEST(AQueueCarriesEachMessageToEveryReaderOnce) {
    play("relay.game", 5, [](world::World& world) {
        struct Tally {
            std::uint32_t seen;
            std::uint64_t last;
        };
        const auto kLate = schema::ComponentTypeId::fromText("37806ddb-7230-480a-90c9-7c4dd2b2905e");
        const auto kEarly = schema::ComponentTypeId::fromText("0d45e089-17c5-43e9-acef-b1950e8d672a");
        const auto kLateHeld = holding(world, kLate);
        const auto kEarlyHeld = holding(world, kEarly);
        RAWFRAME_EXPECT(kLateHeld.size() == 1 && kEarlyHeld.size() == 1);
        if (kLateHeld.size() != 1 || kEarlyHeld.size() != 1) {
            return;
        }
        const Tally* const kAfter = valueOf<Tally>(world, kLateHeld[0], kLate);
        const Tally* const kBefore = valueOf<Tally>(world, kEarlyHeld[0], kEarly);
        // Five pings: the reader after the writer read each the tick it was
        // written, the one before it each but the last the tick after, and
        // neither read one twice.
        RAWFRAME_EXPECT(kAfter != nullptr && kBefore != nullptr);
        if (kAfter != nullptr && kBefore != nullptr) {
            RAWFRAME_EXPECT(kAfter->seen == 5 && kBefore->seen == 4 && kAfter->last == kBefore->last + 1);
        }
        // The World's queue holds what is not yet over: the last two ticks'.
        const world::MessageQueue* const kPings = world.queues().find("pings");
        RAWFRAME_EXPECT(kPings != nullptr && kPings->messages().size() == 2 && kPings->nextSequence() == 5);
    });
}

RAWFRAME_TEST(APredictorCountsTimersAsTheServerDoes) {
    // The fuse game's tally predicted, over a player that holds a lamp: the
    // predictor counts its timer, so the tally sees each firing the server's
    // would.
    std::string game = readText(std::string{RAWFRAME_WORLD_KEST_GAMES} + "fuse.game");
    const std::string kTally = "system fuse.tally simulation tally read fuse.blink write fuse.count";
    game.replace(game.find(kTally), kTally.size(), kTally + " predicted");
    game += "component 1f7c0d52-8e3b-4a96-b4d1-6c2e9a7f3b80 fuse.press Count\n"
            "player fuse.blink fuse.count fuse.press\n"
            "input fuse.press\n";
    const std::string kProgram = readText(std::string{RAWFRAME_WORLD_KEST_GAMES} + "fuse.kest");
    const auto kFiles = world_kest::GameFiles::fromHeld("fuse.game", {{"fuse.game", game}, {"fuse.kest", kProgram}});
    RAWFRAME_EXPECT(kFiles.has_value());
    if (!kFiles.has_value()) {
        return;
    }
    const auto kCompiled = kFiles->compile("fuse.kest", {});
    RAWFRAME_EXPECT(kCompiled.has_value());
    if (!kCompiled.has_value()) {
        return;
    }
    std::vector<schema::ComponentDescriptor> descriptors;
    for (const world_kest::GameComponent& component : kFiles->description().components) {
        const auto kLayout = world_kest::componentLayout(kFiles->description(), **kCompiled, component);
        RAWFRAME_EXPECT(kLayout.has_value());
        if (!kLayout.has_value()) {
            return;
        }
        descriptors.push_back({.id = component.id,
                               .name = component.name,
                               .size = kLayout->size,
                               .alignment = kLayout->alignment,
                               .plainData = true});
    }
    const auto kBlink = schema::ComponentTypeId::fromText("a3977daa-795c-4b87-90ac-ffee606220e7");
    const auto kCount = schema::ComponentTypeId::fromText("50918e2c-1773-45a7-8f31-c144f1b15ef4");
    const auto kFiredAfter = [&](std::optional<world_kest::GameTimerSettings> timers) -> std::uint32_t {
        auto predictor = world_kest::makePredictor(
            world_kest::PredictorSettings{.program = *kCompiled,
                                          .game = &kFiles->description(),
                                          .descriptors = descriptors,
                                          .limits = {.heapBytes = std::size_t{1} << 20U, .fuelPerCall = 100'000},
                                          .timers = std::move(timers)});
        RAWFRAME_EXPECT(predictor.has_value());
        if (!predictor.has_value()) {
            return 0;
        }
        // A lamp of period three, as the server confirmed it.
        const std::array<std::uint32_t, 3> kLamp = {3, 3, 0};
        RAWFRAME_EXPECT((*predictor)->set(kBlink, std::as_bytes(std::span{kLamp})).has_value());
        const std::array<std::byte, 4> kNoPress{};
        for (std::uint64_t tick = 1; tick <= 6; ++tick) {
            RAWFRAME_EXPECT((*predictor)->step(kNoPress, world::TickIndex{tick}).has_value());
        }
        std::uint32_t fired = 0;
        const std::span<const std::byte> kHeld = (*predictor)->get(kCount).value_or(std::span<const std::byte>{});
        RAWFRAME_EXPECT(kHeld.size() == sizeof fired);
        if (kHeld.size() == sizeof fired) {
            std::memcpy(&fired, kHeld.data(), sizeof fired);
        }
        return fired;
    };
    // Six ticks fire it on the third and the sixth; without the count it
    // would never fire.
    RAWFRAME_EXPECT(kFiredAfter(world_kest::GameTimerSettings{.lifespans = {}, .timers = {kBlink}}) == 2);
    RAWFRAME_EXPECT(kFiredAfter(std::nullopt) == 0);

    // A predicted system that fails is said by name, once, however often its
    // ticks are stepped again.
    class Failures final : public diagnostics::Sink {
    public:
        void accept(const diagnostics::Record& record) noexcept override {
            for (const diagnostics::Field& field : record.fields) {
                if (record.identity.code == "predicted_failed" && field.key.text == "system") {
                    systems.emplace_back(field.value.text);
                }
            }
        }
        std::vector<std::string> systems;
    };
    Failures failures;
    const std::array<diagnostics::Sink*, 1> kSinks = {&failures};
    diagnostics::Router router{diagnostics::RouterSettings{}, kSinks};
    auto full = world_kest::makePredictor(
        world_kest::PredictorSettings{.program = *kCompiled,
                                      .game = &kFiles->description(),
                                      .descriptors = descriptors,
                                      .limits = {.heapBytes = std::size_t{1} << 20U, .fuelPerCall = 100'000},
                                      .timers = world_kest::GameTimerSettings{.lifespans = {}, .timers = {kBlink}},
                                      .emitter = router.emitter()});
    RAWFRAME_EXPECT(full.has_value());
    if (full.has_value()) {
        // A lamp that fires each tick, and a tally with no room for one more.
        const std::array<std::uint32_t, 3> kLamp = {1, 1, 0};
        const std::uint32_t kMost = 0xffffffff;
        const std::array<std::byte, 4> kNoPress{};
        RAWFRAME_EXPECT((*full)->set(kBlink, std::as_bytes(std::span{kLamp})).has_value());
        RAWFRAME_EXPECT((*full)->set(kCount, std::as_bytes(std::span{&kMost, 1})).has_value());
        for (const std::uint64_t kTick : {5U, 6U, 5U, 6U, 7U}) {
            RAWFRAME_EXPECT(!(*full)->step(kNoPress, world::TickIndex{kTick}).has_value());
        }
    }
    RAWFRAME_EXPECT(failures.systems == std::vector<std::string>{"fuse.tally"});

    // A player whose lifespan runs out while predicting is counted to
    // nought and kept: the server destroys it, and the predictor steps on.
    std::string spent = game;
    spent.replace(spent.find("player fuse.blink fuse.count fuse.press"),
                  std::string_view{"player fuse.blink fuse.count fuse.press"}.size(),
                  "player fuse.blink fuse.count fuse.press fuse.life");
    const auto kSpentFiles =
        world_kest::GameFiles::fromHeld("fuse.game", {{"fuse.game", spent}, {"fuse.kest", kProgram}});
    RAWFRAME_EXPECT(kSpentFiles.has_value());
    if (!kSpentFiles.has_value()) {
        return;
    }
    const auto kLife = schema::ComponentTypeId::fromText("ca6ab7bf-286c-4b1f-b99d-a206b78927f8");
    auto predictor = world_kest::makePredictor(world_kest::PredictorSettings{
        .program = *kCompiled,
        .game = &kSpentFiles->description(),
        .descriptors = descriptors,
        .limits = {.heapBytes = std::size_t{1} << 20U, .fuelPerCall = 100'000},
        .timers = world_kest::GameTimerSettings{.lifespans = {kLife}, .timers = {kBlink}}});
    RAWFRAME_EXPECT(predictor.has_value());
    if (!predictor.has_value()) {
        return;
    }
    const std::uint32_t kTwoTicks = 2;
    RAWFRAME_EXPECT((*predictor)->set(kLife, std::as_bytes(std::span{&kTwoTicks, 1})).has_value());
    const std::array<std::byte, 4> kNoPress{};
    for (std::uint64_t tick = 1; tick <= 4; ++tick) {
        RAWFRAME_EXPECT((*predictor)->step(kNoPress, world::TickIndex{tick}).has_value());
    }
    std::uint32_t left = 7;
    const std::span<const std::byte> kHeld = (*predictor)->get(kLife).value_or(std::span<const std::byte>{});
    RAWFRAME_EXPECT(kHeld.size() == sizeof left);
    if (kHeld.size() == sizeof left) {
        std::memcpy(&left, kHeld.data(), sizeof left);
    }
    RAWFRAME_EXPECT(left == 0);
    RAWFRAME_EXPECT((*predictor)->set(kLife, std::as_bytes(std::span{&kTwoTicks, 1})).has_value());
}

RAWFRAME_TEST(APredictorRunsItsSystemsInTheServersOrder) {
    // On the server `yard.a` waits for `yard.m`, which a client does not run,
    // and `yard.m` for `yard.z`; `yard.b` waits for none, so it is first of them.
    // `yard.go` then sets off at the sum, before the physics step, which would
    // be the first of all by its name. A client that left `yard.m` out with its
    // order would not start, or would run `yard.a` too early; one that ordered
    // its own systems by themselves would step before `yard.go`.
    const std::string kGame = "program yard.kest\n"
                              "physics2d gravity 0 0\n"
                              "component 3d7a5c10-6b2e-4f98-8a41-c5e90d1b7f27 yard.keys Keys\n"
                              "component 3d7a5c10-6b2e-4f98-8a41-c5e90d1b7f28 yard.sum Sum\n"
                              "replicate yard.keys yard.sum rawframe.physics2d.body rawframe.physics2d.pose "
                              "rawframe.physics2d.velocity\n"
                              "player yard.keys yard.sum rawframe.physics2d.body rawframe.physics2d.pose "
                              "rawframe.physics2d.velocity\n"
                              "input yard.keys\n"
                              "predict yard.sum rawframe.physics2d.pose rawframe.physics2d.velocity\n"
                              "system yard.a simulation triple write yard.sum after yard.m predicted\n"
                              "system yard.m simulation keep read yard.keys after yard.z\n"
                              "system yard.b simulation double write yard.sum predicted\n"
                              "system yard.z simulation five write yard.sum predicted\n"
                              "system yard.go simulation go read yard.sum write rawframe.physics2d.velocity "
                              "after yard.a before rawframe.physics2d.step predicted\n";
    const std::string kProgram =
        "module yard\n\nimport rawframe.physics2d\n\nstruct Keys {\n    down: u32\n}\n\nstruct Sum {\n    of: "
        "u32\n}\n\n"
        "fn triple(count: i32, sums: [Sum]) {\n    sums[0].of = sums[0].of * u32(3)\n}\n\n"
        "fn keep(count: i32, keys: [Keys]) {\n}\n\n"
        "fn double(count: i32, sums: [Sum]) {\n    sums[0].of = sums[0].of * u32(2)\n}\n\n"
        "fn five(count: i32, sums: [Sum]) {\n    sums[0].of = sums[0].of + u32(5)\n}\n\n"
        "fn go(count: i32, sums: [Sum], goes: [physics2d.Velocity2D]) {\n    goes[0].x = f32(sums[0].of)\n}\n";
    const auto kFiles = world_kest::GameFiles::fromHeld("yard.game", {{"yard.game", kGame}, {"yard.kest", kProgram}});
    RAWFRAME_EXPECT(kFiles.has_value());
    if (!kFiles.has_value()) {
        return;
    }
    const auto kCompiled = kFiles->compile("yard.kest", {});
    RAWFRAME_EXPECT(kCompiled.has_value());
    if (!kCompiled.has_value()) {
        return;
    }
    const world_kest::GameDescription& game = kFiles->description();
    std::vector<schema::ComponentDescriptor> descriptors;
    for (const world_kest::GameComponent& component : game.components) {
        const auto kLayout = world_kest::componentLayout(game, **kCompiled, component);
        RAWFRAME_EXPECT(kLayout.has_value());
        if (!kLayout.has_value()) {
            return;
        }
        descriptors.push_back({.id = component.id,
                               .name = component.name,
                               .size = kLayout->size,
                               .alignment = kLayout->alignment,
                               .plainData = true});
    }
    world_kest::PredictorSettings settings{.program = *kCompiled,
                                           .game = &game,
                                           .descriptors = descriptors,
                                           .limits = {.heapBytes = std::size_t{1} << 20U, .fuelPerCall = 100'000}};
    settings.physics = world_kest::physics2dSettingsOf(game, kFiles->tilemaps());
    auto predictor = world_kest::makePredictor(settings);
    RAWFRAME_EXPECT(predictor.has_value());
    if (!predictor.has_value()) {
        return;
    }
    const auto kPut = [&](schema::ComponentTypeId id, const auto& value) {
        RAWFRAME_EXPECT((*predictor)->set(id, std::as_bytes(std::span{&value, 1})).has_value());
    };
    const auto kGet = [&](schema::ComponentTypeId id, auto& value) {
        const std::span<const std::byte> kHeld = (*predictor)->get(id).value_or(std::span<const std::byte>{});
        RAWFRAME_EXPECT(kHeld.size() == sizeof value);
        if (kHeld.size() == sizeof value) {
            std::memcpy(&value, kHeld.data(), sizeof value);
        }
    };
    const auto kSum = schema::ComponentTypeId::fromText("3d7a5c10-6b2e-4f98-8a41-c5e90d1b7f28");
    std::uint32_t sum = 1;
    kPut(kSum, sum);
    kPut(physics2d::Body2D::kComponentTypeId,
         physics2d::Body2D{.motion = 2, .shape = 1, .width = 0.5F, .height = 0.5F, .density = 1});
    kPut(physics2d::Pose2D::kComponentTypeId, physics2d::Pose2D{});
    const std::array<std::byte, 4> kNoPress{};
    RAWFRAME_EXPECT((*predictor)->step(kNoPress, world::TickIndex{1}).has_value());
    kGet(kSum, sum);
    RAWFRAME_EXPECT(sum == ((1 * 2) + 5) * 3);
    physics2d::Pose2D pose;
    kGet(physics2d::Pose2D::kComponentTypeId, pose);
    RAWFRAME_EXPECT(pose.x > 0.1F);
    // Without its keys the player is stepped on, and a step gives none back.
    const auto kKeys = schema::ComponentTypeId::fromText("3d7a5c10-6b2e-4f98-8a41-c5e90d1b7f27");
    RAWFRAME_EXPECT((*predictor)->set(kKeys, std::nullopt).has_value());
    RAWFRAME_EXPECT((*predictor)->step(kNoPress, world::TickIndex{2}).has_value());
    RAWFRAME_EXPECT(!(*predictor)->get(kKeys).has_value());
}

RAWFRAME_TEST(APredictedJumpWithoutItsCountPredictedIsRefused) {
    // The player's pose would jump at once and its count come a round trip
    // later.
    const std::string kGame = "program hop.kest\n"
                              "component 3d7a5c10-6b2e-4f98-8a41-c5e90d1b7f26 hop.keys Keys\n"
                              "replicate hop.keys rawframe.world.jumps\n"
                              "player hop.keys rawframe.world.jumps\n"
                              "input hop.keys\n"
                              "system hop.hop simulation hop read hop.keys entities predicted\n";
    const std::string kProgram = "module hop\n\nimport rawframe.world\n\nstruct Keys {\n    down: u32\n}\n\n"
                                 "fn hop(count: i32, keys: [Keys], entities: [world.Entity]) {\n"
                                 "    world.jumped(entities[0])\n}\n";
    const auto kSteps = [&](const std::string& game) {
        const auto kFiles = world_kest::GameFiles::fromHeld("hop.game", {{"hop.game", game}, {"hop.kest", kProgram}});
        RAWFRAME_EXPECT(kFiles.has_value());
        const auto kCompiled = kFiles->compile("hop.kest", {});
        RAWFRAME_EXPECT(kCompiled.has_value());
        std::vector<schema::ComponentDescriptor> descriptors;
        for (const world_kest::GameComponent& component : kFiles->description().components) {
            const auto kLayout = world_kest::componentLayout(kFiles->description(), **kCompiled, component);
            descriptors.push_back({.id = component.id,
                                   .name = component.name,
                                   .size = kLayout->size,
                                   .alignment = kLayout->alignment,
                                   .plainData = true});
        }
        auto predictor = world_kest::makePredictor(
            world_kest::PredictorSettings{.program = *kCompiled,
                                          .game = &kFiles->description(),
                                          .descriptors = descriptors,
                                          .limits = {.heapBytes = std::size_t{1} << 20U, .fuelPerCall = 100'000}});
        RAWFRAME_EXPECT(predictor.has_value());
        const std::array<std::byte, 4> kNoPress{};
        return (*predictor)->step(kNoPress, world::TickIndex{1}).has_value();
    };
    RAWFRAME_EXPECT(!kSteps(kGame));
    RAWFRAME_EXPECT(kSteps(kGame + "predict rawframe.world.jumps\n"));
}

RAWFRAME_TEST(AClientBindsAProgramWithQueues) {
    // The relay's program, given a present system and a predicted one: a
    // client's presentation and its predictor bind the queue doors too.
    const std::string kGame = readText(std::string{RAWFRAME_WORLD_KEST_GAMES} + "relay.game") +
                              "player relay.sender\n"
                              "input relay.sender\n"
                              "system relay.idle simulation idle write relay.sender predicted\n"
                              "component 7b1c9e24-5a3d-4f86-b0e2-9d4c6a8f1e35 relay.shown Tally\n"
                              "presentation relay.shown on player\n"
                              "present relay.show early write relay.shown\n";
    const std::string kProgram = readText(std::string{RAWFRAME_WORLD_KEST_GAMES} + "relay.kest") +
                                 "\nfn idle(count: i32, senders: [Sender]) {\n}\n";
    const auto kFiles =
        world_kest::GameFiles::fromHeld("relay.game", {{"relay.game", kGame}, {"relay.kest", kProgram}});
    RAWFRAME_EXPECT(kFiles.has_value());
    if (!kFiles.has_value()) {
        return;
    }
    const auto kCompiled = kFiles->compile("relay.kest", {});
    RAWFRAME_EXPECT(kCompiled.has_value());
    if (!kCompiled.has_value()) {
        return;
    }
    std::vector<schema::ComponentDescriptor> descriptors;
    for (const world_kest::GameComponent& component : kFiles->description().components) {
        const auto kLayout = world_kest::componentLayout(kFiles->description(), **kCompiled, component);
        RAWFRAME_EXPECT(kLayout.has_value());
        if (!kLayout.has_value()) {
            return;
        }
        descriptors.push_back({.id = component.id,
                               .name = component.name,
                               .size = kLayout->size,
                               .alignment = kLayout->alignment,
                               .plainData = true});
    }
    // rawframe.world's persistent identity, which a World registers itself
    // and the description already names.
    RAWFRAME_EXPECT(
        std::ranges::contains(descriptors, world::Persistent::kComponentTypeId, &schema::ComponentDescriptor::id));
    const kest::MachineLimits kLimits{.heapBytes = std::size_t{1} << 20U, .fuelPerCall = 100'000};
    auto presentation = world_kest::ClientPresentation::create(world_kest::PresentationSettings{
        .program = *kCompiled, .game = &kFiles->description(), .descriptors = descriptors, .limits = kLimits});
    RAWFRAME_EXPECT(presentation.has_value() && *presentation != nullptr);
    if (!presentation.has_value() || *presentation == nullptr) {
        return;
    }
    schema::RegistryBuilder builder;
    for (const schema::ComponentDescriptor& descriptor : descriptors) {
        builder.add(descriptor);
    }
    const auto kRegistry = *builder.freeze();
    world::World mirror{kRegistry};
    const world::EntityHandle kPlayer = *mirror.create();
    // Bound; the present system that reads the queue is refused for it, and
    // the client goes on.
    RAWFRAME_EXPECT((*presentation)->present(mirror, kPlayer, {}, 0, *world::TickRate::of(60)).has_value());
    RAWFRAME_EXPECT((*presentation)->statistics().systemsFailed == 1);
    auto predictor = world_kest::makePredictor(world_kest::PredictorSettings{
        .program = *kCompiled, .game = &kFiles->description(), .descriptors = descriptors, .limits = kLimits});
    RAWFRAME_EXPECT(predictor.has_value());
}

namespace {

/// The text of each game log record, in order.
class GameRecords final : public diagnostics::Sink {
public:
    void accept(const diagnostics::Record& record) noexcept override {
        if (record.identity.code != "game_log") {
            return;
        }
        for (const diagnostics::Field& field : record.fields) {
            if (field.key.text == "text") {
                texts.emplace_back(field.value.text);
            }
        }
    }

    std::vector<std::string> texts;
};

} // namespace

RAWFRAME_TEST(AServersSystemsLogThroughTheHostsDiagnostics) {
    GameRecords records;
    const std::array<diagnostics::Sink*, 1> kSinks = {&records};
    diagnostics::Router router{diagnostics::RouterSettings{}, kSinks};
    play("ledger.game", 3, [](world::World&) {}, router.emitter());
    // Each tick a page and a printed line; the third tick's warning between.
    const std::vector<std::string> kExpected = {
        "a page turned", "turned", "a page turned", "turned", "a page turned", "the third page", "turned"};
    RAWFRAME_EXPECT(records.texts == kExpected);
}

RAWFRAME_TEST(ASystemLearnsWhatCameAndWent) {
    play("relics.game", 6, [](world::World& world) {
        struct Keeper {
            std::uint32_t added;
            std::uint32_t removed;
            std::uint32_t removedSum;
            std::uint32_t destroyed;
        };
        const auto kKeeper = schema::ComponentTypeId::fromText("f3b74d26-91e5-4c0a-b7d8-2e6a1c9f4053");
        const auto kHeld = holding(world, kKeeper);
        RAWFRAME_EXPECT(kHeld.size() == 1);
        if (kHeld.size() != 1) {
            return;
        }
        const Keeper* const kSeen = valueOf<Keeper>(world, kHeld[0], kKeeper);
        // Changes reach the keeper the tick after their barrier. Its first
        // run is given the two gems spawned before it; then each tick's
        // gem one tick on: seven added by the sixth run. The gems of two and
        // four lost their gems and the gem of three was destroyed, which
        // removed its gem too: three removed, holding 2 + 3 + 4, and one
        // destroyed. The gem of six was removed on the last tick, after
        // the keeper ran.
        RAWFRAME_EXPECT(kSeen != nullptr && kSeen->added == 7 && kSeen->removed == 3 && kSeen->removedSum == 9 &&
                        kSeen->destroyed == 1);
        // What every reader has read is let go: nothing is held past the
        // keeper's last run but the last tick's barrier.
        RAWFRAME_EXPECT(world.lifecycle().readers().size() == 1 &&
                        world.lifecycle().unread("relics.watch").size() == world.lifecycle().changes().size());
    });
}

RAWFRAME_TEST(APredictorLendsItsStaticBodiesWhileItLives) {
    // The towers game predicted, over a player that presses: a predictor
    // with 3D physics lends a client its level's static bodies, the floor
    // as twelve triangles over an entity of its own World, from when it is
    // made until it ends.
    std::string game = readText(std::string{RAWFRAME_WORLD_KEST_GAMES} + "towers.game");
    game += "component 6c1f0e2a-9b47-4d35-a8e1-3f5b7c9d2e64 towers.press Probe\n"
            "player towers.press\n"
            "input towers.press\n";
    const std::string kProgram = readText(std::string{RAWFRAME_WORLD_KEST_GAMES} + "towers.kest");
    const auto kFiles =
        world_kest::GameFiles::fromHeld("towers.game", {{"towers.game", game}, {"towers.kest", kProgram}});
    RAWFRAME_EXPECT(kFiles.has_value());
    if (!kFiles.has_value()) {
        return;
    }
    const auto kCompiled = kFiles->compile("towers.kest", {});
    RAWFRAME_EXPECT(kCompiled.has_value());
    if (!kCompiled.has_value()) {
        return;
    }
    const world_kest::GameDescription& kGame = kFiles->description();
    std::vector<schema::ComponentDescriptor> descriptors;
    std::vector<kest::TypeLayout> layouts;
    for (const world_kest::GameComponent& component : kGame.components) {
        const auto kLayout = world_kest::componentLayout(kGame, **kCompiled, component);
        RAWFRAME_EXPECT(kLayout.has_value());
        if (!kLayout.has_value()) {
            return;
        }
        layouts.push_back(*kLayout);
        descriptors.push_back({.id = component.id,
                               .name = component.name,
                               .size = kLayout->size,
                               .alignment = kLayout->alignment,
                               .plainData = true});
    }
    // The level as a client's plan has it: the static spawns' values.
    const world_kest::GameScenes kScenes{kGame, layouts};
    std::vector<world_kest::SpawnValues> level;
    for (const world_kest::GameSpawn& spawn : kGame.spawns) {
        const auto kValues = kScenes.spawnValues(spawn);
        RAWFRAME_EXPECT(kValues.has_value());
        if (!kValues.has_value()) {
            return;
        }
        const auto kBody = std::ranges::find(
            *kValues, physics3d::Body3D::kComponentTypeId, &world_kest::SpawnValues::value_type::first);
        if (kBody != kValues->end() &&
            std::to_integer<std::uint8_t>(kBody->second[offsetof(physics3d::Body3D, motion)]) ==
                static_cast<std::uint8_t>(physics::Motion::Static)) {
            level.push_back(*kValues);
        }
    }
    RAWFRAME_EXPECT(level.size() == 1);

    const auto kStatics = std::make_shared<world_kest::PredictedStatics>();
    const auto kPredict = [&] {
        return world_kest::makePredictor(
            world_kest::PredictorSettings{.program = *kCompiled,
                                          .game = &kGame,
                                          .descriptors = descriptors,
                                          .limits = {.heapBytes = std::size_t{1} << 20U, .fuelPerCall = 100'000},
                                          .physics3d = world_kest::physics3dSettingsOf(kGame, *kFiles),
                                          .level = level,
                                          .statics = kStatics});
    };
    RAWFRAME_EXPECT(kStatics->source().geometry == nullptr && kStatics->source().world == nullptr);
    {
        auto predictor = kPredict();
        RAWFRAME_EXPECT(predictor.has_value());
        if (!predictor.has_value()) {
            return;
        }
        const world_kest::StaticsView kView = kStatics->source();
        RAWFRAME_EXPECT(kView.geometry != nullptr && kView.world != nullptr);
        if (kView.geometry == nullptr || kView.world == nullptr) {
            return;
        }
        const std::array<std::byte, sizeof(double) * 2> kNoPress{};
        RAWFRAME_EXPECT((*predictor)->step(kNoPress, world::TickIndex{1}).has_value());
        physics3d::StaticGeometry geometry;
        kView.geometry->staticGeometry(geometry);
        RAWFRAME_EXPECT(geometry.shapes.size() == 1 && geometry.indices.size() == 36);
        RAWFRAME_EXPECT(!geometry.shapes.empty() && kView.world->alive(geometry.shapes[0].entity));
        RAWFRAME_EXPECT(kView.geometry->staticRevision() != 0);
    }
    RAWFRAME_EXPECT(kStatics->source().geometry == nullptr && kStatics->source().world == nullptr);
}
