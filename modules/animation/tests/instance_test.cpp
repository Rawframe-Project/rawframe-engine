// Playing graphs: a graph compiled only against its skeleton and the
// clips it is given, weights shared down from the output, rotations
// blended the short way, every playhead moving, and events fired only
// where a node counts.

#include "rawframe/animation/errors.h"
#include "rawframe/animation/instance.h"
#include "rawframe/test/test.h"

#include <cctype>
#include <cmath>
#include <memory>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

using namespace rawframe;
using namespace rawframe::animation;

namespace {

bool refusedWith(const auto& outcome, AnimationError error) {
    return !outcome.has_value() && outcome.error().domain() == kAnimationDomain &&
           outcome.error().code() == code(error);
}

bool near(double a, double b) {
    return std::abs(a - b) <= 1e-6;
}

constexpr base::Bits128 kSkeletonId{7, 7};
constexpr base::Bits128 kRoot{1, 1};
constexpr base::Bits128 kIdleId{2, 1};
constexpr base::Bits128 kWalkId{2, 2};
constexpr std::uint64_t kMove = 0x6a00000000000001ULL;
constexpr std::uint64_t kSpeed = 0x6a00000000000002ULL;
constexpr std::uint64_t kFootstep = 0x5f3a0c2d9e81b746ULL;
constexpr std::uint64_t kIdleNode = 0x1f00000000000001ULL;
constexpr std::uint64_t kWalkNode = 0x1f00000000000002ULL;
constexpr std::uint64_t kBlendNode = 0x3f00000000000003ULL;

Skeleton rig() {
    return Skeleton{.bones = {Bone{.target = kRoot, .name = "root", .parent = std::nullopt, .bind = {}}}};
}

/// Standing still, facing ahead.
std::shared_ptr<const Clip> idle() {
    return std::make_shared<const Clip>(Clip{
        .skeleton = kSkeletonId,
        .duration = 1.0,
        .loop = Loop::Loop,
        .tracks = {Track{.bone = kRoot, .channel = Channel::Translation, .keys = {Key{.time = 0.0, .value = {}}}}}});
}

/// Two metres a second along x, turned a quarter about z, a step at each
/// half second.
std::shared_ptr<const Clip> walk() {
    const double kHalf = std::sqrt(0.5);
    return std::make_shared<const Clip>(Clip{
        .skeleton = kSkeletonId,
        .duration = 1.0,
        .loop = Loop::Loop,
        .tracks = {Track{
                       .bone = kRoot, .channel = Channel::Translation, .keys = {Key{.time = 0.0, .value = {2, 0, 0}}}},
                   Track{.bone = kRoot,
                         .channel = Channel::Rotation,
                         .keys = {Key{.time = 0.0, .value = {0, 0, kHalf, kHalf}}}}},
        .events = {
            ClipEvent{.event = kFootstep, .name = "footstep", .time = 0.0, .relevance = Relevance::Simulation},
            ClipEvent{.event = kFootstep, .name = "footstep", .time = 0.5, .relevance = Relevance::Simulation}}});
}

Graph locomotion() {
    return Graph{
        .parameters = {Parameter{.name = "armed", .id = 0x6a00000000000004ULL, .type = ParameterType::Bool},
                       Parameter{.name = "move", .id = kMove, .minimum = 0.0, .maximum = 1.0},
                       Parameter{.name = "speed", .id = kSpeed, .initial = {1.0, 0.0}},
                       Parameter{.name = "stance", .id = 0x6a00000000000003ULL, .type = ParameterType::Int}},
        .nodes = {GraphNode{.id = kIdleNode, .node = ClipNode{.clip = kIdleId}},
                  GraphNode{.id = kWalkNode, .node = ClipNode{.clip = kWalkId, .speed = ParameterRef{kSpeed}}},
                  GraphNode{.id = kBlendNode,
                            .node = BlendNode{.inputs = {BlendInput{.name = "idle", .from = {.node = kIdleNode}},
                                                         BlendInput{.name = "walk",
                                                                    .from = {.node = kWalkNode},
                                                                    .weight = ParameterRef{kMove}}}}},
                  GraphNode{.id = 0x4f00000000000004ULL, .node = OutputNode{.pose = {.node = kBlendNode}}}},
        .presentation = {}};
}

std::shared_ptr<const CompiledGraph> compiled(const Graph& graph = locomotion()) {
    const std::vector<NamedClip> kClips{{kIdleId, idle()}, {kWalkId, walk()}};
    auto made = CompiledGraph::compile(graph, rig(), kSkeletonId, kClips);
    RAWFRAME_EXPECT(made.has_value());
    return made.has_value() ? *made : nullptr;
}

/// What a refusal says beside its sentence: `key=value ` for each.
std::string saidOf(const result::Error& error) {
    std::string said;
    for (const auto& field : error.context()) {
        said += std::string{field.key} + "=" + std::string{field.value} + " ";
    }
    return said;
}

} // namespace

