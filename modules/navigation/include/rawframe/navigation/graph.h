#pragma once

// Paths over a graph a game lays out itself, with no navmesh: waypoints, a
// road or rail network, rooms and doors. Points joined by edges, one way
// or both, each edge at a cost a meter; a closed point closes every edge
// that touches it. Searched by Maul Nav's A*, the same path on every
// platform for the same graph. Maul Nav's types stay inside this module.

#include "rawframe/navigation/navmesh.h"
#include "rawframe/result/result.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace rawframe::navigation {

/// The most points and edges a graph may be made to hold, within Maul
/// Nav's bounds.
inline constexpr std::size_t kMostGraphPoints = 65'536;
inline constexpr std::size_t kMostGraphEdges = 262'144;
/// The most costs a graph's edges may have besides one: Maul Nav holds
/// each as an area of its own, beside one for closed edges.
inline constexpr std::size_t kMostGraphCosts = 61;

/// A point of a graph: where it is, and whether it is closed, as a locked
/// door is: no way passes through it.
struct GraphPoint {
    Point at{};
    bool closed = false;
};

/// An edge between two points, by their places among the points: its
/// length in meters, nought for the distance between them (less, for a
/// lift or a teleport); its cost a meter, from kLeastGridCost to
/// kMostGridCost; and whether it is crossed from `from` to `to` only.
struct GraphEdge {
    std::uint32_t from = 0;
    std::uint32_t to = 0;
    double length = 0;
    double cost = 1;
    bool oneWay = false;
};

/// A graph path: how it ended (`OffMesh` from a closed point, `Partial`
/// short of an end it cannot reach), the points it goes through from the
/// start on, last the end or, short of it, the point nearest the end it
/// reached; what it costs, each edge its length times its cost; and its
/// length in meters.
struct GraphPath {
    PathEnd end = PathEnd::OffMesh;
    std::vector<std::uint32_t> points;
    double cost = 0;
    double length = 0;
};

class Graph {
public:
    /// An empty graph that holds at most `mostPoints` points and
    /// `mostEdges` edges; refused (`Invalid`) past kMostGraphPoints or
    /// kMostGraphEdges, or (`Limit`) where Maul Nav cannot make one.
    [[nodiscard]] static result::Result<std::unique_ptr<Graph>> create(std::size_t mostPoints, std::size_t mostEdges);

    Graph(const Graph&) = delete;
    Graph& operator=(const Graph&) = delete;
    ~Graph();

    /// Gives the graph `points` and `edges` in place of what it held; each
    /// point's edges are tried in the order given. Refused (`Invalid`), the
    /// graph left as it was, for more than it holds, a point not finite or
    /// too far, an edge with a point outside the points, a length below
    /// nought or too long, a cost out of its bounds, or more than
    /// kMostGraphCosts costs besides one.
    [[nodiscard]] result::Status set(std::span<const GraphPoint> points, std::span<const GraphEdge> edges);

    /// The cheapest path from point `from` to point `to`; refused
    /// (`Invalid`) for a point outside the graph.
    [[nodiscard]] result::Result<GraphPath> path(std::uint32_t from, std::uint32_t to);

    /// How many points the graph holds.
    [[nodiscard]] std::size_t points() const noexcept;

    struct State;

private:
    explicit Graph(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

} // namespace rawframe::navigation
