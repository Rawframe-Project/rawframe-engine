// The one-shot node: a clip played once over the running graph each time its
// trigger goes up, faded in and out, on the bones its mask weighs.

#include "rawframe/animation/errors.h"
#include "rawframe/animation/instance.h"
#include "rawframe/test/test.h"

#include <cmath>
#include <memory>
#include <vector>

using namespace rawframe;
using namespace rawframe::animation;

namespace {

bool refusedWith(const auto& outcome, AnimationError error) {
    return !outcome.has_value() && outcome.error().domain() == kAnimationDomain &&
           outcome.error().code() == code(error);
}

constexpr base::Bits128 kSkeletonId{7, 7};
constexpr base::Bits128 kRoot{1, 1};
constexpr base::Bits128 kArm{1, 2};
constexpr base::Bits128 kStandId{2, 1};
constexpr base::Bits128 kStrikeId{2, 2};
constexpr base::Bits128 kKickId{2, 3};
constexpr base::Bits128 kArmsId{3, 1};
constexpr std::uint64_t kAttack = 0x6a00000000000001ULL;
constexpr std::uint64_t kMove = 0x6a00000000000002ULL;
constexpr std::uint64_t kHurt = 0x11;

Skeleton rig() {
    return Skeleton{.bones = {Bone{.target = kRoot, .name = "root", .parent = std::nullopt, .bind = {}},
                              Bone{.target = kArm, .name = "arm", .parent = BoneIndex{0}, .bind = {}}}};
}

/// Both bones at `from` along x at the clip's start and at `to` at its end, one second
/// long.
Clip along(double from, double to, Loop loop = Loop::Clamp) {
    Clip made{.skeleton = kSkeletonId, .duration = 1.0, .loop = loop};
    for (const base::Bits128 kBone : {kRoot, kArm}) {
        made.tracks.push_back(
            Track{.bone = kBone, .channel = Channel::Translation, .keys = {Key{.time = 0.0, .value = {from, 0, 0}}}});
        if (loop == Loop::Clamp) {
            made.tracks.back().keys.push_back(Key{.time = 1.0, .value = {to, 0, 0}});
        }
    }
    return made;
}

/// A strike and a kick over standing, `attack` their trigger and `move` which.
Graph fighting() {
    return Graph{.parameters = {Parameter{.name = "attack", .id = kAttack, .type = ParameterType::Int},
                                Parameter{.name = "move", .id = kMove, .type = ParameterType::Int}},
                 .nodes = {GraphNode{.id = 1, .node = ClipNode{.clip = kStandId}},
                           GraphNode{.id = 2, .node = ClipNode{.clip = kStrikeId}},
                           GraphNode{.id = 3, .node = ClipNode{.clip = kKickId}},
                           GraphNode{.id = 4,
                                     .node = OneShotNode{.base = {.node = 1},
                                                         .shots = {State{.name = "a_strike", .from = {.node = 2}},
                                                                   State{.name = "kick", .from = {.node = 3}}},
                                                         .trigger = kAttack,
                                                         .which = ParameterRef{kMove},
                                                         .fadeIn = 0.25,
                                                         .fadeOut = 0.25}},
                           GraphNode{.id = 5, .node = OutputNode{.pose = {.node = 4}}}},
                 .presentation = {}};
}

result::Result<std::shared_ptr<const CompiledGraph>> compiled(const Graph& graph, Clip strike = along(0, 8)) {
    const std::vector<NamedClip> kClips{{kStandId, std::make_shared<const Clip>(along(0, 0, Loop::Loop))},
                                        {kStrikeId, std::make_shared<const Clip>(std::move(strike))},
                                        {kKickId, std::make_shared<const Clip>(along(2, 2))}};
    const std::vector<NamedMask> kMasks{
        {kArmsId, std::make_shared<const Mask>(Mask{.skeleton = kSkeletonId, .chains = {MaskChain{.root = kArm}}})}};
    return CompiledGraph::compile(graph, rig(), kSkeletonId, kClips, kMasks);
}

/// One entity's fight.
struct Fight {
    explicit Fight(const Graph& graph = fighting(), Clip strike = along(0, 8))
        : instance{*compiled(graph, std::move(strike))} {
        step(0.0);
    }