RAWFRAME_TEST(ARefusedGraphNamesTheNodeAndTheClip) {
    // A track of a bone the skeleton lacks.
    Clip astray = *walk();
    astray.tracks[0].bone = base::Bits128{9, 9};
    const auto kRefused = CompiledGraph::compile(
        locomotion(),
        rig(),
        kSkeletonId,
        std::vector<NamedClip>{
            {.id = kIdleId, .clip = idle(), .other = nullptr, .path = "idle.rfanim"},
            {.id = kWalkId, .clip = std::make_shared<const Clip>(astray), .other = nullptr, .path = "walk.rfanim"}});
    RAWFRAME_EXPECT(!kRefused.has_value() &&
                    saidOf(kRefused.error()) ==
                        "clip=00000000000000020000000000000002 path=walk.rfanim node=1f00000000000002 ");
    // A node out of its form, by whatever of it.
    Graph graph = locomotion();
    std::get<BlendNode>(graph.nodes[2].node).inputs[0].weight = -1.0;
    const auto kWritten = writeGraph(graph);
    RAWFRAME_EXPECT(!kWritten.has_value() && saidOf(kWritten.error()) == "node=3f00000000000003 ");
}

RAWFRAME_TEST(AGraphCompilesOnlyAgainstItsClips) {
    const std::vector<NamedClip> kIdleOnly{{kIdleId, idle()}};
    RAWFRAME_EXPECT(refusedWith(CompiledGraph::compile(locomotion(), rig(), kSkeletonId, kIdleOnly),
                                AnimationError::BindingInvalid));
    const std::vector<NamedClip> kClips{{kIdleId, idle()}, {kWalkId, walk()}};
    RAWFRAME_EXPECT(refusedWith(CompiledGraph::compile(locomotion(), rig(), base::Bits128{7, 8}, kClips),
                                AnimationError::BindingInvalid));
    Graph quarantined = locomotion();
    quarantined.nodes[0].node =
        QuarantinedNode{.type = "studio/nodes/pose@1", .record = "{\"type\":\"studio/nodes/pose@1\"}"};
    RAWFRAME_EXPECT(
        refusedWith(CompiledGraph::compile(quarantined, rig(), kSkeletonId, kClips), AnimationError::GraphInvalid));
    // A clamped clip keyed at its duration cannot be looped by its node.
    Clip ending = *idle();
    ending.loop = Loop::Clamp;
    ending.tracks[0].keys.push_back(Key{.time = 1.0});
    const std::vector<NamedClip> kEnding{{kIdleId, std::make_shared<const Clip>(ending)}, {kWalkId, walk()}};
    Graph looped = locomotion();
    std::get<ClipNode>(looped.nodes[0].node).loop = Loop::Loop;
    RAWFRAME_EXPECT(
        refusedWith(CompiledGraph::compile(looped, rig(), kSkeletonId, kEnding), AnimationError::BindingInvalid));
    // Nodes that play one clip by the same other loop share one copy of it.
    Graph clamped = locomotion();
    for (const std::size_t kNode : {0U, 1U}) {
        clamped.nodes[kNode].node = ClipNode{.clip = kWalkId, .loop = Loop::Clamp};
    }
    const auto kClamped = compiled(clamped);
    const Clip& first = kClamped->steps()[0].clip->clip();
    RAWFRAME_EXPECT(first.loop == Loop::Clamp && &first == &kClamped->steps()[1].clip->clip());
    // Graphs share the one they are given, and what is made of it.
    const std::shared_ptr<const Clip> kHeld = walk();
    const std::array<NamedClip, 1> kShared{NamedClip{.id = kWalkId, .clip = kHeld, .other = *otherLoop(*kHeld)}};
    BoundClips bound;
    const auto kSharing = CompiledGraph::compile(clamped, rig(), kSkeletonId, kShared, {}, {}, &bound);
    const auto kAlso = CompiledGraph::compile(clamped, rig(), kSkeletonId, kShared, {}, {}, &bound);
    RAWFRAME_EXPECT(kSharing.has_value() && kAlso.has_value() &&
                    &(*kSharing)->steps()[0].clip->clip() == &(*kAlso)->steps()[0].clip->clip());
    // What a script and replication name resolve; what they do not, does not.
    const auto kGraph = compiled();
    RAWFRAME_EXPECT(kGraph->parameter("move") == ParameterIndex{1});
    RAWFRAME_EXPECT(kGraph->parameter(kSpeed) == ParameterIndex{2});
    RAWFRAME_EXPECT(!kGraph->parameter("run").has_value() && !kGraph->parameter(std::uint64_t{9}).has_value());
    RAWFRAME_EXPECT(kGraph->steps().size() == 3);
}

