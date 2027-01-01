// Games with animators: an `animator` line's graph read beside the
// description, its clip and skeleton found by their sidecars, its parameter
// bound to the game's component by name, and entities played by the
// World's animation, all of them in a client's World and only the
// simulation's on a dedicated server. A program reads their bones and
// events through rawframe.animation's doors, which answer nothing past the
// bones and events there are. A sequence starts an animator on the entity
// it casts and fires its events for the program.

#include "game_harness.h"
#include "rawframe/animation/clip.h"
#include "rawframe/animation/graph.h"
#include "rawframe/animation/mask.h"
#include "rawframe/animation/skeleton.h"
#include "rawframe/animation/springs.h"
#include "rawframe/animation/variant.h"
#include "rawframe/test/executors.h"
#include "rawframe/test/files.h"
#include "rawframe/test/scratch.h"
#include "rawframe/test/test.h"
#include "rawframe/world/column_query.h"
#include "rawframe/world_animation/components.h"
#include "rawframe/world_animation/registrar.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::game_test;

namespace {

constexpr base::Bits128 kSkeletonId{0, 0xa1};
constexpr base::Bits128 kSwingId{0, 0xa2};
constexpr base::Bits128 kGraphId{0, 0xa3};
constexpr base::Bits128 kHeldId{0, 0xa4};
constexpr base::Bits128 kRoot{1, 1};
constexpr std::uint64_t kTick = 0x6b1d2e3f40516273ULL;
constexpr std::uint64_t kCut = 67;

std::string sidecar(base::Bits128 id) {
    std::array<char, base::kBits128HexDigits> digits{};
    base::formatBits128Hex(id, digits);
    return "{\n  \"schema\": 1,\n  \"resourceId\": \"" + std::string{digits.data(), digits.size()} +
           "\",\n  \"importer\": \"rawframe.animation\"\n}\n";
}

/// A game in a directory of its own: a pendulum's swing, one second long,
/// that reaches a meter along x at three quarters and ticks at its middle,
/// played at the speed its entity's gait says (tests/game/swing.kest, its
/// speed field declared as `speed`), a dedicated server posing only the
/// bones its `held` mask holds.
std::filesystem::path writeGame(std::string_view name, std::string_view speed) {
    using namespace animation;
    const std::filesystem::path kDirectory = test::scratchDirectory(name);
    std::filesystem::remove_all(kDirectory);
    std::filesystem::create_directories(kDirectory);
    const Skeleton kRig{.bones = {Bone{.target = kRoot, .name = "root", .parent = std::nullopt, .bind = {}}}};
    const Clip kSwing{
        .skeleton = kSkeletonId,
        .duration = 1.0,
        .loop = Loop::Loop,
        .tracks = {Track{.bone = kRoot, .keys = {Key{.value = {}}, Key{.time = 0.75, .value = {1, 0, 0}}}}},
        .events = {ClipEvent{.event = kCut, .name = "cut", .time = 0.25, .until = 0.75},
                   ClipEvent{.event = kTick, .name = "tick", .time = 0.5}}};
    const Graph kGraph{.parameters = {Parameter{.name = "speed", .id = 1, .type = ParameterType::Float}},
                       .nodes = {GraphNode{.id = 1, .node = ClipNode{.clip = kSwingId, .speed = ParameterRef{1}}},
                                 GraphNode{.id = 2, .node = OutputNode{.pose = {.node = 1}}}},
                       .presentation = {}};
    // The documents where the sidecars say, in a directory of their own.
    std::filesystem::create_directories(kDirectory / "rig");
    writeText(kDirectory / "rig" / "pendulum.rfanim", *writeSkeleton(kRig));
    writeText(kDirectory / "rig" / "pendulum.rfanim.rfmeta", sidecar(kSkeletonId));
    writeText(kDirectory / "rig" / "swing.rfanim", *writeClip(kSwing));
    writeText(kDirectory / "rig" / "swing.rfanim.rfmeta", sidecar(kSwingId));
    writeText(kDirectory / "rig" / "held.rfanim", *writeMask(Mask{.skeleton = kSkeletonId, .chains = {{kRoot}}}));
    writeText(kDirectory / "rig" / "held.rfanim.rfmeta", sidecar(kHeldId));
    writeText(kDirectory / "swinging.rfanim", *writeGraph(kGraph));
    writeText(kDirectory / "swinging.rfanim.rfmeta", sidecar(kGraphId));
    std::string program = readText(std::filesystem::path{RAWFRAME_WORLD_KEST_GAMES} / "swing.kest");
    program.replace(program.find("speed: f32"), 10, speed);
    writeText(kDirectory / "swing.kest", program);
    writeText(kDirectory / "swing.game",
              "program swing.kest\n"
              "component 1c0ffee0-0000-4000-8000-00000000a001 swing.gait Gait\n"
              "system swing.follow simulation follow write swing.gait entities after rawframe.animation.step\n"
              "animator 5a0000000000a001 swinging.rfanim parameters swing.gait subset "
              "000000000000000000000000000000a4\n"
              "spawn 1 swing.gait speed=1 rawframe.animation.animator graph=swinging.rfanim relevance=1\n"
              "spawn 1 swing.gait speed=1 rawframe.animation.animator graph=swinging.rfanim relevance=0\n"
              "spawn 1 swing.gait speed=0 rawframe.animation.animator graph=swinging.rfanim relevance=1\n");
    return kDirectory;
}

const std::array<composition::RegistrarEntry, 4> kAnimated = {
    kRegistrars[0],
    kRegistrars[1],
    composition::RegistrarEntry{"world_animation", &world_animation::registerParticipants, world_animation::kScopes},
    composition::RegistrarEntry{"test", &registerWatcher, world_runtime::kScopes}};

/// swing.Gait as the program lays it out.
struct Gait {
    float speed = 0;
    double reach = 0;
    std::uint32_t ticks = 0;
    std::uint32_t edges = 0;
    std::uint32_t cuts = 0;
    std::uint32_t strays = 0;
};

// rawframe.sequence.Cast's bytes, as Kest lays them out.
struct SequenceCastSeen {
    world::EntityHandle player;
    std::uint32_t track = 0;
};

/// rawframe.sequence.Player as the program lays it out.
struct SequencePlayerSeen {
    std::uint64_t sequence = 0;
    double time = 0;
    bool playing = false;
    std::uint32_t events = 0;
};

/// One entity's animation after a run: the events its Animator said were
/// fired, summed over the steps, and its gait.
struct Played {
    std::uint64_t events = 0;
    Gait gait;
};

/// Each entity with a gait, in entity order, played for `ticks` ticks at 60 Hz in a
/// composition for `role`, `last` shown the World after the last; none
/// when the game does not start, and `refused` says what its refusal names.
std::optional<std::vector<Played>> play(const std::filesystem::path& game,
                                        composition::TargetRole role,
                                        int ticks,
                                        const std::function<void(world::World&)>& last = {},
                                        std::string* refused = nullptr) {
    std::vector<composition::Problem> problems;
    auto plan = composition::compose(
        composition::CompositionRequest{
            .registrars = kAnimated, .role = role, .shutdownBudget = execution::MonotonicDuration::fromSeconds(1)},
        problems);
    RAWFRAME_EXPECT(plan.has_value());
    const std::string kText = "kest.game = " + (game / "swing.game").string() +
                              "\nworld.tick_rate = 60\nworld.maximum_ticks_per_iteration = 1\n";
    const auto kConfiguration = composition::Configuration::parse(kText);
    execution::ManualClock clock;
    execution::CancellationScope root{clock};
    composition::Composition composition{*plan,
                                         composition::HostServices{.clock = &clock,
                                                                   .scope = &root,
                                                                   .cpu = &test::cpuExecutor(),
                                                                   .blockingIo = &test::blockingIoExecutor(),
                                                                   .configuration = &*kConfiguration}};
    if (const auto kStarted = composition.start(); !kStarted.has_value()) {
        for (const auto& field : kStarted.error().context()) {
            if (refused != nullptr) {
                *refused += std::string{field.key} + "=" + std::string{field.value} + " ";
            }
        }
        composition.stop();
        simulation = nullptr;
        return std::nullopt;
    }
    std::vector<Played> played;
    for (int tick = 0; tick < ticks; ++tick) {
        clock.advance(execution::MonotonicDuration{16'666'667});
        composition.runHostPhase(
            composition::HostPhase::RunWorlds,
            composition::HostFrame{.iteration = static_cast<std::uint64_t>(tick), .now = clock.now()});
        world::World& world = *simulation->world();
        if (tick + 1 == ticks && last) {
            last(world);
        }
        const auto kGait =
            world.registry().find(schema::ComponentTypeId::fromText("1c0ffee0-0000-4000-8000-00000000a001"));
        if (!kGait.has_value()) {
            continue;
        }
        const auto kAnimator = world.registry().find(world_animation::Animator::kComponentTypeId);
        const std::array<world::ColumnTerm, 2> kTerms = {world::ColumnTerm{*kAnimator, world::Access::Read},
                                                         world::ColumnTerm{*kGait, world::Access::Read}};
        std::vector<std::pair<world::EntityHandle, Played>> now;
        world::ColumnQuery::resolve(kTerms, world.registry())
            ->forEachChunk(world, [&now](const world::ColumnChunk& chunk) {
                for (std::size_t row = 0; row < chunk.entities.size(); ++row) {
                    Played each;
                    world_animation::Animator animator;
                    std::memcpy(&animator, chunk.columns[0] + (row * sizeof animator), sizeof animator);
                    std::memcpy(&each.gait, chunk.columns[1] + (row * sizeof each.gait), sizeof each.gait);
                    each.events = animator.events;
                    now.emplace_back(chunk.entities[row], each);
                }
            });
        std::ranges::sort(now, {}, &std::pair<world::EntityHandle, Played>::first);
        played.resize(now.size());
        for (std::size_t at = 0; at < now.size(); ++at) {
            played[at] = Played{.events = played[at].events + now[at].second.events, .gait = now[at].second.gait};
        }
    }
    composition.stop();
    simulation = nullptr;
    return played;
}

} // namespace

