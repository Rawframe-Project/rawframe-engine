// How well a figure moves, in numbers: the plaza's strollers, played as the game
// plays them and held against what a walk ought to be. Each number is printed, and
// none may be worse than it is today; a bound that an issue stands by is to come
// down with it.

#include "rawframe/animation/clip.h"
#include "rawframe/animation/graph.h"
#include "rawframe/animation/instance.h"
#include "rawframe/animation/sample.h"
#include "rawframe/animation/skeleton.h"
#include "rawframe/test/files.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>

using namespace rawframe;
using namespace rawframe::animation;

namespace {

using Point = std::array<double, 3>;

constexpr base::Bits128 kIdle{1, 1};
constexpr base::Bits128 kRun{1, 2};
/// The strollers' legs, by their place in the rig, and how long they are.
constexpr std::array<std::size_t, 2> kLegs = {3, 4};
constexpr double kLeg = 1.0;

/// What `read` makes of one of the plaza's documents, which every case stands on.
template <typename Read> auto plaza(const std::string& name, Read read) {
    auto made = read(test::readFile(RAWFRAME_PLAZA + name));
    if (!made.has_value()) {
        std::fprintf(stderr, "cannot read %s%s\n", RAWFRAME_PLAZA, name.c_str());
        std::abort();
    }
    return *std::move(made);
}

std::shared_ptr<const Clip> gait(const std::string& name) {
    return std::make_shared<const Clip>(plaza("stroll/" + name + ".rfanim", [](const std::string& text) {
        return readClip(text);
    }));
}

Skeleton rig() {
    return plaza("stroll/rig.rfanim", [](const std::string& text) {
        return readSkeleton(text);
    });
}

double apart(const Point& one, const Point& other) {
    return std::hypot(one[0] - other[0], one[1] - other[1], one[2] - other[2]);
}

Point turned(const std::array<double, 4>& by, const Point& point) {
    const Point kAcross{2 * ((by[1] * point[2]) - (by[2] * point[1])),
                        2 * ((by[2] * point[0]) - (by[0] * point[2])),
                        2 * ((by[0] * point[1]) - (by[1] * point[0]))};
    return {point[0] + (by[3] * kAcross[0]) + (by[1] * kAcross[2]) - (by[2] * kAcross[1]),
            point[1] + (by[3] * kAcross[1]) + (by[2] * kAcross[0]) - (by[0] * kAcross[2]),
            point[2] + (by[3] * kAcross[2]) + (by[0] * kAcross[1]) - (by[1] * kAcross[0])};
}

/// A figure that plays a graph and goes where its root motion takes it.
class Figure {
public:
    explicit Figure(std::shared_ptr<const CompiledGraph> graph) : instance{std::move(graph)} {
    }

    GraphInstance instance;
    /// How far it went in the last tick, and a leg's length down each bone:
    /// as the figure has it, and as the ground does, which it leaves behind.
    double went = 0;
    std::vector<Point> ends;
    std::vector<Point> before;
    std::vector<Point> slid;

    void advance(double seconds) {
        std::vector<GraphEvent> events;
        instance.advance(seconds, events);
        Pose pose;
        evaluator_.evaluate(instance, pose);
        removeRootMotion(instance.graph(), pose);
        toModelSpace(instance.graph().parents(), pose, model_);
        const Transform& kMove = instance.rootMotion();
        went = std::hypot(kMove.translation[0], kMove.translation[2]);
        before = std::exchange(ends, {});
        slid.clear();
        for (const Transform& bone : model_.bones) {
            const Point kDown = turned(bone.rotation, {0, -kLeg, 0});
            ends.push_back(
                {bone.translation[0] + kDown[0], bone.translation[1] + kDown[1], bone.translation[2] + kDown[2]});
        }
        for (std::size_t bone = 0; bone < before.size(); ++bone) {
            const Point kNow = turned(kMove.rotation, ends[bone]);
            slid.push_back({kMove.translation[0] + kNow[0] - before[bone][0],
                            0,
                            kMove.translation[2] + kNow[2] - before[bone][2]});
        }
    }

    /// The furthest any bone's end went in the last tick, as the figure has it.
    [[nodiscard]] double step() const {
        double most = 0;
        for (std::size_t bone = 0; bone < before.size(); ++bone) {
            most = std::max(most, apart(before[bone], ends[bone]));
        }
        return most;
    }

private:
    PoseEvaluator evaluator_;
    Pose model_;
};

/// The strollers' own graph.
std::shared_ptr<const CompiledGraph> stroll() {
    const Graph kGraph = plaza("stroll.rfanim", [](const std::string& text) {
        return readGraph(text);
    });
    std::vector<NamedClip> clips;
    std::size_t next = 0;
    for (const char* const kName : {"idle", "walk", "run"}) {
        clips.push_back(NamedClip{std::get<ClipNode>(kGraph.nodes[next++].node).clip, gait(kName)});
    }
    return *CompiledGraph::compile(kGraph, rig(), *clips[0].clip->skeleton, clips);
}

} // namespace