RAWFRAME_TEST(ParametersHoldTheirTypeAndBounds) {
    GraphInstance instance{compiled()};
    const ParameterIndex kMoveAt = *instance.graph().parameter("move");
    const ParameterIndex kStance = *instance.graph().parameter("stance");
    const ParameterIndex kArmed = *instance.graph().parameter("armed");
    RAWFRAME_EXPECT(instance.get(*instance.graph().parameter("speed")) == (ParameterValue{1.0, 0.0}));
    RAWFRAME_EXPECT(instance.set(kMoveAt, {3.0, 0.0}).has_value() && instance.get(kMoveAt)[0] == 1.0);
    RAWFRAME_EXPECT(instance.set(kMoveAt, {-3.0, 0.0}).has_value() && instance.get(kMoveAt)[0] == 0.0);
    RAWFRAME_EXPECT(instance.set(kStance, {-4.0, 0.0}).has_value() && instance.get(kStance)[0] == -4.0);
    for (const auto& [kAt, kValue] : {std::pair{kMoveAt, ParameterValue{std::nan(""), 0.0}},
                                      std::pair{kMoveAt, ParameterValue{0.5, 1.0}},
                                      std::pair{kStance, ParameterValue{1.5, 0.0}},
                                      std::pair{kArmed, ParameterValue{2.0, 0.0}},
                                      std::pair{ParameterIndex{9}, ParameterValue{}}}) {
        RAWFRAME_EXPECT(refusedWith(instance.set(kAt, kValue), AnimationError::GraphInvalid));
    }
}