RAWFRAME_TEST(AGameAnimatesItsEntities) {
    const std::filesystem::path kGame = writeGame("animated", "speed: f32");
    // Half a second: the swing at full speed is two thirds of the way to
    // its reach and has not ticked; the one at rest is where it started.
    const auto kHalf = play(kGame, composition::TargetRole::Client, 30);
    RAWFRAME_EXPECT(kHalf.has_value() && kHalf->size() == 3);
    if (kHalf.has_value() && kHalf->size() == 3) {
        RAWFRAME_EXPECT(std::abs((*kHalf)[0].gait.reach - (2.0 / 3.0)) < 1e-9 && (*kHalf)[0].gait.ticks == 0);
        RAWFRAME_EXPECT((*kHalf)[2].gait.reach == 0);
    }
    // Three seconds: the swing at full speed ticks at 0.5, 1.5, and 2.5, and
    // cuts from a quarter before each to a quarter after, half of the time,
    // and the program saw each; the one at rest never gets there.
    const auto kClient = play(kGame, composition::TargetRole::Client, 180);
    RAWFRAME_EXPECT(kClient.has_value() && kClient->size() == 3);
    if (kClient.has_value() && kClient->size() == 3) {
        for (const std::uint64_t kSeen : {0, 1, 2}) {
            const Played& each = (*kClient)[kSeen];
            RAWFRAME_EXPECT(each.events == (kSeen < 2 ? 9U : 0U) && each.gait.ticks * 3 == each.events);
            RAWFRAME_EXPECT(each.gait.edges * 3 == each.events * 2 &&
                            std::abs(static_cast<int>(each.gait.cuts) - static_cast<int>(each.events * 10)) <= 3);
            RAWFRAME_EXPECT(each.gait.strays == 0);
        }
    }
    // A dedicated server plays only the simulation's animators; the other
    // has no pose to ask about.
    const auto kServer = play(kGame, composition::TargetRole::DedicatedServer, 180);
    RAWFRAME_EXPECT(kServer.has_value() && kServer->size() == 3);
    if (kServer.has_value() && kServer->size() == 3) {
        RAWFRAME_EXPECT((*kServer)[0].events == 9 && (*kServer)[1].events == 0 && (*kServer)[2].events == 0);
        RAWFRAME_EXPECT((*kServer)[1].gait.reach == 0 && (*kServer)[1].gait.ticks == 0);
        RAWFRAME_EXPECT((*kServer)[0].gait.strays == 0 && (*kServer)[1].gait.strays == 0);
    }
    std::filesystem::remove_all(kGame);
}

