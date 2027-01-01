// Animation in the World: instances following their entities' Animators,
// parameters taken from the game's component, poses in model space,
// events counted, a server playing only what is relevant, and a World no
// schedule steps played as one that does.

#include "rawframe/test/test.h"
#include "rawframe/world/column_query.h"
#include "rawframe/world/schedule.h"
#include "rawframe/world/world.h"
#include "rawframe/world_animation/animation.h"
#include "rawframe/world_animation/errors.h"
#include "rawframe/world_animation/figures.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <optional>
#include <vector>

using namespace rawframe;
using namespace rawframe::world_animation;

namespace {

/// The game's parameter component: how much the character moves, whether
/// it is armed, and where it aims.
struct Stride {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("8d6f30c6-1287-473f-83c8-54e46fc912ce");
    static constexpr std::string_view kComponentName = "game.stride";

    float move = 0;
    std::uint8_t armed = 0;
    float aimX = 0;
    float aimY = 0;
};

constexpr base::Bits128 kSkeletonId{7, 7};
constexpr base::Bits128 kRoot{1, 1};
constexpr base::Bits128 kArm{1, 2};
constexpr base::Bits128 kIdleId{2, 1};
constexpr base::Bits128 kWalkId{2, 2};
constexpr std::uint64_t kLocomotion = 0x77;
constexpr std::uint64_t kFootstep = 0x5f3a0c2d9e81b746ULL;

bool near(double a, double b) {
    return std::abs(a - b) <= 1e-6;
}

animation::Skeleton rig() {
    return animation::Skeleton{
        .bones = {
            animation::Bone{.target = kRoot, .name = "root", .parent = std::nullopt, .bind = {}},
            animation::Bone{
                .target = kArm, .name = "arm", .parent = animation::BoneIndex{0}, .bind = {.translation = {1, 0, 0}}}}};
}

/// Idle at the origin; the walk two meters along x turned a quarter about
/// z, a step at each half second. The two by their weights, or on a `line` by `move`.
std::shared_ptr<const animation::CompiledGraph> locomotion(bool line = false) {
    using namespace animation;
    const double kHalf = std::sqrt(0.5);
    const auto kIdle = std::make_shared<const Clip>(
        Clip{.skeleton = kSkeletonId,
             .duration = 1.0,
             .loop = Loop::Loop,
             .tracks = {Track{.bone = kRoot, .channel = Channel::Translation, .keys = {Key{.value = {}}}}}});
    const auto kWalk = std::make_shared<const Clip>(Clip{
        .skeleton = kSkeletonId,
        .duration = 1.0,
        .loop = Loop::Loop,
        .tracks = {Track{.bone = kRoot, .channel = Channel::Translation, .keys = {Key{.value = {2, 0, 0}}}},
                   Track{.bone = kRoot, .channel = Channel::Rotation, .keys = {Key{.value = {0, 0, kHalf, kHalf}}}}},
        .events = {ClipEvent{.event = kFootstep, .name = "footstep", .time = 0.0},
                   ClipEvent{.event = kFootstep, .name = "footstep", .time = 0.5}}});
    Graph graph{.parameters = {Parameter{.name = "aim", .id = 1, .type = ParameterType::Vec2},
                               Parameter{.name = "armed", .id = 2, .type = ParameterType::Bool},
                               Parameter{.name = "move", .id = 3, .minimum = 0.0, .maximum = 1.0}},
                .nodes = {GraphNode{.id = 0x11, .node = ClipNode{.clip = kIdleId}},
                          GraphNode{.id = 0x12, .node = ClipNode{.clip = kWalkId}},
                          GraphNode{.id = 0x20,
                                    .node = BlendNode{.inputs = {BlendInput{.name = "idle", .from = {.node = 0x11}},
                                                                 BlendInput{.name = "walk",
                                                                            .from = {.node = 0x12},
                                                                            .weight = ParameterRef{3}}}}},
                          GraphNode{.id = 0x30, .node = OutputNode{.pose = {.node = 0x20}}}},
                .presentation = {}};
    if (line) {
        graph.nodes[2].node =
            BlendSpace1DNode{.position = ParameterRef{3},
                             .points = {BlendSpacePoint{.name = "idle", .from = {.node = 0x11}, .at = {0, 0}},
                                        BlendSpacePoint{.name = "walk", .from = {.node = 0x12}, .at = {1, 0}}}};
    }
    const std::vector<NamedClip> kClips{{kIdleId, kIdle}, {kWalkId, kWalk}};
    return *CompiledGraph::compile(graph, rig(), kSkeletonId, kClips);
}

AnimationSettings settings(bool simulationOnly = false) {
    return AnimationSettings{
        .animators = {AnimatorSettings{
            .id = kLocomotion,
            .graph = locomotion(),
            .parameters = Stride::kComponentTypeId,
            .fields = {ParameterField{.parameter = {2}, .offset = offsetof(Stride, move)},
                       ParameterField{
                           .parameter = {1}, .offset = offsetof(Stride, armed), .type = schema::FieldType::Bool},
                       ParameterField{.parameter = {0}, .offset = offsetof(Stride, aimX)},
                       ParameterField{.parameter = {0}, .lane = 1, .offset = offsetof(Stride, aimY)}}}},
        .simulationOnly = simulationOnly};
}

std::shared_ptr<const schema::SchemaRegistry> registry() {
    schema::RegistryBuilder builder;
    builder.add<Animator>().add<Stride>().add<RootMotion>();
    return *builder.freeze();
}

/// A World with animation, ticked at 60 Hz.
struct Stage {
    std::shared_ptr<const schema::SchemaRegistry> schema = registry();
    world::World world{schema};
    std::unique_ptr<WorldAnimation> animation;
    std::optional<world::Schedule> schedule;
    world::TickIndex tick;

    explicit Stage(AnimationSettings made = settings()) {
        animation = *WorldAnimation::create(std::move(made));
        std::vector<world::SystemDeclaration> declarations;
        RAWFRAME_EXPECT(animation->declareSystems(*schema, declarations).has_value());
        schedule.emplace(*world::Schedule::compile(declarations, *schema));
    }

    world::EntityHandle walker(float move, std::uint8_t relevance = 0) {
        const world::EntityHandle kEntity = *world.create();
        RAWFRAME_EXPECT(
            world.insert(kEntity, *schema->key<Animator>(), Animator{.graph = kLocomotion, .relevance = relevance})
                .has_value());
        RAWFRAME_EXPECT(world.insert(kEntity, *schema->key<Stride>(), Stride{.move = move}).has_value());
        return kEntity;
    }