RAWFRAME_TEST(ABlendWeighsItsInputsAndTurnsTheShortWay) {
    GraphInstance instance{compiled()};
    PoseEvaluator evaluator;
    Pose pose;
    std::vector<GraphEvent> events;
    RAWFRAME_EXPECT(instance.set(*instance.graph().parameter("move"), {0.25, 0.0}).has_value());
    RAWFRAME_EXPECT(instance.advance(0.0, events));
    evaluator.evaluate(instance, pose);
    // Weights 1 and 0.25, normalized.
    RAWFRAME_EXPECT(pose.size() == 1 && near(pose.bone(0).translation[0], 0.4));
    RAWFRAME_EXPECT(instance.weight(0) == 0.8 && instance.weight(1) == 0.2 && instance.weight(2) == 1.0);
    // Halfway between facing ahead and a quarter turn is an eighth turn.
    RAWFRAME_EXPECT(instance.set(*instance.graph().parameter("move"), {1.0, 0.0}).has_value());
    RAWFRAME_EXPECT(instance.advance(0.0, events));
    evaluator.evaluate(instance, pose);
    RAWFRAME_EXPECT(near(pose.bone(0).rotation[2], std::sin(std::numbers::pi / 8.0)) &&
                    near(pose.bone(0).rotation[3], std::cos(std::numbers::pi / 8.0)));
    // Nothing weighed: shared evenly.
    Graph unweighed = locomotion();
    std::get<BlendNode>(unweighed.nodes[2].node).inputs[0].weight = 0.0;
    GraphInstance even{compiled(unweighed)};
    RAWFRAME_EXPECT(even.advance(0.0, events));
    RAWFRAME_EXPECT(even.weight(0) == 0.5 && even.weight(1) == 0.5);
    RAWFRAME_EXPECT(events.empty());
}

RAWFRAME_TEST(EveryPlayheadMovesButOnlyWeighedNodesFire) {
    GraphInstance instance{compiled()};
    std::vector<GraphEvent> events;
    // Standing: the walk keeps time without a step heard.
    RAWFRAME_EXPECT(instance.advance(0.75, events));
    RAWFRAME_EXPECT(events.empty() && instance.playhead(1) == 0.75);
    // Walking at double speed: through the wrap and the next half second.
    RAWFRAME_EXPECT(instance.set(*instance.graph().parameter("move"), {1.0, 0.0}).has_value());
    RAWFRAME_EXPECT(instance.set(*instance.graph().parameter("speed"), {2.0, 0.0}).has_value());
    RAWFRAME_EXPECT(instance.advance(0.5, events));
    RAWFRAME_EXPECT(instance.playhead(1) == 0.75 && instance.playhead(0) == 0.25);
    const GraphEvent kStep{.event = kFootstep, .relevance = Relevance::Simulation, .reverse = false, .weight = 0.5};
    RAWFRAME_EXPECT(events == (std::vector<GraphEvent>{kStep, kStep}));
    // Backwards, marked so.
    events.clear();
    RAWFRAME_EXPECT(instance.set(*instance.graph().parameter("speed"), {-1.0, 0.0}).has_value());
    RAWFRAME_EXPECT(instance.advance(0.5, events));
    RAWFRAME_EXPECT(events.size() == 1 && events[0].reverse && instance.playhead(1) == 0.25);
    // Past the limit, the advance says so.
    const std::vector<NamedClip> kClips{{kIdleId, idle()}, {kWalkId, walk()}};
    GraphInstance bounded{*CompiledGraph::compile(locomotion(), rig(), kSkeletonId, kClips, {}, {.maximumEvents = 3})};
    RAWFRAME_EXPECT(bounded.set(*bounded.graph().parameter("move"), {1.0, 0.0}).has_value());
    events.clear();
    RAWFRAME_EXPECT(!bounded.advance(10.0, events) && events.size() == 3);
}