RAWFRAME_TEST(AnAnimatorsParametersAreItsComponentsFields) {
    // A parameter with no field of its name, or one of another type, and the
    // game does not start.
    for (const std::string_view kSpeed : {"pace: f32", "speed: i32"}) {
        const std::filesystem::path kGame = writeGame("misanimated", kSpeed);
        RAWFRAME_EXPECT(!play(kGame, composition::TargetRole::Client, 1).has_value());
        std::filesystem::remove_all(kGame);
    }
    // Nor without its clip beside it.
    const std::filesystem::path kGame = writeGame("unrigged", "speed: f32");
    std::filesystem::remove(kGame / "rig" / "swing.rfanim.rfmeta");
    RAWFRAME_EXPECT(!play(kGame, composition::TargetRole::Client, 1).has_value());
    std::filesystem::remove_all(kGame);
}

RAWFRAME_TEST(AProgramSendsAMachineToAStateByItsNumberOrAsAnEnumsCaseOfItsName) {
    // Away, drawn, and held, by transitions no condition of the game takes: one sword is
    // asked for, one by nobody.
    const std::filesystem::path kGame = writeGame("sent", "speed: f32");
    using namespace animation;
    const ParameterCondition kNever{.parameter = 9, .value = 99.0};
    const Graph kSword{
        .parameters = {Parameter{.name = "stance", .id = 9, .type = ParameterType::Int}},
        .nodes = {GraphNode{.id = 1, .node = ClipNode{.clip = kSwingId}},
                  GraphNode{.id = 3,
                            .node = StateMachineNode{.states = {State{.name = "away", .from = {.node = 1}},
                                                                State{.name = "drawn", .from = {.node = 1}},
                                                                State{.name = "held", .from = {.node = 1}}},
                                                     .entry = "away",
                                                     .target = 9,
                                                     .transitions = {Transition{.from = "away",
                                                                                .to = "drawn",
                                                                                .duration = 0.25,
                                                                                .conditions = {kNever}},
                                                                     Transition{
                                                                         .from = "drawn",
                                                                         .to = "held",
                                                                         .conditions = {kNever, PhaseCondition{0.5}}},
                                                                     Transition{.from = "held",
                                                                                .to = "away",
                                                                                .conditions = {kNever}}}}},
                  GraphNode{.id = 4, .node = OutputNode{.pose = {.node = 3}}}},
        .presentation = {}};
    writeText(kGame / "sword.rfanim", *writeGraph(kSword));
    writeText(kGame / "sword.rfanim.rfmeta", sidecar({0, 0xa6}));
    // The game with the program's `stance` of `type`, one arm's spawned as `held`.
    const auto kWrite = [&kGame](std::string_view type, std::string_view held) {
        std::string program = readText(std::filesystem::path{RAWFRAME_WORLD_KEST_GAMES} / "sword.kest");
        program.replace(program.find("stance: u32"), 11, "stance: " + std::string{type});
        writeText(kGame / "sword.kest", program);
        writeText(kGame / "swing.game",
                  "program sword.kest\n"
                  "component 1c0ffee0-0000-4000-8000-00000000a002 sword.arms Arms\n"
                  "system sword.watch simulation watch write sword.arms entities after rawframe.animation.step\n"
                  "animator 5a0000000000a002 sword.rfanim parameters sword.arms\n"
                  "spawn 1 sword.arms stance=" +
                      std::string{held} +
                      " rawframe.animation.animator graph=sword.rfanim relevance=1\n"
                      "spawn 1 sword.arms rawframe.animation.animator graph=sword.rfanim relevance=1\n");
    };
    /// sword.Arms as the program lays it out.
    struct Arms {
        std::uint32_t stance = 0;
        std::uint32_t at = 0;
        std::uint32_t ready = 0;
    };
    // By the number, and by the case, whose place among the enum's is not the state's.
    for (const auto& [kType, kHeld, kStance] :
         {std::tuple<std::string_view, std::string_view, std::uint32_t>{"u32", "3", 3}, {"Stance", "held", 1}}) {
        kWrite(kType, kHeld);
        std::vector<Arms> arms;
        const auto kPlayed = play(kGame, composition::TargetRole::DedicatedServer, 60, [&arms](world::World& world) {
            const auto kComponent =
                world.registry().find(schema::ComponentTypeId::fromText("1c0ffee0-0000-4000-8000-00000000a002"));
            const std::array<world::ColumnTerm, 1> kTerms = {world::ColumnTerm{*kComponent, world::Access::Read}};
            world::ColumnQuery::resolve(kTerms, world.registry())
                ->forEachChunk(world, [&arms](const world::ColumnChunk& chunk) {
                    for (std::size_t row = 0; row < chunk.entities.size(); ++row) {
                        std::memcpy(&arms.emplace_back(), chunk.columns[0] + (row * sizeof(Arms)), sizeof(Arms));
                    }
                });
        });
        RAWFRAME_EXPECT(kPlayed.has_value() && arms.size() == 2);
        if (arms.size() == 2) {
            std::ranges::sort(arms, std::ranges::greater{}, &Arms::stance);
            RAWFRAME_EXPECT(arms[0].stance == kStance && arms[0].at == 3 && arms[0].ready > 0);
            // Nobody asked, by a field left as it began: it stands where the machine enters.
            RAWFRAME_EXPECT(arms[1].stance == 0 && arms[1].at == 1 && arms[1].ready == 0);
        }
    }
    // A case of no state's name, which is not the first.
    std::string program = readText(kGame / "sword.kest");
    program.replace(program.find("    held\n"), 9, "    hold\n");
    writeText(kGame / "sword.kest", program);
    std::string game = readText(kGame / "swing.game");
    game.replace(game.find("stance=held"), 11, "stance=hold");
    writeText(kGame / "swing.game", game);
    std::string said;
    RAWFRAME_EXPECT(!play(kGame, composition::TargetRole::Client, 1, {}, &said).has_value());
    std::printf("%s\n", said.c_str());
    RAWFRAME_EXPECT(
        said.contains("case=hold node=0000000000000003 names=away, drawn, held field=stance graph=sword.rfanim "));
    std::filesystem::remove_all(kGame);
}