    void run(int ticks) {
        for (int index = 0; index < ticks; ++index) {
            RAWFRAME_EXPECT(schedule->runTick(world, tick, *world::TickRate::of(60)).has_value());
        }
    }

    /// The version of the block of rows that holds the component of `entity`:
    /// another one once anything there was taken to be written.
    template <class Component> std::uint64_t version(world::EntityHandle entity) {
        std::uint64_t found = 0;
        const std::array<world::ColumnTerm, 1> kColumns{
            world::ColumnTerm{schema->key<Component>()->id, world::Access::Read}};
        world::ColumnQuery::resolve(kColumns, *schema)->forEachChunk(world, [&](const world::ColumnChunk& chunk) {
            const auto kRow =
                static_cast<std::size_t>(std::ranges::find(chunk.entities, entity) - chunk.entities.begin());
            found = kRow < chunk.entities.size() ? chunk.version(kRow / world::ColumnChunk::kBlockRows) : found;
        });
        return found;
    }
    Animator& animator(world::EntityHandle entity) {
        return *world.get(entity, *schema->key<Animator>());
    }
    Stride& stride(world::EntityHandle entity) {
        return *world.get(entity, *schema->key<Stride>());
    }
};

} // namespace

RAWFRAME_TEST(APoseFollowsTheGamesParameters) {
    Stage stage;
    const world::EntityHandle kWalker = stage.walker(1.0F);
    RAWFRAME_EXPECT(stage.animation->pose(kWalker) == nullptr);
    stage.run(1);
    const animation::Pose* pose = stage.animation->pose(kWalker);
    RAWFRAME_EXPECT(pose != nullptr && pose->size() == 2);
    if (pose == nullptr) {
        return;
    }
    // Each bone by its target, in the pose's order, for a skinned mesh's
    // joints.
    const std::span<const base::Bits128> kBones = stage.animation->bones(kWalker);
    RAWFRAME_EXPECT(kBones.size() == 2 && kBones[0] == kRoot && kBones[1] == kArm);
    RAWFRAME_EXPECT(stage.animation->bones(world::EntityHandle{}).empty());
    // Half idle, half walk: a meter along, an eighth turn; the arm a meter
    // out from the root along that turn.
    RAWFRAME_EXPECT(near(pose->standing(0).translation[0], 1.0));
    const double kEighth = std::numbers::pi / 4.0;
    RAWFRAME_EXPECT(near(pose->standing(1).translation[0], 1.0 + std::cos(kEighth)) &&
                    near(pose->standing(1).translation[1], std::sin(kEighth)));
    stage.stride(kWalker).move = 0.0F;
    stage.run(1);
    RAWFRAME_EXPECT(stage.animation->pose(kWalker)->standing(0).translation[0] == 0.0);
}

RAWFRAME_TEST(AWorldLoadedWhileAFigureChangesPaceHasItAtItsPace) {
    AnimationSettings paced = settings();
    paced.animators[0].graph = locomotion(true);
    Stage stage{paced};
    const world::EntityHandle kWalker = stage.walker(0.0F);
    stage.run(2);
    stage.stride(kWalker).move = 1.0F;
    stage.run(6);
    const double kUnderWay = stage.animation->pose(kWalker)->standing(0).translation[0];
    RAWFRAME_EXPECT(kUnderWay > 0.5 && kUnderWay < 1.5);
    // A save holds what the game set and nothing of the way there, and is loaded into
    // a World that has not stepped.
    Stage loaded{paced};
    const world::EntityHandle kLoaded = loaded.walker(stage.stride(kWalker).move);
    for (int tick = 0; tick < 20; ++tick) {
        loaded.run(1);
        RAWFRAME_EXPECT(loaded.animation->pose(kLoaded)->standing(0).translation[0] == 2.0);
    }
}

RAWFRAME_TEST(AFigureGoesOnEvenlyBetweenItsSteps) {
    Stage stage;
    const world::EntityHandle kWalker = stage.walker(0.0F);
    RAWFRAME_EXPECT(stage.animation->shown(kWalker).last == nullptr);
    // 144 frames of a second at 60 ticks. In each tick the walk counts so much
    // more against the idle that the root goes on by a centimeter, and turns a
    // little.
    double along = 0;
    std::optional<double> before;
    for (int frame = 0; frame < 144; ++frame) {
        const int kTicks = ((frame * 60) / 144) - (frame > 0 ? ((frame - 1) * 60) / 144 : -1);
        for (int tick = 0; tick < kTicks; ++tick) {
            stage.run(1);
            along += 0.01;
            stage.stride(kWalker).move = static_cast<float>(along / (2 - along));
        }
        stage.animation->show(std::fmod(frame * 60.0 / 144.0, 1.0));
        const ShownPose kShown = stage.animation->shown(kWalker);
        // What a tick reads is the tick's own.
        RAWFRAME_EXPECT(kShown.last == stage.animation->pose(kWalker));
        const animation::Transform kRootNow = kShown.standing(0);
        const animation::Transform kArmNow = kShown.standing(1);
        // From the second tick on there is a step to come from.
        if (frame > 3) {
            RAWFRAME_EXPECT(before.has_value() &&
                            std::abs(kRootNow.translation[0] - *before - (0.01 * 60 / 144)) < 1e-6);
        }
        before = kRootNow.translation[0];
        // The arm stays as long as it is.
        RAWFRAME_EXPECT(std::abs(std::hypot(kArmNow.translation[0] - kRootNow.translation[0],
                                            kArmNow.translation[1] - kRootNow.translation[1]) -
                                 1) < 1e-3);
    }
}

