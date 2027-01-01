// Blend spaces: points on a line or a plane as the graph
// document holds them, a declared triangulation checked where it is read,
// and weights shared by where the position is among the points.

#include "rawframe/animation/errors.h"
#include "rawframe/animation/instance.h"
#include "rawframe/test/mutations.h"
#include "rawframe/test/test.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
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
constexpr std::uint64_t kSpeed = 0x6a00000000000001ULL;
constexpr std::uint64_t kHeading = 0x6a00000000000002ULL;

Skeleton rig() {
    return Skeleton{.bones = {Bone{.target = kRoot, .name = "root", .parent = std::nullopt, .bind = {}}}};
}

/// A clip holding the root at `x` along x and `y` along y.
NamedClip holding(std::uint64_t low, double x, double y) {
    return NamedClip{
        .id = base::Bits128{2, low},
        .clip = std::make_shared<const Clip>(
            Clip{.skeleton = kSkeletonId,
                 .duration = 1.0,
                 .loop = Loop::Loop,
                 .tracks = {Track{
                     .bone = kRoot, .channel = Channel::Translation, .keys = {Key{.value = {x, y, 0.0, 0.0}}}}}})};
}

/// Clip nodes 1 to `count`, each holding its clip `2, n`.
std::vector<GraphNode> clipNodes(std::uint64_t count) {
    std::vector<GraphNode> made;
    for (std::uint64_t at = 1; at <= count; ++at) {
        made.push_back(GraphNode{.id = at, .node = ClipNode{.clip = base::Bits128{2, at}}});
    }
    return made;
}

/// Idle at 0, walk at 1.5, run at 4, by `speed`.
Graph line() {
    Graph made{.parameters = {Parameter{.name = "speed", .id = kSpeed}}, .nodes = clipNodes(3), .presentation = {}};
    made.nodes.push_back(GraphNode{
        .id = 0x10,
        .node = BlendSpace1DNode{.position = ParameterRef{kSpeed},
                                 .points = {BlendSpacePoint{.name = "idle", .from = {.node = 1}, .at = {0, 0}},
                                            BlendSpacePoint{.name = "run", .from = {.node = 3}, .at = {4, 0}},
                                            BlendSpacePoint{.name = "walk", .from = {.node = 2}, .at = {1.5, 0}}}}});
    made.nodes.push_back(GraphNode{.id = 0x20, .node = OutputNode{.pose = {.node = 0x10}}});
    return made;
}

/// A square of four points about the origin, split along one diagonal, by
/// `heading`.
Graph plane() {
    Graph made{.parameters = {Parameter{.name = "heading", .id = kHeading, .type = ParameterType::Vec2}},
               .nodes = clipNodes(4),
               .presentation = {}};
    made.nodes.push_back(GraphNode{
        .id = 0x10,
        .node = BlendSpace2DNode{.position = ParameterRef{kHeading},
                                 .points = {BlendSpacePoint{.name = "back", .from = {.node = 1}, .at = {0, -1}},
                                            BlendSpacePoint{.name = "left", .from = {.node = 2}, .at = {-1, 0}},
                                            BlendSpacePoint{.name = "right", .from = {.node = 3}, .at = {1, 0}},
                                            BlendSpacePoint{.name = "up", .from = {.node = 4}, .at = {0, 1}}},
                                 .triangles = {{"back", "left", "right"}, {"left", "right", "up"}}}});
    made.nodes.push_back(GraphNode{.id = 0x20, .node = OutputNode{.pose = {.node = 0x10}}});
    return made;
}

/// The root's x and y after a first advance at `value`.
std::array<double, 2> posedAt(const Graph& graph, ParameterValue value) {
    const std::vector<NamedClip> kClips{
        holding(1, 0.0, 0.0), holding(2, 1.0, 0.0), holding(3, 2.0, 0.0), holding(4, 0.0, 1.0)};
    GraphInstance instance{*CompiledGraph::compile(graph, rig(), kSkeletonId, kClips)};
    RAWFRAME_EXPECT(instance.set(ParameterIndex{0}, value).has_value());
    std::vector<GraphEvent> events;
    RAWFRAME_EXPECT(instance.advance(0.0, events));
    PoseEvaluator evaluator;
    Pose pose;
    evaluator.evaluate(instance, pose);
    return {pose.bones[0].translation[0], pose.bones[0].translation[1]};
}

} // namespace