RAWFRAME_TEST(AGamesRefusedClipIsNamedByItsPath) {
    const std::filesystem::path kGame = writeGame("astray", "speed: f32");
    const std::filesystem::path kClip = kGame / "rig" / "swing.rfanim";
    // One that animates a bone its skeleton lacks, then one that does not read.
    animation::Clip astray = test::needed(animation::readClip(readText(kClip)), "the swing's clip");
    astray.tracks[0].bone = base::Bits128{9, 9};
    writeText(kClip, *animation::writeClip(astray));
    std::string said;
    RAWFRAME_EXPECT(!play(kGame, composition::TargetRole::Client, 1, {}, &said).has_value());
    std::printf("%s\n", said.c_str());
    RAWFRAME_EXPECT(said.contains("path=rig/swing.rfanim ") && said.contains("node=0000000000000001 ") &&
                    said.contains("graph=swinging.rfanim "));
    std::string text = readText(kClip);
    text.replace(text.find("\"duration\""), 10, "\"durable\"");
    writeText(kClip, text);
    said.clear();
    RAWFRAME_EXPECT(!play(kGame, composition::TargetRole::Client, 1, {}, &said).has_value());
    std::printf("%s\n", said.c_str());
    RAWFRAME_EXPECT(said.contains("path=rig/swing.rfanim ") && said.contains("graph=swinging.rfanim "));
    // One that is not there: no path to tell, so what names it.
    std::filesystem::remove(kClip);
    std::filesystem::remove(kGame / "rig" / "swing.rfanim.rfmeta");
    said.clear();
    RAWFRAME_EXPECT(!play(kGame, composition::TargetRole::Client, 1, {}, &said).has_value());
    std::printf("%s\n", said.c_str());
    RAWFRAME_EXPECT(said.contains("document=000000000000000000000000000000a2 node=0000000000000001 "
                                  "graph=swinging.rfanim ") &&
                    !said.contains("path="));
    std::filesystem::remove_all(kGame);
}

