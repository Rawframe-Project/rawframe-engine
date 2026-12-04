#include "waypoints.h"

#include "rawframe/navigation/grid.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <span>
#include <string>
#include <utility>

namespace rawframe::world_kest {

namespace {

constexpr diagnostics::EventIdentity kWaypointRefused{"world_kest", "navigation_waypoint_refused"};
constexpr diagnostics::EventIdentity kRoadRefused{"world_kest", "navigation_road_refused"};
constexpr diagnostics::EventIdentity kGraphRefused{"world_kest", "navigation_graph_refused"};
/// The refused waypoints and roads remembered, each told once.
constexpr std::size_t kMostTold = 64;
/// The longest road Maul Nav takes, in meters.
constexpr double kLongestRoad = 1.0e7;

/// The graph a game's waypoints may make, Maul Nav's defaults.
constexpr std::size_t kMostPoints = 4096;
constexpr std::size_t kMostEdges = 16384;

constexpr std::array<schema::ComponentField, 5> kWaypointFields = {{
    {"id", offsetof(NavigationWaypoint, id), schema::FieldType::U32},
    {"closed", offsetof(NavigationWaypoint, closed), schema::FieldType::Bool},
    {"x", offsetof(NavigationWaypoint, x), schema::FieldType::F64},
    {"y", offsetof(NavigationWaypoint, y), schema::FieldType::F64},
    {"z", offsetof(NavigationWaypoint, z), schema::FieldType::F64},
}};

constexpr std::array<schema::ComponentField, 5> kRoadFields = {{
    {"from", offsetof(NavigationRoad, from), schema::FieldType::U32},
    {"to", offsetof(NavigationRoad, to), schema::FieldType::U32},
    {"length", offsetof(NavigationRoad, length), schema::FieldType::F32},
    {"cost", offsetof(NavigationRoad, cost), schema::FieldType::F32},
    {"oneWay", offsetof(NavigationRoad, oneWay), schema::FieldType::Bool},
}};

constexpr schema::ComponentLayout kWaypointLayout{.id = NavigationWaypoint::kComponentTypeId,
                                                  .name = NavigationWaypoint::kComponentName,
                                                  .scriptType = "Waypoint",
                                                  .size = sizeof(NavigationWaypoint),
                                                  .alignment = alignof(NavigationWaypoint),
                                                  .fields = kWaypointFields};

constexpr schema::ComponentLayout kRoadLayout{.id = NavigationRoad::kComponentTypeId,
                                              .name = NavigationRoad::kComponentName,
                                              .scriptType = "Road",
                                              .size = sizeof(NavigationRoad),
                                              .alignment = alignof(NavigationRoad),
                                              .fields = kRoadFields};

constexpr std::array<kest::Parameter, 2> kGraphTakes = {kest::Parameter{kest::Slot::U32},
                                                        kest::Parameter{kest::Slot::U32}};
constexpr std::array<kest::Parameter, 1> kGraphGives = {
    kest::Parameter{kest::Slot::Value, "rawframe.navigation.GraphStep"}};

/// `Navigation.graphNext(from, to)`.
void graphNextDoor(kest::DoorCall& call, void* context) noexcept {
    auto* const kWaypoints = static_cast<GameWaypoints*>(context);
    const auto kFrom = static_cast<std::uint32_t>(call.integer(0));
    const auto kTo = static_cast<std::uint32_t>(call.integer(1));
    const GraphStep kStep = kWaypoints != nullptr ? kWaypoints->step(kFrom, kTo) : GraphStep{.id = kFrom};
    if (!call.answerValue(std::as_bytes(std::span{&kStep, 1}))) {
        call.fail("the program's GraphStep is not the engine's");
    }
}

/// The gathering as a system of the World.
class WaypointsSystem final : public world::System {
public:
    explicit WaypointsSystem(GameWaypoints& owner) noexcept : owner_(&owner) {
    }
    result::Status run(world::SystemContext& context) noexcept override {
        owner_->gather(context.world, context.emitter);
        return {};
    }

private:
    GameWaypoints* owner_;
};

bool sameEdges(const std::vector<navigation::GraphEdge>& left, const std::vector<navigation::GraphEdge>& right) {
    return std::ranges::equal(left, right, [](const navigation::GraphEdge& a, const navigation::GraphEdge& b) {
        return a.from == b.from && a.to == b.to && a.length == b.length && a.cost == b.cost && a.oneWay == b.oneWay;
    });
}

bool samePoints(const std::vector<navigation::GraphPoint>& left, const std::vector<navigation::GraphPoint>& right) {
    return std::ranges::equal(left, right, [](const navigation::GraphPoint& a, const navigation::GraphPoint& b) {
        return a.at == b.at && a.closed == b.closed;
    });
}

} // namespace

const schema::ComponentLayout& waypointLayout() noexcept {
    return kWaypointLayout;
}

const schema::ComponentLayout& roadLayout() noexcept {
    return kRoadLayout;
}

GameWaypoints::GameWaypoints() noexcept = default;

GameWaypoints::~GameWaypoints() = default;

result::Status GameWaypoints::declareSystems(const schema::SchemaRegistry& registry,
                                             std::vector<world::SystemDeclaration>& systems) noexcept {
    RAWFRAME_TRY_ASSIGN(waypoints_, WaypointQuery::resolve(registry));
    RAWFRAME_TRY_ASSIGN(roads_, RoadQuery::resolve(registry));
    RAWFRAME_TRY_ASSIGN(graph_, navigation::Graph::create(kMostPoints, kMostEdges));
    reads_ = waypoints_->reads();
    const std::vector<schema::ComponentRuntimeId> kRoads = roads_->reads();
    reads_.insert(reads_.end(), kRoads.begin(), kRoads.end());
    system_ = std::make_unique<WaypointsSystem>(*this);
    systems.push_back(world::SystemDeclaration{
        .identity = kWaypointsSystem, .phase = world::Phase::Simulation, .reads = reads_, .system = system_.get()});
    return {};
}

void GameWaypoints::gather(world::World& world, diagnostics::Emitter& emitter) {
    gatheredIds_.clear();
    gatheredPoints_.clear();
    gatheredEdges_.clear();
    std::uint64_t duplicates = 0;
    std::uint64_t unjoined = 0;
    std::uint64_t outOfBounds = 0;
    // Tells once, while remembered, that `entity` is left out, and why.
    const auto kTell = [&](world::EntityHandle entity,
                           const diagnostics::EventIdentity& identity,
                           std::string_view message,
                           std::initializer_list<diagnostics::Field> fields) {
        ++outOfBounds;
        if (std::ranges::contains(told_, entity)) {
            return;
        }
        if (told_.size() == kMostTold) {
            told_.erase(told_.begin());
        }
        told_.push_back(entity);
        emitter.log(diagnostics::Severity::Warning, identity, message, fields);
    };
    // A waypoint's place is its order in the World; an identity another
    // had first is passed over.
    waypoints_->forEach(world, [&](world::EntityHandle entity, const NavigationWaypoint& waypoint) {
        if (std::ranges::contains(gatheredIds_, waypoint.id)) {
            ++duplicates;
            return;
        }
        if (!std::isfinite(waypoint.x) || !std::isfinite(waypoint.y) || !std::isfinite(waypoint.z)) {
            kTell(entity,
                  kWaypointRefused,
                  "a waypoint is left out of the graph: its place is not finite",
                  {diagnostics::field("id", static_cast<std::uint64_t>(waypoint.id))});
            return;
        }
        gatheredIds_.push_back(waypoint.id);
        gatheredPoints_.push_back(
            navigation::GraphPoint{.at = {waypoint.x, waypoint.y, waypoint.z}, .closed = waypoint.closed});
    });
    const auto kPlace = [this](std::uint32_t id) -> std::optional<std::uint32_t> {
        const auto kFound = std::ranges::find(gatheredIds_, id);
        if (kFound == gatheredIds_.end()) {
            return std::nullopt;
        }
        return static_cast<std::uint32_t>(kFound - gatheredIds_.begin());
    };
    roads_->forEach(world, [&](world::EntityHandle entity, const NavigationRoad& road) {
        const auto kFrom = kPlace(road.from);
        const auto kTo = kPlace(road.to);
        if (!kFrom.has_value() || !kTo.has_value()) {
            ++unjoined;
            return;
        }
        const double kCost = road.cost == 0 ? 1.0 : static_cast<double>(road.cost);
        const double kLength = road.length;
        if (!(kCost >= navigation::kLeastGridCost && kCost <= navigation::kMostGridCost) ||
            !(kLength >= 0 && kLength <= kLongestRoad)) {
            kTell(entity,
                  kRoadRefused,
                  "a road is left out of the graph: its cost is not a thousandth to a million a meter, or its "
                  "length not nought to ten thousand kilometers",
                  {diagnostics::field("from", static_cast<std::uint64_t>(road.from)),
                   diagnostics::field("to", static_cast<std::uint64_t>(road.to)),
                   diagnostics::field("cost", static_cast<double>(road.cost)),
                   diagnostics::field("length", static_cast<double>(road.length))});
            return;
        }
        gatheredEdges_.push_back(navigation::GraphEdge{.from = *kFrom,
                                                       .to = *kTo,
                                                       .length = road.length,
                                                       .cost = road.cost == 0 ? 1.0 : static_cast<double>(road.cost),
                                                       .oneWay = road.oneWay});
    });
    statistics_.duplicates = duplicates;
    statistics_.unjoined = unjoined;
    statistics_.outOfBounds = outOfBounds;
    if (gatheredIds_ == ids_ && samePoints(gatheredPoints_, points_) && sameEdges(gatheredEdges_, edges_)) {
        return;
    }
    ids_ = gatheredIds_;
    points_ = gatheredPoints_;
    edges_ = gatheredEdges_;
    ++statistics_.built;
    if (const result::Status kSet = graph_->set(points_, edges_); !kSet.has_value()) {
        // Refused whole, over capacity above all: the graph is none until
        // what is gathered changes again, and says so each time it does.
        ++statistics_.refused;
        static_cast<void>(graph_->set({}, {}));
        emitter.log(diagnostics::Severity::Error,
                    kGraphRefused,
                    "the waypoint graph is refused whole and is none: no way is found across it",
                    {diagnostics::field("waypoints", static_cast<std::uint64_t>(points_.size())),
                     diagnostics::field("roads", static_cast<std::uint64_t>(edges_.size())),
                     diagnostics::field("mostWaypoints", static_cast<std::uint64_t>(kMostPoints)),
                     diagnostics::field("mostRoads", static_cast<std::uint64_t>(kMostEdges)),
                     diagnostics::field("reason", std::string{kSet.error().description()})});
    }
}

GraphStep GameWaypoints::step(std::uint32_t from, std::uint32_t to) {
    GraphStep made{.id = from};
    if (graph_ == nullptr || ids_.size() != graph_->points()) {
        return made;
    }
    const auto kFrom = std::ranges::find(ids_, from);
    const auto kTo = std::ranges::find(ids_, to);
    if (kFrom == ids_.end() || kTo == ids_.end()) {
        return made;
    }
    const auto kStart = static_cast<std::uint32_t>(kFrom - ids_.begin());
    made.x = points_[kStart].at[0];
    made.y = points_[kStart].at[1];
    made.z = points_[kStart].at[2];
    const auto kPath = graph_->path(kStart, static_cast<std::uint32_t>(kTo - ids_.begin()));
    if (!kPath.has_value() || kPath->end == navigation::PathEnd::OffMesh || kPath->points.size() < 2) {
        // Already there is found, with nothing left to go.
        made.found = kPath.has_value() && kPath->end == navigation::PathEnd::Reached;
        return made;
    }
    const std::uint32_t kNext = kPath->points[1];
    return GraphStep{.id = ids_[kNext],
                     .x = points_[kNext].at[0],
                     .y = points_[kNext].at[1],
                     .z = points_[kNext].at[2],
                     .remaining = static_cast<float>(kPath->length),
                     .found = kPath->end == navigation::PathEnd::Reached};
}

GameWaypointsStatistics GameWaypoints::statistics() const noexcept {
    return statistics_;
}

result::Status addWaypointDoors(kest::DoorTable& doors, GameWaypoints* waypoints) {
    return doors.add(kest::Door{.name = "Navigation.graphNext",
                                .function = &graphNextDoor,
                                .context = waypoints,
                                .takes = kGraphTakes,
                                .gives = kGraphGives,
                                .safeForUntrusted = true});
}

} // namespace rawframe::world_kest
