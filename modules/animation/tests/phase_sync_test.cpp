// Phase sync: a blend's or blend space's clip inputs
// play at one phase, a leader's, weighed or declared, and followers fire
// the events they cross on the way.

#include "rawframe/animation/errors.h"
#include "rawframe/animation/instance.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::animation;

namespace {

bool refusedWith(const auto& outcome, AnimationError error) {
    return !outcome.has_value() && outcome.error().domain() == kAnimationDomain &&
           outcome.error().code() == code(error);
}

bool near(double a, double b) {
    return std::abs(a - b) <= 1e-12;
}

constexpr base::Bits128 kSkeletonId{7, 7};
constexpr base::Bits128 kRoot{1, 1};
constexpr base::Bits128 kWalkId{2, 1};
constexpr base::Bits128 kRunId{2, 2};
constexpr std::uint64_t kStride = 0x5f3a0c2d9e81b746ULL;
constexpr std::uint64_t kPace = 0x6a00000000000001ULL;

Skeleton rig() {
    return Skeleton{.bones = {Bone{.target = kRoot, .name = "root", .parent = std::nullopt, .bind = {}}}};
}

/// A looping cycle of `duration` seconds with a stride at its middle.
std::shared_ptr<const Clip> cycle(double duration) {
    return std::make_shared<const Clip>(
        Clip{.skeleton = kSkeletonId,
             .duration = duration,
             .loop = Loop::Loop,
             .tracks = {Track{.bone = kRoot, .channel = Channel::Translation, .keys = {Key{.value = {}}}}},
             .events = {ClipEvent{.event = kStride, .name = "stride", .time = duration / 2.0}}});
}

/// A walk of a second (node 1) and a run of two (node 2), blended by
/// `pace` (the run's weight, the walk's being one) with `sync`.
Graph locomotion(std::optional<PhaseSync> sync) {
    return Graph{.parameters = {Parameter{.name = "pace", .id = kPace, .initial = {0.25, 0.0}}},
                 .nodes = {GraphNode{.id = 1, .node = ClipNode{.clip = kWalkId}},
                           GraphNode{.id = 2, .node = ClipNode{.clip = kRunId, .speed = 3.0}},
                           GraphNode{.id = 3,
                                     .node = BlendNode{.inputs = {BlendInput{.name = "run",
                                                                             .from = {.node = 2},
                                                                             .weight = ParameterRef{kPace}},
                                                                  BlendInput{.name = "walk", .from = {.node = 1}}},
                                                       .phaseSync = std::move(sync)}},
                           GraphNode{.id = 4, .node = OutputNode{.pose = {.node = 3}}}},
                 .presentation = {}};
}

/// The walk's playhead, and the run's.
double walkAt(const GraphInstance& instance) {
    return instance.playhead(*instance.graph().step(1));
}
double runAt(const GraphInstance& instance) {
    return instance.playhead(*instance.graph().step(2));
}

GraphInstance playing(const Graph& graph) {
    const std::vector<NamedClip> kClips{{kWalkId, cycle(1.0)}, {kRunId, cycle(2.0)}};
    return GraphInstance{*CompiledGraph::compile(graph, rig(), kSkeletonId, kClips)};
}

} // namespace