RAWFRAME_TEST(BlendSpacesHaveOneText) {
    for (const Graph& kGraph : {line(), plane()}) {
        const auto kText = writeGraph(kGraph);
        RAWFRAME_EXPECT(kText.has_value() && readGraph(*kText) == kGraph);
    }
    const auto kLine = writeGraph(line());
    RAWFRAME_EXPECT(kLine.has_value() && kLine->contains("\"type\": \"rawframe/blend_space_1d@1\",\n      \"params\": "
                                                         "{\n        \"points\": {\n          \"idle\": 0,"));
    const auto kPlane = writeGraph(plane());
    RAWFRAME_EXPECT(kPlane.has_value() && kPlane->contains("\"triangles\": [\n          [\n            \"back\","));
    // Either may sync its clips' phases.
    Graph synced = line();
    std::get<BlendSpace1DNode>(synced.nodes[3].node).phaseSync =
        PhaseSync{.leader = PhaseLeader::Declared, .input = "walk"};
    Graph weighed = plane();
    std::get<BlendSpace2DNode>(weighed.nodes[4].node).phaseSync = PhaseSync{};
    for (const Graph& kGraph : {synced, weighed}) {
        const auto kText = writeGraph(kGraph);
        RAWFRAME_EXPECT(kText.has_value() && kText->contains("\"phaseSync\"") && readGraph(*kText) == kGraph);
    }
    // At its default, the position is left out.
    Graph still = line();
    std::get<BlendSpace1DNode>(still.nodes[3].node).position = 0.0;
    const auto kStill = writeGraph(still);
    RAWFRAME_EXPECT(kStill.has_value() && !kStill->contains("position") && readGraph(*kStill) == still);
    // So is how long it takes to another, and what is no such time is refused.
    for (const Graph& kGraph : {line(), plane()}) {
        for (const double kSeconds : {0.0, 0.5, -0.1}) {
            Graph eased = kGraph;
            auto& node = eased.nodes[eased.nodes.size() - 2].node;
            (std::holds_alternative<BlendSpace1DNode>(node) ? std::get<BlendSpace1DNode>(node).ease
                                                            : std::get<BlendSpace2DNode>(node).ease) = kSeconds;
            const auto kText = writeGraph(eased);
            RAWFRAME_EXPECT(kSeconds < 0
                                ? refusedWith(kText, AnimationError::GraphInvalid)
                                : kText.has_value() && kText->contains("\"ease\"") && readGraph(*kText) == eased);
        }
    }
}

RAWFRAME_TEST(ABlendSpaceOutOfItsRulesIsRefused) {
    std::vector<Graph> wrong(4, line());
    std::get<BlendSpace1DNode>(wrong[0].nodes[3].node).points[2].at = {4, 0};
    std::get<BlendSpace1DNode>(wrong[1].nodes[3].node).points.clear();
    std::get<BlendSpace1DNode>(wrong[2].nodes[3].node).points[0].at = {std::nan(""), 0};
    std::ranges::swap(std::get<BlendSpace1DNode>(wrong[3].nodes[3].node).points[0],
                      std::get<BlendSpace1DNode>(wrong[3].nodes[3].node).points[1]);
    const auto kPlaneOf = [](Graph& graph) -> BlendSpace2DNode& {
        return std::get<BlendSpace2DNode>(graph.nodes[4].node);
    };
    for (std::size_t at = 0; at < 8; ++at) {
        wrong.push_back(plane());
    }
    // Flat, overlapping, a point in no triangle, out of order, a name it
    // lacks, none at all, a float position, and too few points.
    kPlaneOf(wrong[4]).points[3].at = {2, 1};
    kPlaneOf(wrong[4]).triangles = {{"back", "left", "right"}, {"back", "right", "up"}};
    kPlaneOf(wrong[5]).triangles = {{"back", "left", "right"}, {"back", "left", "up"}};
    kPlaneOf(wrong[6]).triangles = {{"back", "left", "right"}};
    kPlaneOf(wrong[7]).triangles = {{"left", "right", "up"}, {"back", "left", "right"}};
    kPlaneOf(wrong[8]).triangles[1][2] = "zed";
    kPlaneOf(wrong[9]).triangles.clear();
    wrong[10].parameters[0].type = ParameterType::Float;
    kPlaneOf(wrong[11]).points.resize(2);
    kPlaneOf(wrong[11]).triangles.clear();
    for (const Graph& kGraph : wrong) {
        RAWFRAME_EXPECT(refusedWith(writeGraph(kGraph), AnimationError::GraphInvalid));
    }
    RAWFRAME_EXPECT(refusedWith(writeGraph(plane(), {.maximumTriangles = 1}), AnimationError::OverLimit));
    RAWFRAME_EXPECT(refusedWith(writeGraph(line(), {.maximumInputs = 2}), AnimationError::OverLimit));
}