RAWFRAME_TEST(ASmallFigureGoesBetweenPosesPlayedAhead) {
    // An arm a meter long that swings half a radian to each side once a second, more or
    // less of it by the game's parameter.
    using namespace animation;
    Track swing{.bone = kRoot, .channel = Channel::Rotation, .keys = {}};
    for (int key = 0; key < 48; ++key) {
        const double kHalfAngle = 0.25 * std::sin(2 * std::numbers::pi * key / 48.0);
        swing.keys.push_back({.time = key / 48.0, .value = {0, 0, std::sin(kHalfAngle), std::cos(kHalfAngle)}});
    }
    const auto kClip = [](std::vector<Track> tracks) {
        return std::make_shared<const Clip>(
            Clip{.skeleton = kSkeletonId, .duration = 1.0, .loop = Loop::Loop, .tracks = std::move(tracks)});
    };
    const std::vector<NamedClip> kClips{
        {kIdleId, kClip({Track{.bone = kRoot, .channel = Channel::Rotation, .keys = {Key{.value = {0, 0, 0, 1}}}}})},
        {kWalkId, kClip({swing})}};
    const Graph kGraph{
        .parameters = {Parameter{.name = "move", .id = 3, .minimum = 0.0, .maximum = 1.0}},
        .nodes = {GraphNode{.id = 0x11, .node = ClipNode{.clip = kIdleId}},
                  GraphNode{.id = 0x12, .node = ClipNode{.clip = kWalkId}},
                  GraphNode{.id = 0x20,
                            .node = BlendNode{.inputs = {BlendInput{.name = "idle", .from = {.node = 0x11}},
                                                         BlendInput{.name = "walk",
                                                                    .from = {.node = 0x12},
                                                                    .weight = ParameterRef{3}}}}},
                  GraphNode{.id = 0x30, .node = OutputNode{.pose = {.node = 0x20}}}},
        .presentation = {}};
    const Nearly kSmall{.error = 0.0125, .reach = 0.1, .seconds = 1.0 / 15};
    // At more frames than ticks, and at fewer.
    for (const int kRate : {144, 24}) {
        Stage stage{
            AnimationSettings{.animators = {AnimatorSettings{
                                  .id = kLocomotion,
                                  .graph = *CompiledGraph::compile(kGraph, rig(), kSkeletonId, kClips),
                                  .parameters = Stride::kComponentTypeId,
                                  .fields = {ParameterField{.parameter = {0}, .offset = offsetof(Stride, move)}}}}}};
        std::vector<world::EntityHandle> crowd;
        for (int each = 0; each < 32; ++each) {
            crowd.push_back(stage.walker(1.0F));
        }
        Figures exact;
        Figures small;
        double farthest = 0;
        std::uint64_t mostAtOnce = 0;
        int ticked = 0;
        const auto kFrame = [&](int frame) {
            const int kUntil = 1 + (frame * 60 / kRate);
            stage.run(kUntil - ticked);
            ticked = kUntil;
            stage.animation->show(std::fmod(frame * 60.0 / kRate, 1.0));
            exact.take(*stage.animation);
            small.take(*stage.animation);
        };
        const auto kOff = [&](world::EntityHandle entity) {
            const Transform kWanted = exact.shown(entity).standing(1);
            const Transform kGot = small.nearly(entity, kSmall).standing(1);
            return std::hypot(kWanted.translation[0] - kGot.translation[0],
                              kWanted.translation[1] - kGot.translation[1]);
        };
        for (int frame = 0; frame < 2 * kRate; ++frame) {
            kFrame(frame);
            const std::uint64_t kBefore = small.posesMade();
            for (const world::EntityHandle kEach : crowd) {
                farthest = std::max(farthest, kOff(kEach));
            }
            if (frame >= kRate) {
                mostAtOnce = std::max(mostAtOnce, small.posesMade() - kBefore);
            }
        }
        RAWFRAME_EXPECT(farthest > 0 && farthest < 1.5 * kSmall.error);
        // Two ticks and more to a pose, and not the whole crowd's at once.
        RAWFRAME_EXPECT(small.posesMade() * 2 < std::uint64_t{32} * 120);
        RAWFRAME_EXPECT(kRate < 60 || mostAtOnce < 24);
        // Who sees it nearer has it as it is.
        RAWFRAME_EXPECT(small.nearly(crowd[0], {.error = 0.001, .seconds = 1.0 / 15}).standing(1) ==
                        exact.shown(crowd[0]).standing(1));
        // A stop that nothing foretold is seen as it comes.
        for (const world::EntityHandle kEach : crowd) {
            stage.stride(kEach).move = 0;
        }
        for (int frame = 2 * kRate; frame < 3 * kRate; ++frame) {
            kFrame(frame);
            RAWFRAME_EXPECT(std::ranges::all_of(crowd, [&](world::EntityHandle each) {
                return kOff(each) < kSmall.error;
            }));
        }
    }
}

RAWFRAME_TEST(ASmallFigureTakesAnotherBodyAtOnce) {
    // Of as many bones, with an arm twice as long.
    using namespace animation;
    const auto kStill =
        std::make_shared<const Clip>(Clip{.skeleton = kSkeletonId, .duration = 1.0, .loop = Loop::Loop});
    const Graph kGraph{.parameters = {},
                       .nodes = {GraphNode{.id = 0x11, .node = ClipNode{.clip = kIdleId}},
                                 GraphNode{.id = 0x30, .node = OutputNode{.pose = {.node = 0x11}}}},
                       .presentation = {}};
    const auto kOf = [&](double arm) {
        Skeleton skeleton = rig();
        skeleton.bones[1].bind.translation = {arm, 0, 0};
        return *CompiledGraph::compile(kGraph, skeleton, kSkeletonId, std::vector<NamedClip>{{kIdleId, kStill}});
    };
    constexpr std::uint64_t kLarger = kLocomotion + 1;
    Stage stage{AnimationSettings{.animators = {AnimatorSettings{.id = kLocomotion, .graph = kOf(1)},
                                                AnimatorSettings{.id = kLarger, .graph = kOf(2)}}}};
    const world::EntityHandle kEntity = stage.walker(0.0F);
    Figures small;
    const auto kArmAfter = [&](int ticks) {
        stage.run(ticks);
        stage.animation->show(0.5);
        small.take(*stage.animation);
        return small.nearly(kEntity, {.error = 0.0125, .reach = 0.25, .seconds = 1.0 / 15}).standing(1).translation[0];
    };
    for (int frame = 0; frame < 8; ++frame) {
        RAWFRAME_EXPECT(near(kArmAfter(1), 1));
    }
    // Two steps between two frames, and one; then on.
    for (const int kTicks : {2, 1}) {
        stage.animator(kEntity).graph = stage.animator(kEntity).graph == kLarger ? kLocomotion : kLarger;
        const double kLong = stage.animator(kEntity).graph == kLarger ? 2 : 1;
        for (int frame = 0; frame < 8; ++frame) {
            RAWFRAME_EXPECT(near(kArmAfter(frame == 0 ? kTicks : 1), kLong));
        }
    }
}