    void pull(double which) {
        attack += 1.0;
        RAWFRAME_EXPECT(instance.set(*instance.graph().parameter("attack"), {attack, 0.0}).has_value());
        RAWFRAME_EXPECT(instance.set(*instance.graph().parameter("move"), {which, 0.0}).has_value());
    }
    void step(double seconds) {
        events.clear();
        RAWFRAME_EXPECT(instance.advance(seconds, events));
        evaluator.evaluate(instance, pose);
    }
    /// Where `bone` is along x.
    [[nodiscard]] double at(std::size_t bone = 0) const {
        return pose.bones[bone].translation[0];
    }
    [[nodiscard]] ShotView shot() const {
        return *instance.shot(*instance.graph().step(4));
    }

    GraphInstance instance;
    std::vector<GraphEvent> events;
    PoseEvaluator evaluator;
    Pose pose;
    double attack = 0.0;
};

} // namespace

RAWFRAME_TEST(AShotPlaysOnceForEachPull) {
    Fight fight;
    RAWFRAME_EXPECT(fight.at() == 0.0 && fight.shot() == ShotView{});
    // Two pulls between two steps are one shot. It begins with the step that sees it.
    fight.pull(1);
    fight.pull(1);
    fight.step(0.125);
    RAWFRAME_EXPECT(fight.at() == 0.0 && fight.shot().playing);
    // Half faded in an eighth on, whole at a half, half out an eighth before its end.
    fight.step(0.125);
    RAWFRAME_EXPECT(fight.at() == 0.5 && fight.shot().weight == 0.5 && fight.shot().progress == 0.125);
    fight.step(0.375);
    RAWFRAME_EXPECT(fight.at() == 4.0 && fight.shot().weight == 1.0);
    fight.step(0.375);
    RAWFRAME_EXPECT(fight.at() == 3.5 && fight.shot().weight == 0.5);
    fight.step(0.125);
    RAWFRAME_EXPECT(fight.at() == 0.0 && fight.shot() == ShotView{});
    // It does not come again of itself, nor by a lower trigger.
    fight.attack = -3.0;
    fight.pull(1);
    fight.step(0.125);
    fight.step(0.125);
    RAWFRAME_EXPECT(!fight.shot().playing);
    // Who joins once the trigger is up does not see what is long over.
    GraphInstance late{*compiled(fighting())};
    std::vector<GraphEvent> events;
    RAWFRAME_EXPECT(late.set(*late.graph().parameter("attack"), {5.0, 0.0}).has_value());
    RAWFRAME_EXPECT(late.advance(0.125, events) && late.advance(0.125, events) && !late.shot(3)->playing);
}

RAWFRAME_TEST(AShotFadesOverFromTheOneBefore) {
    Fight fight;
    fight.pull(1);
    fight.step(0.0);
    fight.step(0.5);
    RAWFRAME_EXPECT(fight.at() == 4.0);
    // The same again: from where it stood, not at once from its start.
    fight.pull(1);
    fight.step(0.0);
    RAWFRAME_EXPECT(fight.at() == 4.0 && fight.shot().progress == 0.0);
    fight.step(0.125);
    RAWFRAME_EXPECT(fight.at() == 2.5);
    fight.step(0.375);
    RAWFRAME_EXPECT(fight.at() == 4.0);
    // Another, and then stopped, by a `which` that is none's.
    fight.pull(2);
    fight.step(0.0);
    fight.step(0.25);
    RAWFRAME_EXPECT(fight.at() == 2.0 && fight.shot().shot == 2);
    fight.pull(0);
    fight.step(0.0);
    fight.step(0.125);
    RAWFRAME_EXPECT(fight.at() == 1.0 && fight.shot().playing);
    fight.step(0.125);
    RAWFRAME_EXPECT(fight.at() == 0.0 && !fight.shot().playing);
}

