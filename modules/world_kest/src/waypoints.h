#pragma once

// A game's waypoint graph, for a game with a `waypoints` line: points a
// game places as `rawframe.navigation.waypoint` components, each named by
// an identity of the game's choosing, and `rawframe.navigation.road`
// components joining two of them. A system gathers them each tick in the
// simulation phase and gives the graph to Maul Nav when they changed; the
// `Navigation.graphNext` door answers the next waypoint of the cheapest
// way from one to another, on the server. A client answers no way.

#include "rawframe/diagnostics/emitter.h"
#include "rawframe/kest/doors.h"
#include "rawframe/navigation/graph.h"
#include "rawframe/schema/layout.h"
#include "rawframe/world/query.h"
#include "rawframe/world/schedule.h"
#include "rawframe/world_runtime/simulation.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace rawframe::world_kest {

/// The system that gathers the waypoints and roads, in the simulation
/// phase: a game system that wants this tick's graph runs after it.
inline constexpr std::string_view kWaypointsSystem = "rawframe.navigation.waypoints";

/// A waypoint, `rawframe.navigation.Waypoint` in Kest: its identity among
/// the game's waypoints, whether it is closed (no way passes through it, as
/// a locked door), and where it is.
struct NavigationWaypoint {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("8c2f61d4-3a5e-4b97-b0c8-2e7f9d1a4c63");
    static constexpr std::string_view kComponentName = "rawframe.navigation.waypoint";

    std::uint32_t id = 0;
    bool closed = false;
    double x = 0;
    double y = 0;
    double z = 0;
};

/// A road, `rawframe.navigation.Road` in Kest, between the waypoints of two
/// identities: its length in meters, nought for the distance between them;
/// its cost a meter, nought for one; and whether it is crossed from `from`
/// to `to` only.
struct NavigationRoad {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("d47b0e92-6c13-4f5a-8e2d-91a3c5f7b028");
    static constexpr std::string_view kComponentName = "rawframe.navigation.road";

    std::uint32_t from = 0;
    std::uint32_t to = 0;
    float length = 0;
    float cost = 0;
    bool oneWay = false;
};

[[nodiscard]] const schema::ComponentLayout& waypointLayout() noexcept;
[[nodiscard]] const schema::ComponentLayout& roadLayout() noexcept;

/// The way's next waypoint, as `rawframe.navigation.GraphStep` lays it out.
struct GraphStep {
    std::uint32_t id = 0;
    double x = 0;
    double y = 0;
    double z = 0;
    float remaining = 0;
    bool found = false;
};

struct GameWaypointsStatistics {
    /// Times the graph was given to Maul Nav, and refused.
    std::uint64_t built = 0;
    std::uint64_t refused = 0;
    /// Waypoints whose identity another had first, roads naming an
    /// identity no waypoint has, and waypoints and roads out of bounds, on
    /// the last gathering.
    std::uint64_t duplicates = 0;
    std::uint64_t unjoined = 0;
    std::uint64_t outOfBounds = 0;
};

class GameWaypoints final : public world_runtime::SystemContributor {
public:
    GameWaypoints() noexcept;
    GameWaypoints(const GameWaypoints&) = delete;
    GameWaypoints& operator=(const GameWaypoints&) = delete;
    ~GameWaypoints() override;

    [[nodiscard]] result::Status declareSystems(const schema::SchemaRegistry& registry,
                                                std::vector<world::SystemDeclaration>& systems) noexcept override;

    /// Gathers the waypoints and roads, in World order, and gives Maul Nav
    /// the graph when they changed. A waypoint not finite, or a road whose
    /// cost or length is out of bounds, is left out of it and told once as
    /// `navigation_waypoint_refused` or `navigation_road_refused` through
    /// `emitter`; the rest of the graph stands. A graph refused whole, past
    /// 4,096 waypoints or 16,384 roads, is none and told as an error,
    /// `navigation_graph_refused`, each time what is gathered changes.
    void gather(world::World& world, diagnostics::Emitter& emitter);

    /// The next waypoint of the cheapest way from waypoint `from` to
    /// waypoint `to`, by their identities: the end itself, or the waypoint
    /// the way goes through next. From a closed waypoint, between
    /// identities no waypoint has, or with no way on, the start itself,
    /// nought, not found.
    [[nodiscard]] GraphStep step(std::uint32_t from, std::uint32_t to);

    [[nodiscard]] GameWaypointsStatistics statistics() const noexcept;

private:
    using WaypointQuery = world::Query<world::Read<NavigationWaypoint>>;
    using RoadQuery = world::Query<world::Read<NavigationRoad>>;
    std::optional<WaypointQuery> waypoints_;
    std::optional<RoadQuery> roads_;
    std::vector<schema::ComponentRuntimeId> reads_;
    std::unique_ptr<world::System> system_;
    std::unique_ptr<navigation::Graph> graph_;
    /// The graph as last given: each point's identity, in place order, and
    /// what was gathered, to tell a change.
    std::vector<std::uint32_t> ids_;
    std::vector<navigation::GraphPoint> points_;
    std::vector<navigation::GraphEdge> edges_;
    std::vector<navigation::GraphPoint> gatheredPoints_;
    std::vector<navigation::GraphEdge> gatheredEdges_;
    std::vector<std::uint32_t> gatheredIds_;
    GameWaypointsStatistics statistics_;
    /// The waypoints and roads told as refused, so each is told once while
    /// remembered; the latest kept.
    std::vector<world::EntityHandle> told_;
};

/// Adds `Navigation.graphNext(from, to)`, answered from `waypoints` (none
/// for a null `waypoints`, a client's or a game without waypoints). Safe for
/// untrusted code: it reads, and its search is bounded.
[[nodiscard]] result::Status addWaypointDoors(kest::DoorTable& doors, GameWaypoints* waypoints);

} // namespace rawframe::world_kest