RAWFRAME_TEST(PhaseSyncHasOneText) {
    for (const std::optional<PhaseSync>& kSync :
         {std::optional{PhaseSync{}}, std::optional{PhaseSync{.leader = PhaseLeader::Declared, .input = "run"}}}) {
        const auto kText = writeGraph(locomotion(kSync));
        RAWFRAME_EXPECT(kText.has_value() && readGraph(*kText) == locomotion(kSync));
    }
    const auto kDeclared = writeGraph(locomotion(PhaseSync{.leader = PhaseLeader::Declared, .input = "run"}));
    RAWFRAME_EXPECT(kDeclared.has_value() &&
                    kDeclared->contains("\"params\": {\n        \"leader\": \"run\",\n        \"phaseSync\": "
                                        "\"declared_leader\",\n        \"weights\": {"));
    // A leader it lacks, or a weighed one naming one.
    RAWFRAME_EXPECT(refusedWith(writeGraph(locomotion(PhaseSync{.leader = PhaseLeader::Declared, .input = "jog"})),
                                AnimationError::GraphInvalid));
    RAWFRAME_EXPECT(refusedWith(writeGraph(locomotion(PhaseSync{.leader = PhaseLeader::Weight, .input = "run"})),
                                AnimationError::GraphInvalid));
    // A declared leader that is no clip cannot be played.
    Graph nested = locomotion(PhaseSync{.leader = PhaseLeader::Declared, .input = "walk"});
    std::get<BlendNode>(nested.nodes[2].node).inputs[1].from.node = 5;
    nested.nodes.push_back(
        GraphNode{.id = 5, .node = BlendNode{.inputs = {BlendInput{.name = "only", .from = {.node = 1}}}}});
    const std::vector<NamedClip> kClips{{kWalkId, cycle(1.0)}, {kRunId, cycle(2.0)}};
    RAWFRAME_EXPECT(
        refusedWith(CompiledGraph::compile(nested, rig(), kSkeletonId, kClips), AnimationError::GraphInvalid));
}

RAWFRAME_TEST(FollowersPlayAtTheLeadersPhase) {
    // Unsynced, the run moves at its own speed of three.
    GraphInstance free = playing(locomotion(std::nullopt));
    std::vector<GraphEvent> events;
    RAWFRAME_EXPECT(free.advance(0.25, events));
    RAWFRAME_EXPECT(near(walkAt(free), 0.25) && near(runAt(free), 0.75));
    // Weighed alike, they go round by the sum of their speeds over that of their lengths,
    // four to three, so a quarter second is a third of the way through both.
    GraphInstance weighed = playing(locomotion(PhaseSync{}));
    RAWFRAME_EXPECT(weighed.set(ParameterIndex{0}, {1.0, 0.0}).has_value());
    RAWFRAME_EXPECT(weighed.advance(0.25, events));
    RAWFRAME_EXPECT(near(walkAt(weighed), 1.0 / 3.0) && near(runAt(weighed), 2.0 / 3.0));
    // Past the middle, both stride once, the run at its own middle.
    events.clear();
    RAWFRAME_EXPECT(weighed.advance(0.25, events) && events.size() == 2);
    RAWFRAME_EXPECT(near(runAt(weighed), 4.0 / 3.0));
    // Neither leads at once as the run comes to weigh more: 2.6 over 1.8.
    RAWFRAME_EXPECT(weighed.set(ParameterIndex{0}, {4.0, 0.0}).has_value());
    RAWFRAME_EXPECT(weighed.advance(0.18, events));
    RAWFRAME_EXPECT(near(walkAt(weighed), (2.0 / 3.0) + 0.26) && near(runAt(weighed), 2.0 * walkAt(weighed)));
    // The walk alone goes at its own.
    RAWFRAME_EXPECT(weighed.set(ParameterIndex{0}, {0.0, 0.0}).has_value());
    RAWFRAME_EXPECT(weighed.advance(0.05, events));
    RAWFRAME_EXPECT(near(walkAt(weighed), (2.0 / 3.0) + 0.31));
    // Declared: the run leads whatever it weighs.
    GraphInstance declared = playing(locomotion(PhaseSync{.leader = PhaseLeader::Declared, .input = "run"}));
    RAWFRAME_EXPECT(declared.advance(0.25, events));
    RAWFRAME_EXPECT(near(runAt(declared), 0.75) && near(walkAt(declared), 0.375));
}