RAWFRAME_TEST(ASmallFigureFollowsAGoalThatMoves) {
    // Its arm points where the game says, which no graph foretells.
    using namespace animation;
    const auto kStill =
        std::make_shared<const Clip>(Clip{.skeleton = kSkeletonId, .duration = 1.0, .loop = Loop::Loop});
    const Graph kGraph{
        .parameters = {Parameter{.name = "aim", .id = 3}},
        .nodes = {GraphNode{.id = 0x11, .node = ClipNode{.clip = kIdleId}},
                  GraphNode{.id = 0x30, .node = OutputNode{.pose = {.node = 0x11}}}},
        .modifiers = {Modifier{
            .stage = LookAt{.bone = kRoot, .goal = {2.0, ParameterRef{3}, 0.0}, .axis = {1.0, 0.0, 0.0}}}},
        .presentation = {}};
    Stage stage{AnimationSettings{
        .animators = {AnimatorSettings{
            .id = kLocomotion,
            .graph = *CompiledGraph::compile(kGraph, rig(), kSkeletonId, std::vector<NamedClip>{{kIdleId, kStill}}),
            .parameters = Stride::kComponentTypeId,
            .fields = {ParameterField{.parameter = {0}, .offset = offsetof(Stride, move)}}}}}};
    const world::EntityHandle kEntity = stage.walker(0.0F);
    Figures exact;
    Figures small;
    double farthest = 0;
    for (int tick = 0; tick < 90; ++tick) {
        // It stands for half a second, goes up a meter in half a second more, and stands.
        stage.stride(kEntity).move = static_cast<float>(std::clamp((tick - 30) / 30.0, 0.0, 1.0));
        stage.run(1);
        for (const double kShare : {0.25, 0.75}) {
            stage.animation->show(kShare);
            exact.take(*stage.animation);
            small.take(*stage.animation);
            const Transform kWanted = exact.shown(kEntity).standing(1);
            const Transform kGot =
                small.nearly(kEntity, {.error = 0.0125, .reach = 0.25, .seconds = 1.0 / 15}).standing(1);
            farthest = std::max(
                farthest,
                std::hypot(kWanted.translation[0] - kGot.translation[0], kWanted.translation[1] - kGot.translation[1]));
        }
    }
    RAWFRAME_EXPECT(farthest < 0.0125 && small.posesMade() < 60);
}

RAWFRAME_TEST(EventsAreCountedOnTheAnimator) {
    Stage stage;
    const world::EntityHandle kWalker = stage.walker(1.0F);
    std::uint32_t heard = 0;
    for (int tick = 0; tick < 60; ++tick) {
        stage.run(1);
        heard += stage.animator(kWalker).events;
        for (const animation::GraphEvent& event : stage.animation->events(kWalker)) {
            RAWFRAME_EXPECT(event.event == kFootstep && event.weight == 0.5);
        }
    }
    RAWFRAME_EXPECT(heard == 2 && stage.animation->statistics().eventsFired == 2);
    // A tick without a step says so.
    stage.run(1);
    RAWFRAME_EXPECT(stage.animator(kWalker).events == 0 && stage.animation->events(kWalker).empty());
}

RAWFRAME_TEST(InstancesFollowTheirEntities) {
    Stage stage;
    const world::EntityHandle kWalker = stage.walker(1.0F);
    stage.run(1);
    // Another relevance starts it again; an animator the game lacks plays
    // nothing, counted once.
    stage.animator(kWalker).relevance = 1;
    stage.run(1);
    stage.animator(kWalker).graph = 0x78;
    stage.run(3);
    RAWFRAME_EXPECT(stage.animation->pose(kWalker) == nullptr);
    stage.animator(kWalker).graph = kLocomotion;
    stage.run(1);
    RAWFRAME_EXPECT(stage.animation->pose(kWalker) != nullptr);
    RAWFRAME_EXPECT(stage.world.remove(kWalker, *stage.schema->key<Animator>()).has_value());
    stage.run(1);
    RAWFRAME_EXPECT(stage.animation->pose(kWalker) == nullptr);
    const AnimationStatistics kStatistics = stage.animation->statistics();
    RAWFRAME_EXPECT(kStatistics.instancesMade == 3 && kStatistics.instancesRemoved == 3 &&
                    kStatistics.animatorsRefused == 1 && kStatistics.steps == 7);
}

RAWFRAME_TEST(AnotherGraphEndsWhatLasted) {
    using namespace animation;
    // The whole clip is one event, but for its last hundredth.
    const auto kGuard = std::make_shared<const Clip>(
        Clip{.skeleton = kSkeletonId,
             .duration = 1.0,
             .loop = Loop::Loop,
             .tracks = {Track{.bone = kRoot, .channel = Channel::Translation, .keys = {Key{.value = {1, 0, 0}}}}},
             .events = {ClipEvent{.event = kFootstep, .name = "guard", .time = 0.0, .until = 0.99}}});
    const Graph kGraph{.parameters = {},
                       .nodes = {GraphNode{.id = 1, .node = ClipNode{.clip = kWalkId}},
                                 GraphNode{.id = 2, .node = OutputNode{.pose = {.node = 1}}}},
                       .presentation = {}};
    // A variant of it, whose clip is twice as long and has no event.
    const std::vector<NamedClip> kClips{
        {kIdleId, std::make_shared<const Clip>(Clip{.skeleton = kSkeletonId, .duration = 2.0, .loop = Loop::Loop})},
        {kWalkId, kGuard}};
    Graph longbow = kGraph;
    longbow.nodes[0].node = ClipNode{.clip = kIdleId};
    const auto kPlayed = [&](const Graph& graph) {
        return *CompiledGraph::compile(graph, rig(), kSkeletonId, kClips);
    };
    constexpr std::uint64_t kLongbow = kLocomotion + 1;
    Stage stage{AnimationSettings{.animators = {AnimatorSettings{.id = kLocomotion, .graph = kPlayed(kGraph)},
                                                AnimatorSettings{.id = kLongbow, .graph = kPlayed(longbow)}}}};
    const world::EntityHandle kEntity = stage.walker(0.0F);
    const world::EntityHandle kUnasked = stage.walker(0.0F);
    stage.animation->show(0.5);
    const auto kEdge = [&stage, kEntity](EventEdge edge) {
        const std::span<const GraphEvent> kEvents = stage.animation->events(kEntity);
        return stage.animator(kEntity).events == 1 && kEvents.size() == 1 && kEvents[0].edge == edge;
    };
    stage.run(1);
    RAWFRAME_EXPECT(kEdge(EventEdge::Begin) && stage.animation->during(kEntity, kFootstep) == 1.0);
    stage.run(5);
    RAWFRAME_EXPECT(stage.animator(kEntity).events == 0 && stage.animation->during(kEntity, kFootstep) == 1.0);
    RAWFRAME_EXPECT(stage.animation->pose(kEntity)->standing(0).translation[0] == 1.0);
    // The same graph with another clip: the event that lasted has its end, and the clip goes
    // on where it was, past the beginning of its own.
    stage.animator(kEntity).graph = kLongbow;
    stage.animator(kUnasked).graph = kLongbow;
    stage.run(1);
    // A frame between the two steps goes from the one clip's pose to the other's, whether
    // or not anything asked for the first.
    for (const world::EntityHandle kEach : {kEntity, kUnasked}) {
        const ShownPose kShown = stage.animation->shown(kEach);
        RAWFRAME_EXPECT(kShown.before != nullptr && kShown.standing(0).translation[0] == 0.5 &&
                        ShownPose{.last = kShown.last}.standing(0).translation[0] == 0.0);
    }
    RAWFRAME_EXPECT(stage.animation->statistics().instancesMade == 2 && kEdge(EventEdge::End));
    stage.animator(kEntity).graph = kLocomotion;
    stage.run(1);
    RAWFRAME_EXPECT(stage.animation->statistics().instancesMade == 2 && kEdge(EventEdge::Begin));
    // No graph at all: it still hears the end, once.
    stage.animator(kEntity).graph = 0;
    stage.run(1);
    RAWFRAME_EXPECT(kEdge(EventEdge::End) && !stage.animation->during(kEntity, kFootstep).has_value());
    stage.run(1);
    RAWFRAME_EXPECT(stage.animator(kEntity).events == 0 && stage.animation->events(kEntity).empty());
}