RAWFRAME_TEST(AGamesRefusedSkeletonIsNamedByItsPath) {
    const std::filesystem::path kGame = writeGame("boneless", "speed: f32");
    const std::filesystem::path kSkeleton = kGame / "rig" / "pendulum.rfanim";
    std::string text = readText(kSkeleton);
    text.replace(text.find("\"rotation\""), 10, "\"rotated\"");
    writeText(kSkeleton, text);
    std::string said;
    RAWFRAME_EXPECT(!play(kGame, composition::TargetRole::Client, 1, {}, &said).has_value());
    std::printf("%s\n", said.c_str());
    RAWFRAME_EXPECT(said.contains("path=rig/pendulum.rfanim ") && said.contains("graph=swinging.rfanim "));
    std::filesystem::remove_all(kGame);
}

RAWFRAME_TEST(AGamesSpringsAreReadByTheGraphThatHangsThem) {
    const std::filesystem::path kGame = writeGame("hung", "speed: f32");
    constexpr base::Bits128 kHairId{0, 0xa6};
    const std::filesystem::path kHair = kGame / "rig" / "hair.rfanim";
    auto graph = animation::readGraph(readText(kGame / "swinging.rfanim"));
    auto rig = animation::readSkeleton(readText(kGame / "rig" / "pendulum.rfanim"));
    RAWFRAME_EXPECT(graph.has_value() && rig.has_value());
    if (!graph.has_value() || !rig.has_value()) {
        return;
    }
    rig->bones.push_back({.target = {3, 1}, .name = "hair", .parent = animation::BoneIndex{0}, .bind = {}});
    rig->bones.push_back({.target = {3, 2}, .name = "tip", .parent = animation::BoneIndex{1}, .bind = {}});
    graph->modifiers = {animation::Modifier{.stage = animation::SpringStage{.springs = kHairId}}};
    writeText(kGame / "rig" / "pendulum.rfanim", *animation::writeSkeleton(*rig));
    writeText(kGame / "swinging.rfanim", *animation::writeGraph(*graph));
    const auto kPlays = [&kGame](std::string& said) {
        return play(kGame, composition::TargetRole::Client, 1, {}, &said).has_value();
    };
    // Named and not there, then of a bone the skeleton lacks, then as they ought to be.
    std::string said;
    RAWFRAME_EXPECT(!kPlays(said) && said.contains("graph=swinging.rfanim "));
    writeText(kHair.string() + ".rfmeta", sidecar(kHairId));
    const auto kWrite = [&kHair](base::Bits128 end) {
        writeText(kHair, *animation::writeSprings({.skeleton = kSkeletonId, .chains = {{.bones = {{3, 1}, end}}}}));
    };
    kWrite({9, 9});
    said.clear();
    RAWFRAME_EXPECT(!kPlays(said) && said.contains("graph=swinging.rfanim "));
    kWrite({3, 2});
    RAWFRAME_EXPECT(kPlays(said));
    std::filesystem::remove_all(kGame);
}