RAWFRAME_TEST(FeetFallTogetherByTheirMarkers) {
    const auto kMarked = [](double duration, std::vector<SyncMarker> markers) {
        Clip clip = *cycle(duration);
        clip.syncMarkers = std::move(markers);
        return std::make_shared<const Clip>(std::move(clip));
    };
    const auto kPlays = [](std::shared_ptr<const Clip> walk, std::shared_ptr<const Clip> run, double pace) {
        const std::vector<NamedClip> kClips{{kWalkId, std::move(walk)}, {kRunId, std::move(run)}};
        const auto kGraph = CompiledGraph::compile(locomotion(PhaseSync{}), rig(), kSkeletonId, kClips);
        std::optional<GraphInstance> made;
        if (kGraph.has_value()) {
            made.emplace(*kGraph);
            RAWFRAME_EXPECT(made->set(ParameterIndex{0}, {pace, 0.0}).has_value());
        }
        return made;
    };
    // The walk leads, whose feet fall at 0.2 and 0.6 s; the run's at 1.8, past its end
    // from the other, and 0.8. A mark that the walk lacks says nothing.
    const auto kWalk = kMarked(1.0, {{.name = "left", .time = 0.2}, {.name = "right", .time = 0.6}});
    const auto kRun =
        kMarked(2.0, {{.name = "right", .time = 0.8}, {.name = "up", .time = 1.0}, {.name = "left", .time = 1.8}});
    std::vector<GraphEvent> events;
    auto both = kPlays(kWalk, kRun, 0.25);
    RAWFRAME_EXPECT(both.has_value());
    for (int tick = 0; tick < 200; ++tick) {
        RAWFRAME_EXPECT(both->advance(0.0137, events));
        const double kAt = walkAt(*both);
        const double kSince = kAt < 0.2 ? kAt + 0.8 : kAt - 0.2;
        const double kWanted = kSince < 0.4 ? 1.8 + (kSince / 0.4) : 0.8 + ((kSince - 0.4) / 0.6);
        RAWFRAME_EXPECT(std::abs(std::remainder(runAt(*both) - kWanted, 2.0)) < 1e-9);
    }
    // A run of two cycles beside a walk of one keeps to its own, and its feet to the walk's.
    const auto kTwice = kMarked(2.0,
                                {{.name = "left", .time = 0.2},
                                 {.name = "right", .time = 0.6},
                                 {.name = "left", .time = 1.2},
                                 {.name = "right", .time = 1.6}});
    auto twice = kPlays(kWalk, kTwice, 0.25);
    double most = 0;
    double before = 0;
    for (int tick = 0; tick < 300; ++tick) {
        RAWFRAME_EXPECT(twice->advance(0.0137, events));
        const double kNow = runAt(*twice);
        RAWFRAME_EXPECT(std::abs(std::remainder(kNow - walkAt(*twice), 1.0)) < 1e-9);
        RAWFRAME_EXPECT(tick == 0 || std::abs(std::remainder(kNow - before, 2.0)) < 0.1);
        most = std::max(most, kNow);
        before = kNow;
    }
    RAWFRAME_EXPECT(most > 1.9);
    // One that has none stands beside gaits that do: it plays by itself.
    auto stands = kPlays(kWalk, cycle(2.0), 0.25);
    RAWFRAME_EXPECT(stands->advance(0.1, events) && near(runAt(*stands), 0.3) && near(walkAt(*stands), 0.1));
    // Feet that fall in another order, at one time, or none that both have, are refused.
    const auto kThree = [&kMarked](const char* second, const char* third) {
        return kMarked(1.0, {{.name = "a", .time = 0.1}, {.name = second, .time = 0.2}, {.name = third, .time = 0.3}});
    };
    RAWFRAME_EXPECT(!kPlays(kThree("b", "c"), kThree("c", "b"), 1.0).has_value());
    RAWFRAME_EXPECT(
        !kPlays(kWalk, kMarked(1.0, {{.name = "left", .time = 0.2}, {.name = "right", .time = 0.2}}), 1.0).has_value());
    RAWFRAME_EXPECT(!kPlays(kWalk, kMarked(1.0, {{.name = "up", .time = 0.2}}), 1.0).has_value());
    // A walk and a run that come to a stop play once: from their beginnings to their ends,
    // where both stay, and what is told at the run's beginning is told once.
    const auto kOnce = [](const std::shared_ptr<const Clip>& from, double event) {
        Clip clip = *from;
        clip.loop = Loop::Clamp;
        clip.events[0].time = event;
        return std::make_shared<const Clip>(std::move(clip));
    };
    const auto kStops = kOnce(kWalk, 0.5);
    const auto kRunStops = kOnce(kMarked(2.0, {{.name = "left", .time = 0.1}, {.name = "right", .time = 0.8}}), 0.05);
    auto stops = kPlays(kStops, kRunStops, 0.25);
    RAWFRAME_EXPECT(stops.has_value());
    events.clear();
    for (int tick = 0; tick < 200; ++tick) {
        RAWFRAME_EXPECT(stops->advance(0.0137, events));
        const double kAt = walkAt(*stops);
        const double kWanted = kAt < 0.2 ? kAt / 2 : kAt < 0.6 ? 0.1 + ((kAt - 0.2) * 1.75) : 0.8 + ((kAt - 0.6) * 3);
        RAWFRAME_EXPECT(std::abs(runAt(*stops) - kWanted) < 1e-9);
    }
    RAWFRAME_EXPECT(runAt(*stops) == 2.0 && walkAt(*stops) == 1.0 && events.size() == 2);
    // Beside one that goes round it has no end to share.
    RAWFRAME_EXPECT(!kPlays(kWalk, kRunStops, 0.25).has_value());
}

