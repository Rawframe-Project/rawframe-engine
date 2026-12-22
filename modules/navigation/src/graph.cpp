#include "rawframe/navigation/graph.h"

#include "rawframe/navigation/errors.h"
#include "rawframe/navigation/grid.h"

#include <algorithm>
#include <cmath>
#include <maul-nav/bake.h>
#include <maul-nav/graph.h>
#include <maul-nav/query.h>
#include <string>
#include <string_view>
#include <utility>

namespace rawframe::navigation {

namespace {

std::unexpected<result::Error> refuse(NavigationError error, std::string_view why) {
    const result::ErrorClass kClass =
        error == NavigationError::Invalid ? result::ErrorClass::InvalidArgument : result::ErrorClass::ResourceExhausted;
    return std::unexpected<result::Error>{result::fail(kClass, kNavigationDomain, code(error), why).error()};
}

/// Area 1 costs one; each other cost takes the next area from 2; the last
/// area is the closed edges', which the filter leaves out.
constexpr std::size_t kFirstCostedArea = 2;
constexpr mnavAreaType kClosedArea = MNAV_AREA_TYPES - 1;

} // namespace

struct Graph::State {
    mnavGraph* graph = nullptr;
    mnavQuery* query = nullptr;
    mnavQueryFilter filter = mnavDefaultQueryFilter();
    std::vector<bool> closed;
    std::size_t mostPoints = 0;
    std::size_t mostEdges = 0;