RAWFRAME_TEST(AServerPlaysOnlyWhatIsRelevant) {
    Stage server{settings(true)};
    const world::EntityHandle kShown = server.walker(1.0F, 0);
    const world::EntityHandle kHit = server.walker(1.0F, 1);
    server.run(40);
    RAWFRAME_EXPECT(server.animation->pose(kShown) == nullptr && server.animation->pose(kHit) != nullptr);
    RAWFRAME_EXPECT(server.animator(kShown).events == 0 && server.animation->statistics().eventsFired == 1);
}

RAWFRAME_TEST(AServerPosesOnlyItsSubset) {
    // A reach: the root a meter along x, the arm three out from it rather
    // than its bind's one.
    using namespace animation;
    const auto kReach = std::make_shared<const Clip>(
        Clip{.skeleton = kSkeletonId,
             .duration = 1.0,
             .loop = Loop::Loop,
             .tracks = {Track{.bone = kRoot, .channel = Channel::Translation, .keys = {Key{.value = {1, 0, 0}}}},
                        Track{.bone = kArm, .channel = Channel::Translation, .keys = {Key{.value = {3, 0, 0}}}}}});
    const Graph kGraph{.parameters = {},
                       .nodes = {GraphNode{.id = 1, .node = ClipNode{.clip = kWalkId}},
                                 GraphNode{.id = 2, .node = OutputNode{.pose = {.node = 1}}}},
                       .presentation = {}};
    const std::vector<NamedClip> kClips{{kWalkId, kReach}};
    const auto kReaching = *CompiledGraph::compile(kGraph, rig(), kSkeletonId, kClips);
    // Where the arm is, played for a tick on a server or a client, with the
    // root alone as the subset.
    const auto kArmAt = [&kReaching](bool simulationOnly) {
        Stage stage{
            AnimationSettings{.animators = {AnimatorSettings{.id = kLocomotion, .graph = kReaching, .subset = {1, 0}}},
                              .simulationOnly = simulationOnly}};
        const world::EntityHandle kEntity = stage.walker(0.0F, 1);
        stage.run(1);
        const animation::Pose* pose = stage.animation->pose(kEntity);
        RAWFRAME_EXPECT(pose != nullptr && pose->size() == 2);
        return pose != nullptr ? pose->standing(1).translation[0] : 0.0;
    };
    // The server leaves the arm at its bind; a client poses it whatever
    // the subset says.
    RAWFRAME_EXPECT(kArmAt(true) == 2.0 && kArmAt(false) == 4.0);
}

RAWFRAME_TEST(RootMotionMovesTheCharacterNotItsPose) {
    // Two meters a second along x, taken by the skeleton's source.
    using namespace animation;
    Skeleton walker = rig();
    walker.rootMotion = RootMotionSource{.translation = {true, false, false}};
    const auto kWalk =
        std::make_shared<const Clip>(Clip{.skeleton = kSkeletonId,
                                          .duration = 1.0,
                                          .loop = Loop::Loop,
                                          .tracks = {Track{.bone = kRoot,
                                                           .channel = Channel::Translation,
                                                           .keys = {Key{.value = {}}},
                                                           .drift = std::array<double, 4>{2, 0, 0, 0}}}});
    const Graph kGraph{.parameters = {},
                       .nodes = {GraphNode{.id = 1, .node = ClipNode{.clip = kWalkId}},
                                 GraphNode{.id = 2, .node = OutputNode{.pose = {.node = 1}}}},
                       .presentation = {}};
    const std::vector<NamedClip> kClips{{kWalkId, kWalk}};
    Clip stands = *kWalk;
    stands.tracks[0].drift.reset();
    const std::vector<NamedClip> kStands{{kWalkId, std::make_shared<const Clip>(stands)}};
    constexpr std::uint64_t kStanding = 0x79;
    Stage stage{AnimationSettings{
        .animators = {
            AnimatorSettings{.id = kLocomotion, .graph = *CompiledGraph::compile(kGraph, walker, kSkeletonId, kClips)},
            AnimatorSettings{.id = kStanding,
                             .graph = *CompiledGraph::compile(kGraph, walker, kSkeletonId, kStands)}}}};
    const world::EntityHandle kMoved = stage.walker(0.0F);
    const world::EntityHandle kKept = stage.walker(0.0F);
    RAWFRAME_EXPECT(stage.world.insert(kMoved, *stage.schema->key<RootMotion>(), RootMotion{}).has_value());
    stage.run(30);
    // Half a second: a meter traveled, a thirtieth of it in the last step,
    // and the pose left where the entity is. Without the component the
    // motion stays in the pose.
    const RootMotion& motion = *stage.world.get(kMoved, *stage.schema->key<RootMotion>());
    RAWFRAME_EXPECT(std::abs(motion.travelX - 1.0) < 1e-9 && std::abs(motion.moveX - (1.0 / 30.0)) < 1e-9);
    RAWFRAME_EXPECT(motion.turnW == 1.0 && motion.facingW == 1.0 && motion.travelY == 0.0);
    RAWFRAME_EXPECT(stage.animation->pose(kMoved)->standing(0).translation[0] == 0.0);
    RAWFRAME_EXPECT(std::abs(stage.animation->pose(kKept)->standing(0).translation[0] - 1.0) < 1e-6);
    // Playing nothing, it moves nowhere, and the whole stays.
    stage.animator(kMoved).graph = 0x78;
    stage.run(1);
    const RootMotion& still = *stage.world.get(kMoved, *stage.schema->key<RootMotion>());
    RAWFRAME_EXPECT(still.moveX == 0.0 && std::abs(still.travelX - 1.0) < 1e-9);
    // Standing, it is written once, for the move that ended, and then no more.
    stage.animator(kMoved).graph = kStanding;
    stage.run(1);
    const std::uint64_t kStood = stage.version<RootMotion>(kMoved);
    stage.run(20);
    RAWFRAME_EXPECT(kStood != 0 && stage.version<RootMotion>(kMoved) == kStood);
}