RAWFRAME_TEST(EveryBeginOfAnEventHasItsOneEnd) {
    // A blade that hurts from a quarter to a half of the walk, and dust from three
    // quarters over the wrap to an eighth.
    constexpr std::uint64_t kHurt = 0x11;
    constexpr std::uint64_t kDust = 0x22;
    constexpr std::uint64_t kStruck = 0x33;
    Clip swinging = *walk();
    swinging.events = {ClipEvent{.event = kHurt, .name = "hurt", .time = 0.25, .until = 0.5},
                       ClipEvent{.event = kDust, .name = "dust", .time = 0.75, .until = 0.125}};
    const std::vector<NamedClip> kClips{{kIdleId, idle()}, {kWalkId, std::make_shared<const Clip>(swinging)}};
    const auto kGraph = *CompiledGraph::compile(locomotion(), rig(), kSkeletonId, kClips);
    // What an advance told, a letter each: h and H for the blade's begin and end, d and
    // D for the dust's.
    const auto kTold = [](GraphInstance& instance, double delta) {
        std::vector<GraphEvent> events;
        static_cast<void>(instance.advance(delta, events));
        std::string told;
        for (const GraphEvent& event : events) {
            RAWFRAME_EXPECT(event.edge != EventEdge::Moment);
            told += event.event == kHurt ? 'h' : 'd';
            told.back() = static_cast<char>(event.edge == EventEdge::End ? std::toupper(told.back()) : told.back());
        }
        return told;
    };
    const auto kSet = [](GraphInstance& instance, std::string_view name, double value) {
        RAWFRAME_EXPECT(instance.set(*instance.graph().parameter(name), {value, 0.0}).has_value());
    };
    GraphInstance played{kGraph};
    kSet(played, "move", 1.0);
    // It starts in the dust of the round before. Then through each edge, one at a time.
    RAWFRAME_EXPECT(kTold(played, 0.0625) == "d" && kTold(played, 0.125) == "D");
    RAWFRAME_EXPECT(kTold(played, 0.125) == "h" && played.during(kHurt) == 0.5 && !played.during(kDust).has_value());
    RAWFRAME_EXPECT(kTold(played, 0.0625).empty() && kTold(played, 0.25) == "H" && !played.during(kHurt).has_value());
    // Blended out in the midst of the dust, and in again.
    RAWFRAME_EXPECT(kTold(played, 0.1875) == "d");
    kSet(played, "move", 0.0);
    RAWFRAME_EXPECT(kTold(played, 0.03125) == "D" && kTold(played, 0.03125).empty());
    kSet(played, "move", 1.0);
    RAWFRAME_EXPECT(kTold(played, 0.03125) == "d" && kTold(played, 0.25) == "D");
    // One passed whole, forwards and backwards, and a round and a half at once.
    RAWFRAME_EXPECT(kTold(played, 0.5) == "hH");
    kSet(played, "speed", -1.0);
    RAWFRAME_EXPECT(kTold(played, 0.5) == "hH");
    kSet(played, "speed", 1.0);
    RAWFRAME_EXPECT(kTold(played, 1.25) == "hdHhD");
    // Dropped in the midst of one, it says so once.
    std::vector<GraphEvent> ended;
    played.leave(ended);
    RAWFRAME_EXPECT(ended.size() == 1 && ended[0].event == kHurt && ended[0].edge == EventEdge::End);
    played.leave(ended);
    RAWFRAME_EXPECT(ended.size() == 1);
    // A blow struck again, by a state on the same clip, ends what the first was in and
    // begins it anew, though it counts all the time; one shorter than a step has both.
    Clip blow = *walk();
    blow.events = {ClipEvent{.event = kHurt, .name = "hurt", .time = 0.0, .until = 0.375},
                   ClipEvent{.event = kDust, .name = "dust", .time = 0.0, .until = 0.0625}};
    const auto kStrike = [](std::string_view from, std::string_view to, double which) {
        return Transition{.from = std::string{from},
                          .to = std::string{to},
                          .resetPhase = true,
                          .conditions = {ParameterCondition{.parameter = kStruck, .value = which}}};
    };
    const Graph kBlows{
        .parameters = {Parameter{.name = "struck", .id = kStruck}},
        .nodes = {GraphNode{.id = 1, .node = ClipNode{.clip = kWalkId}},
                  GraphNode{.id = 2,
                            .node = StateMachineNode{.states = {State{.name = "even", .from = {.node = 1}},
                                                                State{.name = "odd", .from = {.node = 1}}},
                                                     .entry = "even",
                                                     .transitions = {kStrike("even", "odd", 1.0),
                                                                     kStrike("odd", "even", 0.0)}}},
                  GraphNode{.id = 3, .node = OutputNode{.pose = {.node = 2}}}},
        .presentation = {}};
    const std::vector<NamedClip> kBlow{{kWalkId, std::make_shared<const Clip>(blow)}};
    GraphInstance struck{*CompiledGraph::compile(kBlows, rig(), kSkeletonId, kBlow)};
    RAWFRAME_EXPECT(kTold(struck, 0.125) == "hdD");
    kSet(struck, "struck", 1.0);
    RAWFRAME_EXPECT(kTold(struck, 0.125).empty() && kTold(struck, 0.125) == "HhdD");
    RAWFRAME_EXPECT(struck.during(kHurt) == 1.0 && kTold(struck, 0.125).empty() && kTold(struck, 0.25) == "H");
    // What finds no room is told by the next.
    GraphInstance bounded{*CompiledGraph::compile(locomotion(), rig(), kSkeletonId, kClips, {}, {.maximumEvents = 1})};
    kSet(bounded, "move", 1.0);
    RAWFRAME_EXPECT(kTold(bounded, 0.0625) == "d" && kTold(bounded, 0.25) == "h" && kTold(bounded, 0.0625) == "D");
}