RAWFRAME_TEST(AFollowersStepIsHeardOnceEachTimeRound) {
    // Steps where the feet fall, over ten minutes; a leader that is declared goes at its
    // own pace, so ticks end on its feet, where a follower rounds to one side or the other.
    const auto kSteps = [](double duration, double first, double second, bool marked) {
        Clip clip = *cycle(duration);
        clip.events = {ClipEvent{.event = kStride, .name = "left", .time = first},
                       ClipEvent{.event = kStride + 1, .name = "right", .time = second}};
        if (marked) {
            clip.syncMarkers = {{.name = "left", .time = first}, {.name = "right", .time = second}};
        }
        return std::make_shared<const Clip>(std::move(clip));
    };
    for (const auto& [kMarked, kSync] :
         {std::pair{true, PhaseSync{}},
          std::pair{false, PhaseSync{}},
          std::pair{true, PhaseSync{.leader = PhaseLeader::Declared, .input = "walk"}},
          std::pair{false, PhaseSync{.leader = PhaseLeader::Declared, .input = "walk"}}}) {
        for (const double kDelta : {1.0 / 60, 1.0 / 20, 0.0137}) {
            const std::vector<NamedClip> kClips{
                {kWalkId, kSteps(1.0, 0.2, 0.6, kMarked)},
                {kRunId, kSteps(0.7, kMarked ? 0.1 : 0.14, kMarked ? 0.5 : 0.42, kMarked)}};
            GraphInstance instance{*CompiledGraph::compile(locomotion(kSync), rig(), kSkeletonId, kClips)};
            std::array<int, 2> heard{};
            std::vector<GraphEvent> events;
            for (int tick = 0; tick < static_cast<int>(600 / kDelta); ++tick) {
                events.clear();
                RAWFRAME_EXPECT(instance.advance(kDelta, events));
                std::array<int, 2> now{};
                for (const GraphEvent& event : events) {
                    ++now[event.weight > 0.5 ? 0 : 1];
                }
                heard[0] += now[0];
                heard[1] += now[1];
            }
            std::printf("%s, %.4f s a tick: the leader %d steps, its follower %d\n",
                        kMarked ? "by markers" : "by length",
                        kDelta,
                        heard[0],
                        heard[1]);
            RAWFRAME_EXPECT(std::abs(heard[0] - heard[1]) <= 1);
        }
    }
}