RAWFRAME_TEST(StagesTurnThePoseWhereItIsDrawn) {
    // Standing still, the root turned so its x points along y: the arm a
    // meter along y. A presentation stage, so a server leaves it be.
    using namespace animation;
    const auto kStill = std::make_shared<const Clip>(
        Clip{.skeleton = kSkeletonId,
             .duration = 1.0,
             .loop = Loop::Loop,
             .tracks = {Track{.bone = kRoot, .channel = Channel::Translation, .keys = {Key{.value = {}}}}}});
    const Graph kGraph{
        .parameters = {},
        .nodes = {GraphNode{.id = 1, .node = ClipNode{.clip = kIdleId}},
                  GraphNode{.id = 2, .node = OutputNode{.pose = {.node = 1}}}},
        .modifiers = {Modifier{.stage = LookAt{.bone = kRoot, .goal = {0.0, 5.0, 0.0}, .axis = {1, 0, 0}}}},
        .presentation = {}};
    const std::vector<NamedClip> kClips{{kIdleId, kStill}};
    const auto kArmAt = [&](bool simulationOnly) {
        Stage stage{AnimationSettings{
            .animators = {AnimatorSettings{.id = kLocomotion,
                                           .graph = *CompiledGraph::compile(kGraph, rig(), kSkeletonId, kClips)}},
            .simulationOnly = simulationOnly}};
        const world::EntityHandle kEntity = stage.walker(0.0F, 1);
        stage.run(1);
        return stage.animation->pose(kEntity)->standing(1).translation;
    };
    const std::array<double, 3> kShown = kArmAt(false);
    RAWFRAME_EXPECT(std::abs(kShown[0]) < 1e-6 && std::abs(kShown[1] - 1.0) < 1e-6);
    RAWFRAME_EXPECT(kArmAt(true) == (std::array<double, 3>{1, 0, 0}));
}

RAWFRAME_TEST(APoseIsMadeWhenItIsAskedFor) {
    // Walking by root motion, the root turned by a stage whose weight the game moves on
    // every tick. One figure is asked about on every tick, the other now and then.
    using namespace animation;
    Skeleton walker = rig();
    walker.rootMotion = RootMotionSource{.translation = {true, false, false}};
    const auto kWalk = std::make_shared<const Clip>(
        Clip{.skeleton = kSkeletonId,
             .duration = 1.0,
             .loop = Loop::Loop,
             .tracks = {Track{.bone = kRoot,
                              .channel = Channel::Translation,
                              .keys = {Key{.value = {}}, Key{.time = 0.5, .value = {1, 1, 0}}},
                              .drift = std::array<double, 4>{2, 0, 0, 0}}},
             .events = {ClipEvent{.event = kFootstep, .name = "footstep", .time = 0.1}}});
    const Graph kGraph{
        .parameters = {Parameter{.name = "move", .id = 3, .minimum = 0.0, .maximum = 1.0}},
        .nodes = {GraphNode{.id = 1, .node = ClipNode{.clip = kWalkId}},
                  GraphNode{.id = 2, .node = OutputNode{.pose = {.node = 1}}}},
        .modifiers = {Modifier{.stage = LookAt{.bone = kRoot, .goal = {0.0, 5.0, 0.0}, .axis = {1, 0, 0}},
                               .weight = ParameterRef{3}}},
        .presentation = {}};
    const std::vector<NamedClip> kClips{{kWalkId, kWalk}};
    Stage stage{
        AnimationSettings{.animators = {AnimatorSettings{
                              .id = kLocomotion,
                              .graph = *CompiledGraph::compile(kGraph, walker, kSkeletonId, kClips),
                              .parameters = Stride::kComponentTypeId,
                              .fields = {ParameterField{.parameter = {0}, .offset = offsetof(Stride, move)}}}}}};
    const world::EntityHandle kWatched = stage.walker(0.0F);
    const world::EntityHandle kUnseen = stage.walker(0.0F);
    for (const world::EntityHandle kEach : {kWatched, kUnseen}) {
        RAWFRAME_EXPECT(stage.world.insert(kEach, *stage.schema->key<RootMotion>(), RootMotion{}).has_value());
    }
    stage.animation->show(0.25);
    // What a picture asks: taken over on every tick, and on every third.
    Figures each;
    Figures seldom;
    for (int tick = 0; tick < 24; ++tick) {
        for (const world::EntityHandle kEach : {kWatched, kUnseen}) {
            stage.stride(kEach).move = static_cast<float>(tick) / 24.0F;
        }
        stage.run(1);
        const std::uint64_t kMade = stage.animation->statistics().poses;
        const ShownPose kSeen = stage.animation->shown(kWatched);
        // The step before's was made when it was the last.
        RAWFRAME_EXPECT(stage.animation->statistics().poses == kMade + 1 && (kSeen.before != nullptr) == (tick > 0));
        for (Figures* const kHeld : {&each, &seldom}) {
            if (kHeld == &seldom && tick % 3 != 1) {
                continue;
            }
            kHeld->take(*stage.animation);
            const ShownPose kPictured = kHeld->shown(kUnseen);
            RAWFRAME_EXPECT(*kPictured.last == *kSeen.last && kPictured.share == kSeen.share &&
                            (kPictured.before != nullptr) == (tick > 0) &&
                            (tick == 0 || *kPictured.before == *kSeen.before));
            // Taken again for the next picture of the same tick, it is posed no more.
            const animation::Pose* const kPosed = kPictured.last;
            kHeld->take(*stage.animation);
            RAWFRAME_EXPECT(kHeld->shown(kUnseen).last == kPosed);
        }
        // Unseen, it hears its steps all the same, and stands as the other does once seen.
        RAWFRAME_EXPECT(stage.animator(kUnseen).events == stage.animator(kWatched).events);
        if (tick % 5 != 0 && tick != 11) {
            continue;
        }
        const ShownPose kFound = stage.animation->shown(kUnseen);
        RAWFRAME_EXPECT(*kFound.last == *kSeen.last && (kFound.before != nullptr) == (tick > 0) &&
                        (tick == 0 || *kFound.before == *kSeen.before));
    }
    // Of the unseen one's 24, those of six ticks and of the ticks before five of them, one
    // of which was made already.
    RAWFRAME_EXPECT(stage.animation->statistics().poses == 24 + 6 + 4);
}