RAWFRAME_TEST(AnAnimatorMayPlayAVariantOfAGraph) {
    // The swing that rests, of a variant whose clip stands a quarter out: no other says so.
    const std::filesystem::path kGame = writeGame("varied", "speed: f32");
    const base::Bits128 kStillId{0, 0xa5};
    animation::Clip still =
        test::needed(animation::readClip(readText(kGame / "rig" / "swing.rfanim")), "the swing's clip");
    still.tracks[0].keys = {animation::Key{.value = {0.25, 0, 0}}};
    writeText(kGame / "rig" / "still.rfanim", *animation::writeClip(still));
    writeText(kGame / "rig" / "still.rfanim.rfmeta", sidecar(kStillId));
    const auto kVary = [&kGame, kStillId](std::string_view graph, std::uint64_t node) {
        writeText(kGame / "rig" / "standing.rfanim",
                  *animation::writeVariant({.graph = std::string{graph}, .clips = {{node, kStillId}}}));
    };
    kVary("../swinging.rfanim", 1);
    std::string game = readText(kGame / "swing.game");
    const std::string kRests = "speed=0 rawframe.animation.animator graph=swinging.rfanim";
    game.replace(game.find(kRests), kRests.size(), "speed=0 rawframe.animation.animator graph=rig/standing.rfanim");
    game.insert(game.find("spawn 1"), "animator 5a0000000000a002 rig/standing.rfanim parameters swing.gait\n");
    writeText(kGame / "swing.game", game);
    const auto kHalf = play(kGame, composition::TargetRole::Client, 30);
    RAWFRAME_EXPECT(kHalf.has_value() && kHalf->size() == 3 && (*kHalf)[2].gait.reach == 0.25 &&
                    std::abs((*kHalf)[0].gait.reach - (2.0 / 3.0)) < 1e-9);
    // Not of a node the graph has no clip at, of itself, or of what lies outside the game.
    for (const auto& [kGraph, kNode] : {std::pair<std::string_view, std::uint64_t>{"../swinging.rfanim", 2},
                                        {"standing.rfanim", 1},
                                        {"../../swinging.rfanim", 1}}) {
        kVary(kGraph, kNode);
        RAWFRAME_EXPECT(!play(kGame, composition::TargetRole::Client, 1).has_value());
    }
    std::filesystem::remove_all(kGame);
}

RAWFRAME_TEST(AnAnimatorsSubsetIsAMaskOfItsSkeleton) {
    const std::filesystem::path kGame = writeGame("subset", "speed: f32");
    const std::string kDescription = readText(kGame / "swing.game");
    const std::string kLine = "parameters swing.gait subset 000000000000000000000000000000a4";
    // Options out of their order, one twice, a subset of no identity, and
    // a word past them: the game does not start.
    for (const std::string_view kWritten : {"subset 000000000000000000000000000000a4 parameters swing.gait",
                                            "parameters swing.gait subset 000000000000000000000000000000a4 subset "
                                            "000000000000000000000000000000a4",
                                            "parameters swing.gait subset 00000000000000000000000000000000",
                                            "parameters swing.gait subset a4",
                                            "parameters swing.gait subset 000000000000000000000000000000a4 held"}) {
        std::string written = kDescription;
        written.replace(written.find(kLine), kLine.size(), kWritten);
        writeText(kGame / "swing.game", written);
        RAWFRAME_EXPECT(!play(kGame, composition::TargetRole::DedicatedServer, 1).has_value());
    }
    writeText(kGame / "swing.game", kDescription);
    RAWFRAME_EXPECT(play(kGame, composition::TargetRole::DedicatedServer, 1).has_value());
    // Nor with a mask of another skeleton, or none where it names.
    const std::string kHeld = readText(kGame / "rig" / "held.rfanim");
    writeText(kGame / "rig" / "held.rfanim",
              *animation::writeMask(animation::Mask{.skeleton = kSwingId, .chains = {{kRoot}}}));
    RAWFRAME_EXPECT(!play(kGame, composition::TargetRole::DedicatedServer, 1).has_value());
    writeText(kGame / "rig" / "held.rfanim", kHeld);
    std::filesystem::remove(kGame / "rig" / "held.rfanim.rfmeta");
    RAWFRAME_EXPECT(!play(kGame, composition::TargetRole::DedicatedServer, 1).has_value());
    std::filesystem::remove_all(kGame);
}

RAWFRAME_TEST(AGamesRootMotionMovesItsEntityNotItsPose) {
    // The pendulum's root taking its x as root motion, and a fourth swing
    // asking for it: two thirds of a second in, that swing has ticked as
    // the others have, but its bone is where its entity is, while theirs
    // reach eight ninths of a meter.
    const std::filesystem::path kGame = writeGame("rooted", "speed: f32");
    animation::Skeleton rig =
        test::needed(animation::readSkeleton(readText(kGame / "rig" / "pendulum.rfanim")), "the swing's skeleton");
    rig.rootMotion = animation::RootMotionSource{.translation = {true, false, false}};
    writeText(kGame / "rig" / "pendulum.rfanim", *animation::writeSkeleton(rig));
    writeText(kGame / "swing.game",
              readText(kGame / "swing.game") +
                  "spawn 1 swing.gait speed=1 rawframe.animation.animator graph=swinging.rfanim relevance=1 "
                  "rawframe.animation.root_motion\n");
    const auto kPlayed = play(kGame, composition::TargetRole::Client, 40);
    RAWFRAME_EXPECT(kPlayed.has_value() && kPlayed->size() == 4);
    if (kPlayed.has_value() && kPlayed->size() == 4) {
        RAWFRAME_EXPECT(std::abs((*kPlayed)[0].gait.reach - (8.0 / 9.0)) < 1e-9 && (*kPlayed)[0].gait.ticks == 1);
        RAWFRAME_EXPECT((*kPlayed)[3].gait.reach == 0.0 && (*kPlayed)[3].gait.ticks == 1);
    }
    std::filesystem::remove_all(kGame);
}

