// Graph paths: the cheaper of two roads, a one-way edge crossed only its
// way, round a closed point or short of an end it closes, from a closed
// point nowhere, and what is not a graph refused, the graph left as it was.

#include "rawframe/navigation/errors.h"
#include "rawframe/navigation/graph.h"
#include "rawframe/test/test.h"

#include <array>
#include <memory>
#include <vector>

using namespace rawframe;
using namespace rawframe::navigation;

namespace {

/// Four points on a square ten meters a side: 0 at the origin, 1 east of
/// it, 2 north-east, 3 north.
std::array<GraphPoint, 4> square() {
    return {GraphPoint{.at = {0, 0, 0}},
            GraphPoint{.at = {10, 0, 0}},
            GraphPoint{.at = {10, 0, 10}},
            GraphPoint{.at = {0, 0, 10}}};
}

std::unique_ptr<Graph> graph() {
    auto made = Graph::create(16, 16);
    RAWFRAME_EXPECT(made.has_value());
    return made.has_value() ? std::move(*made) : nullptr;
}

bool invalid(const result::Status& status) {
    return !status.has_value() && status.error().code() == code(NavigationError::Invalid);
}

} // namespace

RAWFRAME_TEST(AGraphPathTakesTheCheaperRoad) {
    const std::unique_ptr<Graph> kRoads = graph();
    std::array<GraphPoint, 4> points = square();
    // East then north, or north then east; the northern road costs three.
    const std::array<GraphEdge, 4> kEdges = {GraphEdge{.from = 0, .to = 1},
                                             GraphEdge{.from = 1, .to = 2},
                                             GraphEdge{.from = 0, .to = 3, .cost = 3},
                                             GraphEdge{.from = 3, .to = 2, .cost = 3}};
    RAWFRAME_EXPECT(kRoads->set(points, kEdges).has_value() && kRoads->points() == 4);
    const auto kEast = kRoads->path(0, 2);
    RAWFRAME_EXPECT(kEast.has_value() && kEast->end == PathEnd::Reached &&
                    kEast->points == (std::vector<std::uint32_t>{0, 1, 2}) && kEast->cost == 20 && kEast->length == 20);
    // The eastern corner closed, as a locked door: round by the north.
    points[1].closed = true;
    RAWFRAME_EXPECT(kRoads->set(points, kEdges).has_value());
    const auto kNorth = kRoads->path(0, 2);
    RAWFRAME_EXPECT(kNorth.has_value() && kNorth->end == PathEnd::Reached &&
                    kNorth->points == (std::vector<std::uint32_t>{0, 3, 2}) && kNorth->cost == 60);
    // From the closed point, nowhere; to it, short of it.
    const auto kFromClosed = kRoads->path(1, 2);
    RAWFRAME_EXPECT(kFromClosed.has_value() && kFromClosed->end == PathEnd::OffMesh &&
                    kFromClosed->points == (std::vector<std::uint32_t>{1}));
    const auto kToClosed = kRoads->path(0, 1);
    RAWFRAME_EXPECT(kToClosed.has_value() && kToClosed->end == PathEnd::Partial && kToClosed->points.front() == 0);
}

RAWFRAME_TEST(AOneWayEdgeIsCrossedItsWayOnly) {
    const std::unique_ptr<Graph> kOneWay = graph();
    const std::array<GraphPoint, 4> kPoints = square();
    const std::array<GraphEdge, 1> kEdges = {GraphEdge{.from = 0, .to = 1, .oneWay = true}};
    RAWFRAME_EXPECT(kOneWay->set(kPoints, kEdges).has_value());
    const auto kWith = kOneWay->path(0, 1);
    RAWFRAME_EXPECT(kWith.has_value() && kWith->end == PathEnd::Reached && kWith->length == 10);
    const auto kAgainst = kOneWay->path(1, 0);
    RAWFRAME_EXPECT(kAgainst.has_value() && kAgainst->end == PathEnd::Partial);
    // A lift: an edge shorter than the distance it spans.
    const std::array<GraphEdge, 1> kLift = {GraphEdge{.from = 0, .to = 2, .length = 1}};
    RAWFRAME_EXPECT(kOneWay->set(kPoints, kLift).has_value());
    const auto kLifted = kOneWay->path(0, 2);
    RAWFRAME_EXPECT(kLifted.has_value() && kLifted->end == PathEnd::Reached && kLifted->length == 1);
}

RAWFRAME_TEST(AGraphPathIsAsLongAsItsRoads) {
    // Two roads of a hundred kilometers.
    const std::unique_ptr<Graph> kRoads = graph();
    const std::array<GraphPoint, 3> kPoints = {
        GraphPoint{.at = {0, 0, 0}}, GraphPoint{.at = {1e5, 0, 0}}, GraphPoint{.at = {2e5, 0, 0}}};
    const std::array<GraphEdge, 2> kEdges = {GraphEdge{.from = 0, .to = 1}, GraphEdge{.from = 1, .to = 2}};
    RAWFRAME_EXPECT(kRoads->set(kPoints, kEdges).has_value());
    const auto kPath = kRoads->path(0, 2);
    RAWFRAME_EXPECT(kPath.has_value() && kPath->end == PathEnd::Reached && kPath->length == 2e5);
}

RAWFRAME_TEST(WhatIsNotAGraphIsRefusedAndLeavesItAsItWas) {
    RAWFRAME_EXPECT(!Graph::create(kMostGraphPoints + 1, 1).has_value());
    const std::unique_ptr<Graph> kKept = graph();
    const std::array<GraphPoint, 4> kPoints = square();
    const std::array<GraphEdge, 1> kGood = {GraphEdge{.from = 0, .to = 1}};
    RAWFRAME_EXPECT(kKept->set(kPoints, kGood).has_value());
    for (const GraphEdge& kBad : {GraphEdge{.from = 0, .to = 4},
                                  GraphEdge{.from = 0, .to = 1, .cost = 0},
                                  GraphEdge{.from = 0, .to = 1, .length = -1}}) {
        const std::array<GraphEdge, 1> kEdges = {kBad};
        RAWFRAME_EXPECT(invalid(kKept->set(kPoints, kEdges)));
    }
    std::array<GraphPoint, 4> far = square();
    far[2].at[0] = 1e300;
    RAWFRAME_EXPECT(invalid(kKept->set(far, kGood)));
    const std::vector<GraphPoint> kTooMany(17);
    RAWFRAME_EXPECT(invalid(kKept->set(kTooMany, kGood)));
    // Still the graph it was given last.
    const auto kStill = kKept->path(0, 1);
    RAWFRAME_EXPECT(kStill.has_value() && kStill->end == PathEnd::Reached && kKept->points() == 4);
    const auto kOutside = kKept->path(0, 4);
    RAWFRAME_EXPECT(!kOutside.has_value() && kOutside.error().code() == code(NavigationError::Invalid));
}