    State() = default;
    State(const State&) = delete;
    State& operator=(const State&) = delete;
    ~State() {
        mnavDestroyQuery(query);
        mnavDestroyGraph(graph);
    }
};

Graph::Graph(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

Graph::~Graph() = default;

result::Result<std::unique_ptr<Graph>> Graph::create(std::size_t mostPoints, std::size_t mostEdges) {
    if (mostPoints > kMostGraphPoints || mostEdges > kMostGraphEdges) {
        return refuse(NavigationError::Invalid,
                      "a graph holds at most " + std::to_string(kMostGraphPoints) + " points and " +
                          std::to_string(kMostGraphEdges) + " edges");
    }
    auto state = std::make_unique<State>();
    state->mostPoints = mostPoints;
    state->mostEdges = mostEdges;
    mnavGraphDef def = mnavDefaultGraphDef();
    def.limits.points = static_cast<std::int32_t>(mostPoints);
    def.limits.edges = static_cast<std::int32_t>(mostEdges);
    // Every point may be visited, and a way as long as its roads give.
    mnavQueryDef query = mnavDefaultQueryDef();
    query.limits.nodes = std::max(query.limits.nodes, static_cast<std::int32_t>(mostPoints));
    query.limits.pathLength = static_cast<float>(kLongestPath);
    if (mnavCreateGraph(&def, &state->graph) != mnav_success ||
        mnavCreateQuery(&query, &state->query) != mnav_success) {
        return refuse(NavigationError::Limit, "a graph or its search could not be made");
    }
    return std::unique_ptr<Graph>{new Graph{std::move(state)}};
}

result::Status Graph::set(std::span<const GraphPoint> points, std::span<const GraphEdge> edges) {
    State& state = *state_;
    if (points.size() > state.mostPoints || edges.size() > state.mostEdges) {
        return refuse(NavigationError::Invalid, "a graph holds no more points and edges than it was made for");
    }
    mnavQueryFilter filter = mnavDefaultQueryFilter();
    filter.areas &= ~(std::uint64_t{1} << kClosedArea);
    std::vector<double> costed;
    std::vector<mnavPos3> at;
    at.reserve(points.size());
    for (const GraphPoint& kPoint : points) {
        at.push_back(mnavPos3{.x = kPoint.at[0], .y = kPoint.at[1], .z = kPoint.at[2]});
    }
    std::vector<mnavGraphEdge> made;
    made.reserve(edges.size());
    for (const GraphEdge& kEdge : edges) {
        if (kEdge.from >= points.size() || kEdge.to >= points.size()) {
            return refuse(NavigationError::Invalid, "a graph's edge joins two of its points");
        }
        if (!(kEdge.cost >= kLeastGridCost && kEdge.cost <= kMostGridCost)) {
            return refuse(NavigationError::Invalid, "a graph's edge costs from a thousandth to a million a meter");
        }
        mnavAreaType area = mnav_areaWalkable;
        if (points[kEdge.from].closed || points[kEdge.to].closed) {
            area = kClosedArea;
        } else if (kEdge.cost != 1) {
            auto kFound = std::ranges::find(costed, kEdge.cost);
            if (kFound == costed.end()) {
                if (costed.size() == kMostGraphCosts) {
                    return refuse(NavigationError::Invalid,
                                  "a graph's edges have at most " + std::to_string(kMostGraphCosts) +
                                      " costs besides one");
                }
                costed.push_back(kEdge.cost);
                kFound = costed.end() - 1;
                filter.costs[kFirstCostedArea + costed.size() - 1] = static_cast<float>(kEdge.cost);
            }
            area = static_cast<mnavAreaType>(kFirstCostedArea + (kFound - costed.begin()));
        }
        made.push_back(mnavGraphEdge{.from = static_cast<std::int32_t>(kEdge.from),
                                     .to = static_cast<std::int32_t>(kEdge.to),
                                     .length = kEdge.length,
                                     .area = area,
                                     .oneWay = kEdge.oneWay});
    }
    const mnavResult kSet = mnavGraph_Set(state.graph,
                                          at.data(),
                                          static_cast<std::int32_t>(at.size()),
                                          made.data(),
                                          static_cast<std::int32_t>(made.size()));
    if (kSet != mnav_success) {
        return std::unexpected<result::Error>{refuse(NavigationError::Invalid, "a graph's points or edges were refused")
                                                  .error()
                                                  .withContext("outcome", std::to_string(kSet))};
    }
    state.filter = filter;
    state.closed.assign(points.size(), false);
    for (std::size_t index = 0; index < points.size(); ++index) {
        state.closed[index] = points[index].closed;
    }
    return {};
}

result::Result<GraphPath> Graph::path(std::uint32_t from, std::uint32_t to) {
    State& state = *state_;
    if (from >= state.closed.size() || to >= state.closed.size()) {
        return refuse(NavigationError::Invalid, "a graph path is between two of its points");
    }
    mnavGraphPath found{};
    const mnavResult kFound = mnavQuery_FindGraphPath(state.query,
                                                      state.graph,
                                                      static_cast<std::int32_t>(from),
                                                      static_cast<std::int32_t>(to),
                                                      &state.filter,
                                                      &found);
    if (kFound != mnav_success) {
        return std::unexpected<result::Error>{refuse(NavigationError::Invalid, "a graph path was refused")
                                                  .error()
                                                  .withContext("outcome", std::to_string(kFound))};
    }
    // A closed start goes nowhere; an end that cannot be reached, as near
    // as the search came.
    GraphPath made{.end = state.closed[from]            ? PathEnd::OffMesh
                          : found.end == mnav_pathFound ? PathEnd::Reached
                                                        : PathEnd::Partial,
                   .points = {},
                   .cost = found.cost,
                   .length = found.length};
    if (made.end == PathEnd::OffMesh) {
        made.points.push_back(from);
        made.cost = 0;
        made.length = 0;
        return made;
    }
    made.points.reserve(static_cast<std::size_t>(found.pointCount));
    for (std::int32_t at = 0; at < found.pointCount; ++at) {
        made.points.push_back(static_cast<std::uint32_t>(found.points[at]));
    }
    return made;
}

std::size_t Graph::points() const noexcept {
    return state_->closed.size();
}

} // namespace rawframe::navigation