RAWFRAME_TEST(ClipsAnimateTheGamesFields) {
    // A clip easing the stride's aim from nought to two over a second and
    // stepping it armed at the half: written onto the entity each step.
    using namespace animation;
    const PropertyBinding kAim{.component = Stride::kComponentTypeId.value, .field = "aim_x"};
    const PropertyBinding kArmed{.component = Stride::kComponentTypeId.value, .field = "armed"};
    const auto kReady = std::make_shared<const Clip>(
        Clip{.duration = 1.0,
             .loop = Loop::Clamp,
             .tracks = {Track{.channel = Channel::Float,
                              .keys = {Key{.value = {}}, Key{.time = 1.0, .value = {2, 0, 0, 0}}},
                              .property = kAim},
                        Track{.channel = Channel::Discrete,
                              .keys = {Key{.value = {}, .interpolation = Interpolation::Step},
                                       Key{.time = 0.5, .value = {1, 0, 0, 0}, .interpolation = Interpolation::Step}},
                              .property = kArmed}}});
    const Graph kGraph{.parameters = {},
                       .nodes = {GraphNode{.id = 1, .node = ClipNode{.clip = kWalkId}},
                                 GraphNode{.id = 2, .node = OutputNode{.pose = {.node = 1}}}},
                       .presentation = {}};
    const std::vector<NamedClip> kClips{{kWalkId, kReady}};
    AnimatorSettings animator{.id = kLocomotion,
                              .graph = *CompiledGraph::compile(kGraph, rig(), kSkeletonId, kClips),
                              .properties = {PropertyField{.component = Stride::kComponentTypeId,
                                                           .offset = offsetof(Stride, aimX),
                                                           .type = schema::FieldType::F32},
                                             PropertyField{.component = Stride::kComponentTypeId,
                                                           .offset = offsetof(Stride, armed),
                                                           .type = schema::FieldType::U8}}};
    Stage stage{AnimationSettings{.animators = {animator}}};
    const world::EntityHandle kEntity = stage.walker(0.0F);
    stage.run(15);
    RAWFRAME_EXPECT(std::abs(stage.stride(kEntity).aimX - 0.5F) < 1e-6F && stage.stride(kEntity).armed == 0);
    stage.run(30);
    RAWFRAME_EXPECT(std::abs(stage.stride(kEntity).aimX - 1.5F) < 1e-6F && stage.stride(kEntity).armed == 1);
    // Once the clip has ended, nothing is written.
    stage.run(20);
    const std::uint64_t kEnded = stage.version<Stride>(kEntity);
    stage.run(20);
    RAWFRAME_EXPECT(kEnded != 0 && stage.version<Stride>(kEntity) == kEnded);
    // A field of the wrong kind, or one short, is refused.
    AnimatorSettings wrong = animator;
    wrong.properties[1].type = schema::FieldType::F32;
    AnimatorSettings shortOne = animator;
    shortOne.properties.pop_back();
    for (const AnimatorSettings& kSettings : {wrong, shortOne}) {
        RAWFRAME_EXPECT(!WorldAnimation::create(AnimationSettings{.animators = {kSettings}}).has_value());
    }
}

RAWFRAME_TEST(AWorldNoScheduleStepsPlaysAsOneThatDoes) {
    // A client's mirror: bound to its registry and played step by
    // step, it poses and counts as the scheduled World does, tick for tick.
    Stage scheduled;
    const world::EntityHandle kScheduled = scheduled.walker(1.0F);
    scheduled.run(45);
    const std::shared_ptr<const schema::SchemaRegistry> kSchema = registry();
    world::World mirror{kSchema};
    const world::EntityHandle kMirrored = *mirror.create();
    RAWFRAME_EXPECT(mirror.insert(kMirrored, *kSchema->key<Animator>(), Animator{.graph = kLocomotion}).has_value());
    RAWFRAME_EXPECT(mirror.insert(kMirrored, *kSchema->key<Stride>(), Stride{.move = 1.0F}).has_value());
    const auto kUnbound = WorldAnimation::create(settings());
    RAWFRAME_EXPECT(kUnbound.has_value() && !(*kUnbound)->play(mirror, *world::TickRate::of(60)).has_value());
    auto played = WorldAnimation::create(settings());
    RAWFRAME_EXPECT(played.has_value() && (*played)->bind(*kSchema).has_value());
    if (!played.has_value()) {
        return;
    }
    for (int tick = 0; tick < 45; ++tick) {
        RAWFRAME_EXPECT((*played)->play(mirror, *world::TickRate::of(60)).has_value());
    }
    const animation::Pose* kPose = (*played)->pose(kMirrored);
    const animation::Pose* kExpected = scheduled.animation->pose(kScheduled);
    RAWFRAME_EXPECT(kPose != nullptr && kExpected != nullptr && kPose->size() == kExpected->size() &&
                    (*played)->statistics().steps == 45 &&
                    (*played)->statistics().eventsFired == scheduled.animation->statistics().eventsFired);
    for (std::size_t bone = 0; kPose != nullptr && kExpected != nullptr && bone < kPose->size(); ++bone) {
        RAWFRAME_EXPECT(kPose->standing(bone).translation == kExpected->standing(bone).translation &&
                        kPose->standing(bone).rotation == kExpected->standing(bone).rotation);
    }
    // A registry without the Animator cannot be bound.
    schema::RegistryBuilder bare;
    bare.add<Stride>();
    RAWFRAME_EXPECT(!(*WorldAnimation::create(settings()))->bind(**bare.freeze()).has_value());
}

RAWFRAME_TEST(ParametersNotOfTheirTypeAreRefused) {
    Stage stage;
    const world::EntityHandle kWalker = stage.walker(1.0F);
    stage.stride(kWalker).armed = 2;
    stage.stride(kWalker).aimY = std::nanf("");
    stage.run(2);
    RAWFRAME_EXPECT(stage.animation->statistics().parametersRefused == 4);
    // The rest still plays.
    RAWFRAME_EXPECT(near(stage.animation->pose(kWalker)->standing(0).translation[0], 1.0));
}