RAWFRAME_TEST(ALineSharesBetweenTheTwoAboutThePosition) {
    // Idle holds 0, walk 1, run 2 along x.
    RAWFRAME_EXPECT(near(posedAt(line(), {0.75, 0})[0], 0.5));
    RAWFRAME_EXPECT(near(posedAt(line(), {2.75, 0})[0], 1.5));
    RAWFRAME_EXPECT(posedAt(line(), {1.5, 0})[0] == 1.0);
    RAWFRAME_EXPECT(posedAt(line(), {-3, 0})[0] == 0.0 && posedAt(line(), {9, 0})[0] == 2.0);
}

RAWFRAME_TEST(ABlendSpaceTakesItsTimeToAnotherPlaceAtEveryRate) {
    const std::vector<NamedClip> kClips{holding(1, 0.0, 0.0), holding(2, 1.0, 0.0), holding(3, 2.0, 0.0)};
    Graph atOnce = line();
    std::get<BlendSpace1DNode>(atOnce.nodes[3].node).ease = 0.0;
    // Where it is, by what it shows: standing 0, the walk at 1.5 shows 1 and the run at 4 shows 2.
    const auto kPlace = [](const GraphInstance& instance) {
        PoseEvaluator evaluator;
        Pose pose;
        evaluator.evaluate(instance, pose);
        const double kShown = pose.bones[0].translation[0];
        return kShown < 1 ? kShown * 1.5 : 1.5 + ((kShown - 1) * 2.5);
    };
    const auto kGoes = [](GraphInstance& instance, double seconds, int rate, const auto& speedAt) {
        std::vector<GraphEvent> events;
        for (int tick = 0; tick < static_cast<int>(std::lround(seconds * rate)); ++tick) {
            RAWFRAME_EXPECT(instance.set(ParameterIndex{0}, {speedAt(tick), 0}).has_value());
            RAWFRAME_EXPECT(instance.advance(1.0 / rate, events));
        }
    };
    const auto kStands = [](int) {
        return 0.0;
    };
    for (const int kRate : {20, 30, 60}) {
        const std::shared_ptr<const CompiledGraph> kLine = *CompiledGraph::compile(line(), rig(), kSkeletonId, kClips);
        const auto kFastest = [](int) {
            return 9.0;
        };
        // Where it begins is no way to go, and past the last point there is none either.
        GraphInstance instance{kLine};
        kGoes(instance, 1.0 / kRate, kRate, kFastest);
        RAWFRAME_EXPECT(kPlace(instance) == 4.0);
        // A tenth of the way is left after its time, and after three times that none, to
        // the last bit.
        kGoes(instance, 0.2, kRate, kStands);
        RAWFRAME_EXPECT(near(kPlace(instance), 0.4));
        kGoes(instance, 0.4, kRate, kStands);
        RAWFRAME_EXPECT(kPlace(instance) == 0.0);
        // A little other in every tick, as what physics says is, it goes as soon.
        GraphInstance uneven{kLine};
        kGoes(uneven, 1.0 / kRate, kRate, kFastest);
        kGoes(uneven, 0.2, kRate, [](int tick) {
            return tick % 2 == 0 ? 0.02 : 0.0;
        });
        RAWFRAME_EXPECT(kPlace(uneven) > 0.4 && kPlace(uneven) < 0.42);
        // One that rises evenly is half its time behind.
        GraphInstance rising{kLine};
        kGoes(rising, 1, kRate, [kRate](int tick) {
            return 4.0 * tick / kRate;
        });
        std::printf("at %d ticks a second it is %.0f ms behind a pace that rises evenly\n",
                    kRate,
                    (1.0 - (1.0 / kRate) - (kPlace(rising) / 4)) * 1'000);
        RAWFRAME_EXPECT(kPlace(rising) < 3.7 && kPlace(rising) > 3.3);
        GraphInstance other{*CompiledGraph::compile(atOnce, rig(), kSkeletonId, kClips)};
        kGoes(other, 1.0 / kRate, kRate, kFastest);
        kGoes(other, 1.0 / kRate, kRate, kStands);
        RAWFRAME_EXPECT(kPlace(other) == 0.0);
    }
}

RAWFRAME_TEST(APlaneGoesAsFarAsItsPointsAndArrivesOnEachAxis) {
    const std::vector<NamedClip> kClips{
        holding(1, 0.0, 0.0), holding(2, 1.0, 0.0), holding(3, 2.0, 0.0), holding(4, 0.0, 1.0)};
    const auto kGoes = [](GraphInstance& instance, std::array<double, 2> heading, int ticks) {
        std::vector<GraphEvent> events;
        double most = 0;
        PoseEvaluator evaluator;
        Pose pose;
        std::array<double, 3> was{};
        for (int tick = 0; tick < ticks; ++tick) {
            RAWFRAME_EXPECT(instance.set(ParameterIndex{0}, heading).has_value());
            RAWFRAME_EXPECT(instance.advance(1.0 / 60, events));
            evaluator.evaluate(instance, pose);
            most = tick > 0 ? std::max(most, std::abs(pose.bones[0].translation[1] - was[1])) : 0;
            was = pose.bones[0].translation;
        }
        return std::pair{was[0], most};
    };
    // Told ten times as far as its points lie, it is nine tenths of the way to the last of
    // them in its time, and so on the way back. On that line it shows 1.5 and half its place.
    GraphInstance far{*CompiledGraph::compile(plane(), rig(), kSkeletonId, kClips)};
    static_cast<void>(kGoes(far, {0, 0}, 1));
    RAWFRAME_EXPECT(near(kGoes(far, {10, 0}, 12).first, 1.95));
    static_cast<void>(kGoes(far, {10, 0}, 60));
    RAWFRAME_EXPECT(near(kGoes(far, {0, 0}, 12).first, 1.55));
    // 180 to each side and one up and down: what is near on the one is not on the other.
    Graph wide = plane();
    for (BlendSpacePoint& point : std::get<BlendSpace2DNode>(wide.nodes[4].node).points) {
        point.at[0] *= 180;
    }
    GraphInstance turns{*CompiledGraph::compile(wide, rig(), kSkeletonId, kClips)};
    static_cast<void>(kGoes(turns, {0, 0}, 1));
    static_cast<void>(kGoes(turns, {0, 1}, 5));
    RAWFRAME_EXPECT(kGoes(turns, {0, 1}, 40).second < 0.1);
}

RAWFRAME_TEST(APlaneSharesWithinItsTriangles) {
    // Back holds (0, 0), left (1, 0), right (2, 0), up (0, 1).
    const auto kAt = [](double x, double y) {
        return posedAt(plane(), {x, y});
    };
    // At the origin, on the shared edge: half left, half right, from the
    // first triangle.
    RAWFRAME_EXPECT(near(kAt(0, 0)[0], 1.5) && near(kAt(0, 0)[1], 0.0));
    // A quarter up from the origin: a quarter of up, the rest shared by
    // left and right.
    RAWFRAME_EXPECT(near(kAt(0, 0.25)[0], 1.125) && near(kAt(0, 0.25)[1], 0.25));
    // On a point, all of it.
    RAWFRAME_EXPECT(near(kAt(0, -1)[0], 0.0) && near(kAt(0, -1)[1], 0.0));
    // Outside: the nearest point of the nearest edge, the right-up edge's
    // middle.
    RAWFRAME_EXPECT(near(kAt(2, 2)[0], 1.0) && near(kAt(2, 2)[1], 0.5));
    // Past a corner: the corner.
    RAWFRAME_EXPECT(near(kAt(5, 0)[0], 2.0) && near(kAt(5, 0)[1], 0.0));
}

RAWFRAME_TEST(HostileBlendSpacesReadOnlyAsTheyWrite) {
    const auto kText = writeGraph(plane());
    RAWFRAME_EXPECT(kText.has_value());
    if (!kText.has_value()) {
        return;
    }
    const test::WrittenRun kRun = test::readOnlyAsWritten(
        *kText,
        "\"{}[],:.-+eE0123456789 \n",
        [](std::string_view text) {
            return readGraph(text);
        },
        [](const Graph& read) {
            return writeGraph(read);
        });
    RAWFRAME_EXPECT(kRun.read > 0 && kRun.differing == 0);
}