RAWFRAME_TEST(TwoInstancesOfOneGraphAgree) {
    const auto kGraph = compiled();
    GraphInstance first{kGraph};
    GraphInstance second{kGraph};
    PoseEvaluator evaluator;
    std::vector<GraphEvent> firstEvents;
    std::vector<GraphEvent> secondEvents;
    Pose firstPose;
    Pose secondPose;
    for (int tick = 0; tick < 120; ++tick) {
        const ParameterValue kMoving{0.5 + (0.5 * std::sin(tick / 10.0)), 0.0};
        for (GraphInstance* instance : {&first, &second}) {
            RAWFRAME_EXPECT(instance->set(*kGraph->parameter("move"), kMoving).has_value());
        }
        RAWFRAME_EXPECT(first.advance(1.0 / 60.0, firstEvents) && second.advance(1.0 / 60.0, secondEvents));
        evaluator.evaluate(first, firstPose);
        evaluator.evaluate(second, secondPose);
        RAWFRAME_EXPECT(firstPose == secondPose);
    }
    RAWFRAME_EXPECT(firstEvents == secondEvents && firstEvents.size() == 4);
}

RAWFRAME_TEST(AMaskTakesItsBonesFromInsideAndTheRestFromOutside) {
    constexpr base::Bits128 kArm{1, 2};
    constexpr base::Bits128 kWaveId{2, 3};
    constexpr base::Bits128 kStandId{2, 4};
    constexpr base::Bits128 kUpperId{3, 1};
    constexpr std::uint64_t kBreath = 0x5f00000000000001ULL;
    const Skeleton kBody{
        .bones = {Bone{.target = kRoot, .name = "root", .parent = std::nullopt, .bind = {}},
                  Bone{.target = kArm, .name = "arm", .parent = BoneIndex{0}, .bind = {.translation = {1, 0, 0}}}}};
    // Waving: the root five metres along, the arm raised. Standing: the
    // root at rest, breathing at a quarter second.
    const auto kWave = std::make_shared<const Clip>(
        Clip{.skeleton = kSkeletonId,
             .duration = 1.0,
             .loop = Loop::Loop,
             .tracks = {Track{.bone = kRoot, .channel = Channel::Translation, .keys = {Key{.value = {5, 0, 0}}}},
                        Track{.bone = kArm, .channel = Channel::Translation, .keys = {Key{.value = {0, 1, 0}}}}}});
    const auto kStand = std::make_shared<const Clip>(
        Clip{.skeleton = kSkeletonId,
             .duration = 1.0,
             .loop = Loop::Loop,
             .tracks = {Track{.bone = kRoot, .channel = Channel::Translation, .keys = {Key{.value = {}}}}},
             .events = {ClipEvent{.event = kBreath, .name = "breath", .time = 0.25}}});
    const auto kMaskOf = [](double weight) {
        return std::make_shared<const Mask>(Mask{
            .skeleton = kSkeletonId, .chains = {MaskChain{.root = {1, 2}, .descendants = true, .weight = weight}}});
    };
    const Graph kGraph{
        .parameters = {},
        .nodes = {GraphNode{.id = 1, .node = ClipNode{.clip = kWaveId}},
                  GraphNode{.id = 2, .node = ClipNode{.clip = kStandId}},
                  GraphNode{.id = 3, .node = MaskNode{.mask = kUpperId, .inside = {.node = 1}, .outside = {.node = 2}}},
                  GraphNode{.id = 4, .node = OutputNode{.pose = {.node = 3}}}},
        .presentation = {}};
    RAWFRAME_EXPECT(masksOf(kGraph) == std::vector<base::Bits128>{kUpperId});
    const auto kText = writeGraph(kGraph);
    RAWFRAME_EXPECT(kText.has_value() && readGraph(*kText).has_value() && *readGraph(*kText) == kGraph);
    const std::vector<NamedClip> kClips{{kWaveId, kWave}, {kStandId, kStand}};
    const auto kPlay = [&](double weight, std::vector<GraphEvent>& events) {
        const std::vector<NamedMask> kMasks{{kUpperId, kMaskOf(weight)}};
        GraphInstance instance{*CompiledGraph::compile(kGraph, kBody, kSkeletonId, kClips, kMasks)};
        RAWFRAME_EXPECT(instance.advance(0.5, events));
        Pose pose;
        PoseEvaluator{}.evaluate(instance, pose);
        return pose;
    };
    // The arm waves; the root stands, and its breath is heard.
    std::vector<GraphEvent> events;
    const Pose kWhole = kPlay(1.0, events);
    RAWFRAME_EXPECT(kWhole.bone(0).translation[0] == 0.0 && kWhole.bone(1).translation[1] == 1.0 &&
                    kWhole.bone(1).translation[0] == 0.0);
    RAWFRAME_EXPECT(events.size() == 1 && events[0].event == kBreath);
    // At half, the arm halfway between its bind and its wave.
    events.clear();
    const Pose kHalf = kPlay(0.5, events);
    RAWFRAME_EXPECT(near(kHalf.bone(1).translation[0], 0.5) && near(kHalf.bone(1).translation[1], 0.5) &&
                    kHalf.bone(0).translation[0] == 0.0);
    // Posing the root alone, the arm keeps its bind pose.
    {
        const std::vector<NamedMask> kMasks{{kUpperId, kMaskOf(1.0)}};
        GraphInstance instance{*CompiledGraph::compile(kGraph, kBody, kSkeletonId, kClips, kMasks)};
        RAWFRAME_EXPECT(instance.advance(0.5, events));
        Pose pose;
        const std::vector<std::uint8_t> kRootOnly{1, 0};
        PoseEvaluator{}.evaluate(instance, pose, kRootOnly);
        RAWFRAME_EXPECT(pose.bone(1).translation[0] == 1.0 && pose.bone(1).translation[1] == 0.0);
        // None at all is none, and not every one.
        PoseEvaluator{}.evaluate(instance, pose, std::vector<std::uint8_t>{0, 0});
        RAWFRAME_EXPECT(pose == instance.graph().bindPose());
    }
    // Without its mask, or with another skeleton's, the graph does not
    // compile.
    RAWFRAME_EXPECT(
        refusedWith(CompiledGraph::compile(kGraph, kBody, kSkeletonId, kClips), AnimationError::BindingInvalid));
    const std::vector<NamedMask> kOther{
        {kUpperId, std::make_shared<const Mask>(Mask{.skeleton = {7, 8}, .chains = {MaskChain{.root = kArm}}})}};
    RAWFRAME_EXPECT(refusedWith(CompiledGraph::compile(kGraph, kBody, kSkeletonId, kClips, kOther),
                                AnimationError::BindingInvalid));
}