RAWFRAME_TEST(AStrollerGoesAsFastAsItIsAsked) {
    const std::shared_ptr<const CompiledGraph> kGraph = stroll();
    const auto kPace = kGraph->parameter("pace");
    RAWFRAME_EXPECT(kPace.has_value());
    double farthestOff = 0;
    double mostSlid = 0;
    for (const double kAsked : {0.4, 0.7, 1.0, 1.4, 2.0, 2.7, 3.4, 4.0}) {
        std::array<double, 2> speeds{};
        for (std::size_t rate = 0; rate < speeds.size(); ++rate) {
            const int kTicks = rate == 0 ? 20 : 60;
            Figure figure{kGraph};
            RAWFRAME_EXPECT(figure.instance.set(*kPace, {kAsked, 0}).has_value());
            double went = 0;
            double slid = 0;
            int steps = 0;
            std::size_t stands = kLegs.size();
            for (int tick = 0; tick < 20 * kTicks; ++tick) {
                figure.advance(1.0 / kTicks);
                if (tick == 0) {
                    continue;
                }
                went += figure.went;
                // The leg that swings back carries it, whatever its height: they have no knees.
                const auto kSwing = [&figure](std::size_t leg) {
                    return figure.ends[kLegs[leg]][2] - figure.before[kLegs[leg]][2];
                };
                const std::size_t kStands = kSwing(0) < kSwing(1) ? 0 : 1;
                steps += kStands != stands ? 1 : 0;
                stands = kStands;
                slid += std::hypot(figure.slid[kLegs[stands]][0], figure.slid[kLegs[stands]][2]);
            }
            speeds[rate] = went * kTicks / ((20 * kTicks) - 1);
            std::printf("asked for %.1f m/s at %d ticks: goes %.3f, a planted foot slides %.1f cm a step\n",
                        kAsked,
                        kTicks,
                        speeds[rate],
                        100 * slid / steps);
            farthestOff = std::max(farthestOff, std::abs(speeds[rate] - kAsked));
            mostSlid = std::max(mostSlid, slid / steps / kAsked);
        }
        RAWFRAME_EXPECT(std::abs(speeds[0] - speeds[1]) < 0.01);
    }
    // Both are #1665's: a perfect walk has nought and nought.
    RAWFRAME_EXPECT(farthestOff < 0.36);
    RAWFRAME_EXPECT(mostSlid < 0.13);
}

RAWFRAME_TEST(ALoopGoesRoundWithoutAStep) {
    for (const char* const kName : {"idle", "walk", "run"}) {
        const std::shared_ptr<const Clip> kClip = gait(kName);
        const Graph kGraph{.parameters = {},
                           .nodes = {GraphNode{.id = 1, .node = ClipNode{.clip = kIdle}},
                                     GraphNode{.id = 2, .node = OutputNode{.pose = {.node = 1}}}},
                           .presentation = {}};
        Figure figure{*CompiledGraph::compile(kGraph, rig(), *kClip->skeleton, std::vector<NamedClip>{{kIdle, kClip}})};
        double round = 0;
        double within = 0;
        double playhead = 0;
        for (int tick = 0; tick < 600; ++tick) {
            figure.advance(1.0 / 60);
            const double kNow = figure.instance.playhead(0);
            double& most = kNow < playhead ? round : within;
            most = std::max(most, figure.step());
            playhead = kNow;
        }
        std::printf("%s: over its seam %.2f cm a tick at the most, elsewhere %.2f\n", kName, 100 * round, 100 * within);
        RAWFRAME_EXPECT(round <= within * 1.05);
    }
}

RAWFRAME_TEST(ATransitionBrokenOffGoesOnFromWhatIsShown) {
    constexpr std::uint64_t kGait = 8;
    const auto kGoes = [](std::string from, std::string to, double when) {
        return Transition{.from = std::move(from),
                          .to = std::move(to),
                          .duration = 0.3,
                          .interruption = Interruption::ByAny,
                          .conditions = {ParameterCondition{.parameter = kGait, .value = when}}};
    };
    const Graph kGraph{
        .parameters = {Parameter{.name = "gait", .id = kGait, .type = ParameterType::Int}},
        .nodes = {GraphNode{.id = 1, .node = ClipNode{.clip = kIdle}},
                  GraphNode{.id = 2, .node = ClipNode{.clip = kRun}},
                  GraphNode{.id = 3,
                            .node = StateMachineNode{.states = {State{.name = "runs", .from = {.node = 2}},
                                                                State{.name = "stands", .from = {.node = 1}}},
                                                     .entry = "stands",
                                                     .transitions = {kGoes("runs", "stands", 0),
                                                                     kGoes("stands", "runs", 1)}}},
                  GraphNode{.id = 4, .node = OutputNode{.pose = {.node = 3}}}},
        .presentation = {}};
    const std::shared_ptr<const Clip> kStands = gait("idle");
    const std::shared_ptr<const CompiledGraph> kMachine = *CompiledGraph::compile(
        kGraph, rig(), *kStands->skeleton, std::vector<NamedClip>{{kIdle, kStands}, {kRun, gait("run")}});
    // Told to run at the tenth tick, and to stand again `after` ticks later.
    const auto kLargest = [&kMachine](int after) {
        Figure figure{kMachine};
        double most = 0;
        for (int tick = 0; tick < 90; ++tick) {
            const bool kRuns = tick >= 10 && tick < 10 + after;
            RAWFRAME_EXPECT(figure.instance.set(ParameterIndex{0}, {kRuns ? 1.0 : 0.0, 0}).has_value());
            figure.advance(1.0 / 60);
            most = std::max(most, figure.step());
        }
        return most;
    };
    const double kWhole = kLargest(40);
    double worst = 0;
    for (const int kAfter : {3, 9, 15}) {
        const double kBroken = kLargest(kAfter);
        std::printf("broken off after %d ticks: %.1f cm in a tick at the most, whole %.1f\n",
                    kAfter,
                    100 * kBroken,
                    100 * kWhole);
        worst = std::max(worst, kBroken);
    }
    RAWFRAME_EXPECT(worst <= kWhole * 1.05);
}