RAWFRAME_TEST(AnAnimatorsRequestTakesATransitionForOneStep) {
    using namespace animation;
    constexpr std::uint64_t kDoor = 0x99;
    constexpr std::uint64_t kMachine = 0x40;
    constexpr std::uint64_t kOpen = 0x7e00000000000001ULL;
    const auto kShut = std::make_shared<const Clip>(
        Clip{.skeleton = kSkeletonId,
             .duration = 1.0,
             .loop = Loop::Loop,
             .tracks = {Track{.bone = kRoot, .channel = Channel::Translation, .keys = {Key{.value = {}}}}}});
    const auto kAjar = std::make_shared<const Clip>(
        Clip{.skeleton = kSkeletonId,
             .duration = 1.0,
             .loop = Loop::Loop,
             .tracks = {Track{.bone = kRoot, .channel = Channel::Translation, .keys = {Key{.value = {1, 0, 0}}}}}});
    // A door that opens over half a second when asked. Its states are in
    // name order: open, then shut.
    const Graph kGraph{
        .parameters = {},
        .nodes = {GraphNode{.id = 0x11, .node = ClipNode{.clip = kIdleId}},
                  GraphNode{.id = 0x12, .node = ClipNode{.clip = kWalkId}},
                  GraphNode{.id = kMachine,
                            .node =
                                StateMachineNode{.states = {State{.name = "open", .from = {.node = 0x12}},
                                                            State{.name = "shut", .from = {.node = 0x11}}},
                                                 .entry = "shut",
                                                 .transitions = {Transition{.from = "shut",
                                                                            .to = "open",
                                                                            .duration = 0.5,
                                                                            .conditions = {EventCondition{kOpen}}}}}},
                  GraphNode{.id = 0x50, .node = OutputNode{.pose = {.node = kMachine}}}},
        .presentation = {}};
    const std::vector<NamedClip> kClips{{kIdleId, kShut}, {kWalkId, kAjar}};
    Stage stage{AnimationSettings{
        .animators = {AnimatorSettings{.id = kDoor,
                                       .graph = *CompiledGraph::compile(kGraph, rig(), kSkeletonId, kClips),
                                       .parameters = std::nullopt,
                                       .fields = {}}}}};
    const world::EntityHandle kEntity = *stage.world.create();
    RAWFRAME_EXPECT(stage.world.insert(kEntity, *stage.schema->key<Animator>(), Animator{.graph = kDoor}).has_value());
    stage.run(2);
    const auto kShutNow = stage.animation->machine(kEntity, kMachine);
    RAWFRAME_EXPECT(kShutNow.has_value() && kShutNow->state == 1 && !kShutNow->progress.has_value());
    // Asked once: the step takes it and clears the request, and the door
    // starts to open; a step later it is a thirtieth of the way.
    stage.animator(kEntity).request = kOpen;
    stage.run(1);
    const auto kTaken = stage.animation->machine(kEntity, kMachine);
    RAWFRAME_EXPECT(stage.animator(kEntity).request == 0 && kTaken.has_value() && kTaken->state == 0 &&
                    kTaken->progress == 0.0);
    stage.run(1);
    const auto kOpening = stage.animation->machine(kEntity, kMachine);
    RAWFRAME_EXPECT(kOpening.has_value() && kOpening->progress.has_value() && near(*kOpening->progress, 1.0 / 30.0));
    stage.run(30);
    const auto kOpened = stage.animation->machine(kEntity, kMachine);
    RAWFRAME_EXPECT(kOpened.has_value() && kOpened->state == 0 && !kOpened->progress.has_value());
    // A clip node is no machine, and an entity not played has none.
    RAWFRAME_EXPECT(!stage.animation->machine(kEntity, 0x11).has_value() &&
                    !stage.animation->machine(*stage.world.create(), kMachine).has_value());
    RAWFRAME_EXPECT(stage.animation->statistics().requests == 1 && stage.animation->statistics().requestsDropped == 0);
}

RAWFRAME_TEST(TwoWorldsPlayingAlikeAgree) {
    Stage first;
    Stage second;
    for (Stage* stage : {&first, &second}) {
        stage->walker(0.25F);
        stage->walker(1.0F, 1);
    }
    for (int tick = 0; tick < 90; ++tick) {
        first.run(1);
        second.run(1);
        RAWFRAME_EXPECT(first.animation->digest() == second.animation->digest());
    }
    RAWFRAME_EXPECT(first.animation->digest() != 0);
}

RAWFRAME_TEST(SettingsOutOfTheirRulesAreRefused) {
    const auto kRefused = [](const auto& outcome) {
        return !outcome.has_value() && outcome.error().domain() == kWorldAnimationDomain &&
               outcome.error().code() == code(WorldAnimationError::InvalidSettings);
    };
    AnimationSettings twice = settings();
    twice.animators.push_back(twice.animators.front());
    AnimationSettings noLane = settings();
    noLane.animators[0].fields[0].lane = 1;
    AnimationSettings bound = settings();
    bound.animators[0].fields.push_back(bound.animators[0].fields[0]);
    AnimationSettings unbound = settings();
    unbound.animators[0].parameters.reset();
    AnimationSettings graphless = settings();
    graphless.animators[0].graph = nullptr;
    AnimationSettings uneven = settings(true);
    uneven.animators[0].subset = {1};
    for (const AnimationSettings& kSettings : {twice, noLane, bound, unbound, graphless, uneven}) {
        RAWFRAME_EXPECT(kRefused(WorldAnimation::create(kSettings)));
    }
    // A World without the parameter component, or too small for a field.
    AnimationSettings past = settings();
    past.animators[0].fields[0].offset = sizeof(Stride);
    for (AnimationSettings kSettings : {past}) {
        auto made = WorldAnimation::create(std::move(kSettings));
        std::vector<world::SystemDeclaration> declarations;
        RAWFRAME_EXPECT(made.has_value() && kRefused((*made)->declareSystems(*registry(), declarations)));
    }
    schema::RegistryBuilder bare;
    bare.add<Animator>();
    auto made = WorldAnimation::create(settings());
    std::vector<world::SystemDeclaration> declarations;
    RAWFRAME_EXPECT(made.has_value() && kRefused((*made)->declareSystems(**bare.freeze(), declarations)));
}
