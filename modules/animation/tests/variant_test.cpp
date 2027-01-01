// A graph's variants: one graph with other clips, as its document and as an
// instance that goes from one to the other plays it.

#include "rawframe/animation/errors.h"
#include "rawframe/animation/instance.h"
#include "rawframe/animation/variant.h"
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
constexpr base::Bits128 kStandId{2, 1};
constexpr base::Bits128 kSwordId{2, 2};
constexpr base::Bits128 kBowId{2, 3};
constexpr base::Bits128 kJabId{2, 4};
constexpr base::Bits128 kPokeId{2, 5};
constexpr std::uint64_t kArmed = 0x6a00000000000001ULL;
constexpr std::uint64_t kHurt = 0x11;

/// The root going along x from nought to `far`, in `seconds`.
std::shared_ptr<const Clip> along(double far, double seconds, std::vector<ClipEvent> events = {}) {
    return std::make_shared<const Clip>(Clip{
        .skeleton = kSkeletonId,
        .duration = seconds,
        .loop = Loop::Clamp,
        .tracks = {Track{.bone = kRoot,
                         .channel = Channel::Translation,
                         .keys = {Key{.time = 0.0, .value = {0, 0, 0}}, Key{.time = seconds, .value = {far, 0, 0}}}}},
        .events = std::move(events)});
}

/// Standing, and what is done with a sword once armed.
Graph fighter() {
    return Graph{.parameters = {Parameter{.name = "armed", .id = kArmed, .type = ParameterType::Bool}},
                 .nodes = {GraphNode{.id = 1, .node = ClipNode{.clip = kStandId}},
                           GraphNode{.id = 2, .node = ClipNode{.clip = kSwordId}},
                           GraphNode{.id = 3,
                                     .node = StateMachineNode{.states = {State{.name = "fights", .from = {.node = 2}},
                                                                         State{.name = "stands", .from = {.node = 1}}},
                                                              .entry = "stands",
                                                              .transitions = {Transition{
                                                                  .from = "stands",
                                                                  .to = "fights",
                                                                  .resetPhase = true,
                                                                  .conditions = {ParameterCondition{.parameter = kArmed,
                                                                                                    .value = 1.0}}}}}},
                           GraphNode{.id = 4, .node = OutputNode{.pose = {.node = 3}}}},
                 .presentation = {}};
}

} // namespace

RAWFRAME_TEST(AVariantIsItsGraphWithOtherClips) {
    const GraphVariant kArcher{.graph = "../fighter.rfanim", .clips = {{2, kBowId}}};
    const auto kText = writeVariant(kArcher);
    RAWFRAME_EXPECT(kText.has_value() && readVariant(*kText) == kArcher &&
                    kText->contains("\"graph\": \"../fighter.rfanim\",\n  \"clips\": {\n    \"0000000000000002\": "));
    Graph expected = fighter();
    std::get<ClipNode>(expected.nodes[1].node).clip = kBowId;
    RAWFRAME_EXPECT(varied(fighter(), kArcher) == expected);
    // A node that is not there, or plays no clip; none, one twice, and no graph.
    RAWFRAME_EXPECT(
        refusedWith(varied(fighter(), {.graph = "a", .clips = {{9, kBowId}}}), AnimationError::GraphInvalid) &&
        refusedWith(varied(fighter(), {.graph = "a", .clips = {{3, kBowId}}}), AnimationError::GraphInvalid));
    for (const GraphVariant& kWrong : {GraphVariant{.graph = "a", .clips = {}},
                                       GraphVariant{.graph = "a", .clips = {{2, kBowId}, {2, kSwordId}}},
                                       GraphVariant{.graph = "", .clips = {{2, kBowId}}},
                                       GraphVariant{.graph = "a", .clips = {{2, {}}}}}) {
        RAWFRAME_EXPECT(refusedWith(writeVariant(kWrong), AnimationError::GraphInvalid));
    }
}

RAWFRAME_TEST(AnInstanceGoesOnInAVariantOfItsGraph) {
    const Skeleton kRig{.bones = {Bone{.target = kRoot, .name = "root", .parent = std::nullopt, .bind = {}}}};
    const std::vector<ClipEvent> kBlow = {ClipEvent{.event = kHurt, .name = "hurt", .time = 0.25, .until = 0.75}};
    const std::vector<NamedClip> kClips{
        {kStandId, along(0, 1)},
        {kSwordId, along(8, 1, kBlow)},
        {kBowId, along(4, 2, kBlow)},
        {kJabId, along(1, 0.765625, {ClipEvent{.event = kHurt, .name = "hurt", .time = 0.765625}})},
        {kPokeId, along(1, 0.5, {ClipEvent{.event = kHurt, .name = "hurt", .time = 0.5}})}};
    const auto kCompiled = [&](const Graph& graph) {
        return *CompiledGraph::compile(graph, kRig, kSkeletonId, kClips);
    };
    const auto kSword = kCompiled(fighter());
    const auto kBow = kCompiled(*varied(fighter(), {.graph = "a", .clips = {{2, kBowId}}}));
    GraphInstance instance{kSword};
    std::vector<GraphEvent> events;
    PoseEvaluator evaluator;
    Pose pose;
    const auto kAt = [&](double seconds) {
        events.clear();
        RAWFRAME_EXPECT(instance.advance(seconds, events));
        evaluator.evaluate(instance, pose);
        return pose.bone(0).translation[0];
    };
    // A clip's samples are compressed, to a tenth of a millimeter.
    const auto kIsAt = [&kAt](double seconds, double place) {
        return std::abs(kAt(seconds) - place) < 2e-4;
    };
    RAWFRAME_EXPECT(instance.set(ParameterIndex{0}, {1.0, 0.0}).has_value());
    RAWFRAME_EXPECT(kIsAt(0.0, 0.0) && kIsAt(0.5, 4.0) && events.size() == 1);
    // Half through its blow with the sword, it is half through with the bow, and what the
    // sword's clip was in has its end.
    events.clear();
    RAWFRAME_EXPECT(instance.become(kBow, events) && events.size() == 1 && events[0].edge == EventEdge::End);
    RAWFRAME_EXPECT(kIsAt(0.0, 2.0) && events.empty() && instance.state(2) == 0);
    RAWFRAME_EXPECT(kIsAt(0.5, 3.0));
    // The clip that both have is as it was, and back it goes the same way.
    RAWFRAME_EXPECT(instance.become(kSword, events) && kIsAt(0.0, 6.0));
    // Another graph is not gone on in.
    Graph other = fighter();
    std::get<StateMachineNode>(other.nodes[2].node).entry = "fights";
    RAWFRAME_EXPECT(!instance.become(kCompiled(other), events) && kIsAt(0.0, 6.0));
    // Ended with one clip it has ended with the next, whose event at its end was heard.
    instance = GraphInstance{kCompiled(*varied(fighter(), {.graph = "a", .clips = {{2, kJabId}}}))};
    RAWFRAME_EXPECT(instance.set(ParameterIndex{0}, {1.0, 0.0}).has_value());
    RAWFRAME_EXPECT(kIsAt(0.0, 0.0) && kIsAt(1.0, 1.0) && events.size() == 1);
    RAWFRAME_EXPECT(instance.become(kCompiled(*varied(fighter(), {.graph = "a", .clips = {{2, kPokeId}}})), events));
    RAWFRAME_EXPECT(kIsAt(0.25, 1.0) && events.empty());
}