RAWFRAME_TEST(AShotShowsWhereItsMaskSays) {
    Graph masked = fighting();
    std::get<OneShotNode>(masked.nodes[3].node).mask = kArmsId;
    Clip strike = along(0, 8);
    strike.events = {ClipEvent{.event = kHurt, .name = "hurt", .time = 0.25, .until = 0.75}};
    Fight fight{masked, strike};
    fight.pull(1);
    fight.step(0.0);
    fight.step(0.5);
    RAWFRAME_EXPECT(fight.at(0) == 0.0 && fight.at(1) == 4.0);
    // Its events come whole, though it was not yet faded in as the step began.
    RAWFRAME_EXPECT(fight.events.size() == 1 && fight.events[0].edge == EventEdge::Begin &&
                    fight.instance.during(kHurt) == 1.0);
    // Struck again, it ends, and begins once the second is as far.
    fight.pull(1);
    fight.step(0.0);
    fight.step(0.125);
    RAWFRAME_EXPECT(fight.events.size() == 1 && fight.events[0].edge == EventEdge::End);
    fight.step(0.25);
    RAWFRAME_EXPECT(fight.events.size() == 1 && fight.events[0].edge == EventEdge::Begin);
    // Struck down in the midst of it: the blade hurts no more.
    fight.pull(0);
    fight.step(0.0);
    RAWFRAME_EXPECT(!fight.instance.during(kHurt).has_value());
    fight.step(0.125);
    RAWFRAME_EXPECT(fight.events.size() == 1 && fight.events[0].edge == EventEdge::End && fight.shot().playing);
    // Differences are added onto the base, everywhere without a mask.
    Graph added = fighting();
    auto& node = std::get<OneShotNode>(added.nodes[3].node);
    node.shots.pop_back();
    added.nodes.erase(added.nodes.begin() + 2);
    Clip recoil = along(3, 3);
    recoil.additive = AdditiveBasis::Bind;
    Fight shaken{added, recoil};
    shaken.pull(1);
    shaken.step(0.0);
    shaken.step(0.125);
    RAWFRAME_EXPECT(shaken.at(0) == 1.5 && shaken.at(1) == 1.5);
}

RAWFRAME_TEST(AShotMovesTheRootByWhatItCounts) {
    // A run of a meter a second, and shots that go half and a quarter as far.
    Skeleton runner = rig();
    runner.rootMotion = RootMotionSource{.translation = {true, false, false}};
    Clip run = along(0, 0, Loop::Loop);
    run.tracks[0].drift = std::array<double, 4>{1, 0, 0, 0};
    const std::vector<NamedClip> kClips{{kStandId, std::make_shared<const Clip>(run)},
                                        {kStrikeId, std::make_shared<const Clip>(along(0, 0.5))},
                                        {kKickId, std::make_shared<const Clip>(along(0, 0.25))}};
    GraphInstance instance{*CompiledGraph::compile(fighting(), runner, kSkeletonId, kClips)};
    double attack = 0.0;
    const auto kPull = [&](double which) {
        attack += 1.0;
        static_cast<void>(instance.set(*instance.graph().parameter("attack"), {attack, 0.0}));
        static_cast<void>(instance.set(*instance.graph().parameter("move"), {which, 0.0}));
    };
    const auto kMoved = [&](double seconds) {
        std::vector<GraphEvent> events;
        RAWFRAME_EXPECT(instance.advance(seconds, events));
        return instance.rootMotion().translation[0];
    };
    RAWFRAME_EXPECT(kMoved(0.25) == 0.25);
    kPull(1);
    RAWFRAME_EXPECT(kMoved(0.0) == 0.0);
    // Half faded in, then whole.
    RAWFRAME_EXPECT(kMoved(0.125) == (0.125 + 0.0625) / 2 && kMoved(0.25) == 0.125);
    // Another over it: the first goes on to where the second is pulled, then stands still,
    // and none of the run shows.
    kPull(2);
    RAWFRAME_EXPECT(kMoved(0.125) == 0.0625);
    RAWFRAME_EXPECT(kMoved(0.125) == 0.03125 / 2 && kMoved(0.25) == 0.0625);
    // And out again, to the run.
    RAWFRAME_EXPECT(kMoved(0.625) == 0.625 && kMoved(0.125) == 0.125);
}