RAWFRAME_TEST(AGamesClipsAnimateItsComponentsFields) {
    // The swing's clip also steps the gait's strays to seven at a quarter
    // second: half a second in, each swing playing has it, and the one at
    // rest has not reached it.
    const std::filesystem::path kGame = writeGame("tallied", "speed: f32");
    const auto kWithField = [&kGame](std::string_view field, animation::Channel channel) {
        animation::Clip swing =
            test::needed(animation::readClip(readText(kGame / "rig" / "swing.rfanim")), "the swing's clip");
        swing.tracks.push_back(animation::Track{
            .channel = channel,
            .keys = {animation::Key{.value = {}, .interpolation = animation::Interpolation::Step},
                     animation::Key{
                         .time = 0.25, .value = {7, 0, 0, 0}, .interpolation = animation::Interpolation::Step}},
            .property = animation::PropertyBinding{
                .component = schema::ComponentTypeId::fromText("1c0ffee0-0000-4000-8000-00000000a001").value,
                .field = std::string{field}}});
        writeText(kGame / "rig" / "swing.rfanim", *animation::writeClip(swing));
    };
    const std::string kSwing = readText(kGame / "rig" / "swing.rfanim");
    kWithField("strays", animation::Channel::Discrete);
    const auto kPlayed = play(kGame, composition::TargetRole::Client, 30);
    RAWFRAME_EXPECT(kPlayed.has_value() && kPlayed->size() == 3);
    if (kPlayed.has_value() && kPlayed->size() == 3) {
        RAWFRAME_EXPECT((*kPlayed)[0].gait.strays == 7 && (*kPlayed)[1].gait.strays == 7);
        RAWFRAME_EXPECT((*kPlayed)[2].gait.strays == 0);
    }
    // A field the component lacks, or one of a kind the track cannot play,
    // and the game does not start.
    for (const auto& [kField, kChannel] : std::vector<std::pair<std::string_view, animation::Channel>>{
             {"stray", animation::Channel::Discrete}, {"reach", animation::Channel::Discrete}}) {
        writeText(kGame / "rig" / "swing.rfanim", kSwing);
        kWithField(kField, kChannel);
        RAWFRAME_EXPECT(!play(kGame, composition::TargetRole::Client, 1).has_value());
    }
    std::filesystem::remove_all(kGame);
}

RAWFRAME_TEST(AGamesSequenceStartsItsAnimatorsAndFiresItsEvents) {
    // A sequence two seconds long: an opening event at a quarter second
    // and at one, and at a half its track's pendulum starts swinging. The
    // program casts the pendulum, still, on its first tick, and a bystander on
    // a track no key is of, and counts the events it reads.
    const std::filesystem::path kGame = writeGame("sequenced", "speed: f32");
    std::string program = readText(kGame / "swing.kest");
    program.replace(program.find("import rawframe.world\n"), 22, "import rawframe.sequence\nimport rawframe.world\n");
    writeText(kGame / "swing.kest",
              program +
                  "\n"
                  "struct Stage {\n    cast: bool\n    opened: u32\n}\n"
                  "extern fn Gait.insert(entity: world.Entity, value: Gait)\n"
                  "extern fn Animator.insert(entity: world.Entity, value: animation.Animator)\n"
                  "extern fn Cast.insert(entity: world.Entity, value: sequence.Cast)\n"
                  "fn stage(count: i32, stages: [Stage], players: [sequence.Player], entities: [world.Entity]) {\n"
                  "    let i = 0\n"
                  "    while i < count {\n"
                  "        if !stages[i].cast {\n"
                  "            let pendulum = world.create()\n"
                  "            Gait.insert(pendulum, Gait(f32(1.0), f64(0.0), u32(0), u32(0), u32(0), "
                  "u32(0)))\n"
                  "            Animator.insert(pendulum, animation.Animator(u64(0), animation.SIMULATION, "
                  "u32(0), u64(0)))\n"
                  "            Cast.insert(pendulum, sequence.Cast(entities[i], u32(0)))\n"
                  "            let bystander = world.create()\n"
                  "            Animator.insert(bystander, animation.Animator(u64(0), animation.SIMULATION, "
                  "u32(0), u64(0)))\n"
                  "            Cast.insert(bystander, sequence.Cast(entities[i], u32(1)))\n"
                  "            stages[i].cast = true\n"
                  "        }\n"
                  "        let at = u32(0)\n"
                  "        while at < players[i].events {\n"
                  "            if sequence.event(entities[i], at).event == u64(1) {\n"
                  "                stages[i].opened = stages[i].opened + u32(1)\n"
                  "            }\n"
                  "            at = at + u32(1)\n"
                  "        }\n"
                  "        i = i + 1\n"
                  "    }\n"
                  "}\n");
    writeText(kGame / "opening.sequence",
              "sequence 1\nduration 2\ntrack pendulum\nevent 0.25 0000000000000001 opened\n"
              "play 0.5 pendulum 5a0000000000a001\nevent 1 0000000000000001 opened\n");
    writeText(kGame / "opening.sequence.rfmeta",
              "{\n  \"schema\": 1,\n  \"resourceId\": \"000000000000000000000000000000a5\",\n  \"importer\": "
              "\"rawframe.sequence\"\n}\n");
    writeText(kGame / "swing.game",
              readText(kGame / "swing.game") +
                  "component 1c0ffee0-0000-4000-8000-00000000a002 swing.stage Stage\n"
                  "component 1c0ffee0-0000-4000-8000-00000000a003 swing.player rawframe.sequence.Player\n"
                  "component 1c0ffee0-0000-4000-8000-00000000a004 swing.cast Cast\n"
                  "sequence 5e0000000000a001 opening.sequence\n"
                  "system swing.stage simulation stage write swing.stage read swing.player entities\n"
                  "spawn 1 swing.stage swing.player sequence=opening.sequence playing=true\n");
    // Two seconds and a sixth: both events read, the sequence at its end,
    // and the pendulum swinging since the half, so it ticked at one and at
    // two seconds, and its cut began twice and ended once.
    struct Staged {
        bool cast = false;
        std::uint32_t opened = 0;
    };
    Staged staged;
    std::optional<SequencePlayerSeen> seen;
    const auto kPlayed = play(kGame, composition::TargetRole::DedicatedServer, 130, [&](world::World& world) {
        const auto kStage =
            world.registry().find(schema::ComponentTypeId::fromText("1c0ffee0-0000-4000-8000-00000000a002"));
        const auto kPlayer =
            world.registry().find(schema::ComponentTypeId::fromText("1c0ffee0-0000-4000-8000-00000000a003"));
        const std::array<world::ColumnTerm, 2> kTerms = {world::ColumnTerm{*kStage, world::Access::Read},
                                                         world::ColumnTerm{*kPlayer, world::Access::Read}};
        world::ColumnQuery::resolve(kTerms, world.registry())
            ->forEachChunk(world, [&](const world::ColumnChunk& chunk) {
                std::memcpy(&staged, chunk.columns[0], sizeof staged);
                SequencePlayerSeen player;
                std::memcpy(&player, chunk.columns[1], sizeof player);
                seen = player;
            });
    });
    RAWFRAME_EXPECT(kPlayed.has_value() && kPlayed->size() == 4);
    RAWFRAME_EXPECT(staged.cast && staged.opened == 2);
    RAWFRAME_EXPECT(seen.has_value() && seen->sequence == 0x5e0000000000a001ULL && !seen->playing && seen->time == 2);
    if (kPlayed.has_value() && kPlayed->size() == 4) {
        RAWFRAME_EXPECT((*kPlayed)[3].events == 5 && (*kPlayed)[3].gait.ticks == 2);
    }
    // The pendulum's key, at the thirtieth tick, leaves the bystander's
    // animator unwritten, so replication lets it sleep.
    const auto kVersionAfter = [&kGame](int ticks) {
        std::uint64_t version = 0;
        static_cast<void>(play(kGame, composition::TargetRole::DedicatedServer, ticks, [&](world::World& world) {
            const auto kCast =
                world.registry().find(schema::ComponentTypeId::fromText("1c0ffee0-0000-4000-8000-00000000a004"));
            const auto kAnimator = world.registry().find(world_animation::Animator::kComponentTypeId);
            const std::array<world::ColumnTerm, 1> kAnimators = {world::ColumnTerm{*kAnimator, world::Access::Read}};
            world::ColumnQuery::resolve(kAnimators, world.registry())
                ->forEachChunk(world, [&](const world::ColumnChunk& chunk) {
                    const auto* const kOf =
                        static_cast<const SequenceCastSeen*>(world.getErased(chunk.entities[0], *kCast));
                    version = kOf != nullptr && kOf->track == 1 ? chunk.version(0) : version;
                });
        }));
        return version;
    };
    RAWFRAME_EXPECT(kVersionAfter(20) != 0 && kVersionAfter(20) == kVersionAfter(60));
    // A sequence without its sidecar, and the game does not start.
    std::filesystem::remove(kGame / "opening.sequence.rfmeta");
    RAWFRAME_EXPECT(!play(kGame, composition::TargetRole::DedicatedServer, 1).has_value());
    std::filesystem::remove_all(kGame);
}