RAWFRAME_TEST(WhatAShotCoversGoesOnBeneathIt) {
    // A roll that is left by an event of its clip, all of it under a shot on every bone.
    constexpr std::uint64_t kLands = 0x22;
    Clip roll = along(0, 0);
    roll.events = {ClipEvent{.event = kLands, .name = "lands", .time = 0.5}};
    const Graph kGraph{
        .parameters = {Parameter{.name = "attack", .id = kAttack, .type = ParameterType::Int}},
        .nodes = {GraphNode{.id = 1, .node = ClipNode{.clip = kStandId}},
                  GraphNode{.id = 2, .node = ClipNode{.clip = kStrikeId}},
                  GraphNode{.id = 3, .node = ClipNode{.clip = kKickId}},
                  GraphNode{.id = 4,
                            .node =
                                StateMachineNode{.states = {State{.name = "roll", .from = {.node = 3}},
                                                            State{.name = "stand", .from = {.node = 1}}},
                                                 .entry = "roll",
                                                 .transitions = {Transition{.from = "roll",
                                                                            .to = "stand",
                                                                            .conditions = {EventCondition{kLands}}}}}},
                  GraphNode{.id = 5,
                            .node = OneShotNode{.base = {.node = 4},
                                                .shots = {State{.name = "strike", .from = {.node = 2}}},
                                                .trigger = kAttack}},
                  GraphNode{.id = 6, .node = OutputNode{.pose = {.node = 5}}}},
        .presentation = {}};
    const std::vector<NamedClip> kClips{{kStandId, std::make_shared<const Clip>(along(0, 0, Loop::Loop))},
                                        {kStrikeId, std::make_shared<const Clip>(along(0, 8))},
                                        {kKickId, std::make_shared<const Clip>(roll)}};
    GraphInstance instance{*CompiledGraph::compile(kGraph, rig(), kSkeletonId, kClips)};
    const std::size_t kMachine = *instance.graph().step(4);
    std::vector<GraphEvent> events;
    static_cast<void>(instance.advance(0.25, events));
    static_cast<void>(instance.set(*instance.graph().parameter("attack"), {1.0, 0.0}));
    static_cast<void>(instance.advance(0.0, events));
    RAWFRAME_EXPECT(instance.shot(*instance.graph().step(5))->weight == 1.0 && instance.state(kMachine) == 0);
    static_cast<void>(instance.advance(0.5, events));
    // The machine heard it land; the game, which saw none of it, did not.
    RAWFRAME_EXPECT(instance.state(kMachine) == 1 && events.empty());
}

RAWFRAME_TEST(AOneShotNodeHasOneFormAndItsRules) {
    Graph graph = fighting();
    std::get<OneShotNode>(graph.nodes[3].node).mask = kArmsId;
    const auto kText = writeGraph(graph);
    RAWFRAME_EXPECT(kText.has_value() && readGraph(*kText) == graph);
    RAWFRAME_EXPECT(kText.has_value() && kText->contains("\"type\": \"rawframe/one_shot@1\",\n      \"params\": {\n"
                                                         "        \"fadeIn\": 0.25,\n        \"fadeOut\": 0.25,\n"
                                                         "        \"mask\": "));
    RAWFRAME_EXPECT(masksOf(graph) == std::vector{kArmsId});
    // At its defaults it says its trigger alone.
    Graph plain = fighting();
    std::get<OneShotNode>(plain.nodes[3].node) =
        OneShotNode{.base = {.node = 1}, .shots = {State{.name = "strike", .from = {.node = 2}}}, .trigger = kAttack};
    plain.nodes.erase(plain.nodes.begin() + 2);
    const auto kPlain = writeGraph(plain);
    RAWFRAME_EXPECT(kPlain.has_value() && !kPlain->contains("which") && !kPlain->contains("fade") &&
                    readGraph(*kPlain) == plain);

    std::vector<Graph> wrong(10, fighting());
    const auto kNode = [&wrong](std::size_t at) -> OneShotNode& {
        return std::get<OneShotNode>(wrong[at].nodes[3].node);
    };
    kNode(0).shots.clear();
    kNode(1).trigger = 9;
    kNode(2).which = std::int64_t{3};
    kNode(3).fadeOut = -1.0;
    kNode(4).shots[1].name = "base";
    kNode(5).mask = base::Bits128{};
    // A shot that feeds the base too, and one of two shots.
    kNode(6).base.node = 2;
    kNode(7).shots[1].from.node = 2;
    // No number names none of them, which a parameter may not be kept from saying.
    kNode(8).which = std::int64_t{0};
    wrong[9].parameters[1].minimum = 1.0;
    wrong[9].parameters[1].initial = {1.0, 0.0};
    for (const Graph& kGraph : wrong) {
        RAWFRAME_EXPECT(refusedWith(writeGraph(kGraph), AnimationError::GraphInvalid));
    }
    // A clip that loops has no end to fade to.
    RAWFRAME_EXPECT(refusedWith(compiled(fighting(), along(0, 0, Loop::Loop)), AnimationError::GraphInvalid));
}
