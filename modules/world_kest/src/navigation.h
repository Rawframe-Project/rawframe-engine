#pragma once

// A game's navigation: one navmesh for the agent its
// navigation line names, baked on the server from the static bodies'
// triangles (rawframe.physics3d's static geometry) by a system after the
// physics steps, and baked again over the ground a change of them touches;
// and the `Navigation.next` door its programs ask the way with, which
// answers from the navmesh as the last bake left it, and on a machine that
// bakes none (a client) answers that there is no way. And the game's
// tilemaps as grids, each made on its first asking, for the
// `Navigation.gridNext` door: a tile game's way from cell to cell.

#include "rawframe/diagnostics/emitter.h"
#include "rawframe/kest/doors.h"
#include "rawframe/navigation/avoidance.h"
#include "rawframe/navigation/grid.h"
#include "rawframe/navigation/navmesh.h"
#include "rawframe/physics3d/components.h"
#include "rawframe/physics3d/physics.h"
#include "rawframe/schema/layout.h"
#include "rawframe/world/entity.h"
#include "rawframe/world/query.h"
#include "rawframe/world/schedule.h"
#include "rawframe/world_kest/game.h"
#include "rawframe/world_kest/game_files.h"
#include "rawframe/world_kest/kest_systems.h"
#include "rawframe/world_runtime/simulation.h"

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace rawframe::world_kest {

/// The system that bakes, after the physics steps.
inline constexpr std::string_view kNavigationBakeSystem = "rawframe.navigation.bake";

/// The system that steers agents round each other, before the 3D
/// physics step: a game's own system that sets their velocities runs
/// before it.
inline constexpr std::string_view kNavigationAvoidSystem = "rawframe.navigation.avoid";
/// The two as the schedule orders them, without what they read, write and run:
/// what `GameNavmesh` declares, and what a client, which runs neither, puts its
/// own systems in order by.
[[nodiscard]] std::array<world::SystemDeclaration, 2> navigationOrder() noexcept;

/// An agent, `rawframe.navigation.Agent` in Kest, on an entity with a
/// 3D pose and velocity: the velocity a game's systems write is where the
/// agent would go, and the avoid system makes it the nearest velocity that
/// keeps clear of the other agents, ORCA's. `velocityX` and `velocityZ` are
/// the avoid system's, what it last gave.
struct NavigationAgent {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("31c10f52-6075-4dcb-9f8e-fa0aad7e3104");
    static constexpr std::string_view kComponentName = "rawframe.navigation.agent";

    float radius = 0.5F;
    float maxSpeed = 1;
    float priority = 1;
    float velocityX = 0;
    float velocityZ = 0;
};

/// The agent's layout, as a program declares it.
[[nodiscard]] const schema::ComponentLayout& navigationAgentLayout() noexcept;

/// An agent's avoidance layers, `rawframe.navigation.AvoidLayers` in Kest,
/// on an entity with an Agent: the groups it belongs to, a bit each, and
/// the groups it passes through. It does not avoid an agent or an obstacle
/// whose layers share a bit with its `ignores`, and takes the whole
/// avoidance of an agent that passes through it. An agent without one
/// belongs to none and avoids all.
struct NavigationAvoidLayers {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("143a56a0-2dce-44fe-8d3a-29ac61777ea1");
    static constexpr std::string_view kComponentName = "rawframe.navigation.avoid_layers";

    std::uint32_t layers = 0;
    std::uint32_t ignores = 0;
};

[[nodiscard]] const schema::ComponentLayout& navigationAvoidLayersLayout() noexcept;

/// Something agents steer round, `rawframe.navigation.Obstacle` in Kest, on
/// an entity with a 3D pose that is no agent: a circle of `radius` about
/// the pose where it is above nought, else a box `halfX` by `halfZ` about
/// it, turned only about +Y. It moves at the entity's 3D velocity, where it
/// has one, without turning; it belongs to the groups `layers` names, as an
/// agent's. One not finite, too large, or of no size is left out.
struct NavigationObstacle {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("de9ab5cf-401a-4308-a053-d048c5ff7a92");
    static constexpr std::string_view kComponentName = "rawframe.navigation.obstacle";

    float radius = 0;
    float halfX = 0;
    float halfZ = 0;
    std::uint32_t layers = 0;
};

[[nodiscard]] const schema::ComponentLayout& navigationObstacleLayout() noexcept;

/// A static body's ground, `rawframe.navigation.Surface` in Kest, in a game
/// with area lines: the area its triangles are baked as, by its number
/// (a spawn line or a scene may give its name); nought or one is plain
/// ground.
struct NavigationSurface {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("b5e19c7a-2d84-4f63-9a01-7c3e8f2d6b45");
    static constexpr std::string_view kComponentName = "rawframe.navigation.surface";

    std::uint8_t area = 0;
};

[[nodiscard]] const schema::ComponentLayout& navigationSurfaceLayout() noexcept;

/// Ground marked or closed at run time, `rawframe.navigation.Volume` in
/// Kest, on an entity with a 3D pose: a box `halfX`, `halfY` and `halfZ`
/// about the pose, turned only about +Y, whose ground is baked as `area`
/// by its number (a spawn line or a scene may give its name), one or an
/// area the game does not name being plain ground, or closed for nought.
/// One not finite, or with a half not above nought, marks nothing.
struct NavigationVolume {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("ccc7b7f5-9cd6-4a69-a5fd-cfd8d1092e9a");
    static constexpr std::string_view kComponentName = "rawframe.navigation.volume";

    std::uint8_t area = 0;
    float halfX = 0.5F;
    float halfY = 0.5F;
    float halfZ = 0.5F;
};

[[nodiscard]] const schema::ComponentLayout& navigationVolumeLayout() noexcept;

/// Reads a navigation line's words after its keyword into `into`; false for
/// words out of its form, a value not above nought, nodes not a whole
/// number to navigation::kMostSearchNodes, or a length past
/// navigation::kLongestPath.
[[nodiscard]] bool readNavigationLine(std::span<const std::string_view> words, GameNavigation& into);

struct GameNavmeshStatistics {
    std::uint64_t bakes = 0;
    /// Agent steps the avoid system took.
    std::uint64_t avoided = 0;
    /// Obstacles the agents steered round, one for each step.
    std::uint64_t obstacles = 0;
    /// Obstacles left out, one for each step: not finite, too large, of no
    /// size, or past the points one step takes.
    std::uint64_t obstaclesLeftOut = 0;
    /// Bakes Maul Nav refused, the navmesh left as it was.
    std::uint64_t bakesRefused = 0;
    std::uint64_t tilesBaked = 0;
    std::uint32_t tiles = 0;
    std::uint64_t polygons = 0;
    std::uint64_t searches = 0;
    /// Flow fields built for `Navigation.flow`, and askings it answered
    /// no way for a tick's goals being spent.
    std::uint64_t flowBuilds = 0;
    std::uint64_t flowsSpent = 0;
    /// Flow fields Maul Nav refused to build, each once a tick.
    std::uint64_t flowsRefused = 0;
    std::uint64_t fingerprint = 0;
};

/// The goals `Navigation.flow` answers in one tick, and the fields a
/// navmesh keeps, one for each: a field costs a search of the whole
/// navmesh. They are one number, so a goal asked this tick is never given up
/// for another, and what a tick answers hangs on what it asks alone, not
/// on the fields kept from ticks before, which no checkpoint holds.
inline constexpr std::size_t kFlowGoalsPerTick = 8;

class GameNavmesh final : public world_runtime::SystemContributor {
public:
    explicit GameNavmesh(const GameNavigation& navigation) noexcept;
    GameNavmesh(const GameNavmesh&) = delete;
    GameNavmesh& operator=(const GameNavmesh&) = delete;
    ~GameNavmesh() override;

    /// The physics whose static geometry it bakes, until it goes (null).
    void attach(const physics3d::Physics3DQueries* queries) noexcept;

    [[nodiscard]] result::Status declareSystems(const schema::SchemaRegistry& registry,
                                                std::vector<world::SystemDeclaration>& systems) noexcept override;

    /// Bakes what changed of the static geometry, its surfaces and the
    /// volumes since the last bake: the whole of it the first time, then the
    /// ground every body or volume made, moved, removed, or given another
    /// area covered before and after.
    void bake(world::World& world);

    /// What the game's areas cost a path, each usable.
    [[nodiscard]] const navigation::PathCosts& costs() const noexcept;

    /// The navmesh, once a bake made it; null before.
    [[nodiscard]] navigation::Navmesh* navmesh() noexcept;

    /// Begins a tick, whose flow field goals are its own.
    void beginTick() noexcept;

    /// The way on from `from` toward `goal` by a flow field built for that
    /// goal, kept while the navmesh stands for every later asking, the
    /// least lately asked of kFlowGoalsPerTick given up for another goal;
    /// none before a bake, for a point not finite, or for a goal past the
    /// first kFlowGoalsPerTick this tick asked for, kept or not.
    [[nodiscard]] std::optional<navigation::FlowStep> flow(const navigation::Point& from,
                                                           const navigation::Point& goal);

    /// Steers every agent round the others and the obstacles for one step
    /// of `seconds`.
    [[nodiscard]] result::Status avoid(world::World& world, double seconds);

    [[nodiscard]] GameNavmeshStatistics statistics() const noexcept;
    /// Logs the statistics as `navigation_summary`, the fingerprint as
    /// sixteen hex digits.
    void report(diagnostics::Emitter& emitter) const;

private:
    /// A static body's box: its low and high corners.
    using Box = std::array<std::array<double, 3>, 2>;

    GameNavigation navigation_;
    const physics3d::Physics3DQueries* queries_ = nullptr;
    std::unique_ptr<navigation::Navmesh> navmesh_;
    std::unique_ptr<world::System> system_;
    physics3d::StaticGeometry geometry_;
    std::map<world::EntityHandle, Box> boxes_;
    /// Each static body's area, where it has a surface.
    std::map<world::EntityHandle, std::uint8_t> surfaces_;
    std::optional<world::Query<world::Read<NavigationSurface>>> surfaceQuery_;
    /// A volume as it was baked: its ring, heights and area, and its box.
    struct PlacedVolume {
        navigation::Volume volume;
        Box box{};

        [[nodiscard]] bool operator==(const PlacedVolume& other) const noexcept {
            return volume.ring == other.volume.ring && volume.minY == other.volume.minY &&
                   volume.maxY == other.volume.maxY && volume.kind == other.volume.kind &&
                   volume.area == other.volume.area;
        }
    };
    std::map<world::EntityHandle, PlacedVolume> volumes_;
    std::optional<world::Query<world::Read<NavigationVolume>, world::Read<physics3d::Pose3D>>> volumeQuery_;
    /// A volume as its pose places it; none for one not finite or with a
    /// half not above nought.
    [[nodiscard]] std::optional<PlacedVolume> place(const NavigationVolume& volume,
                                                    const physics3d::Pose3D& pose) const;
    std::vector<schema::ComponentRuntimeId> bakeReads_;
    navigation::PathCosts costs_;
    std::uint64_t revision_ = 0;
    bool baked_ = false;
    std::uint64_t refused_ = 0;
    /// The avoid system and what it works with, when the game has agents.
    std::unique_ptr<world::System> avoidSystem_;
    std::unique_ptr<navigation::Avoidance> avoidance_;
    using AgentQuery = world::Query<world::Write<NavigationAgent>,
                                    world::Read<physics3d::Pose3D>,
                                    world::Write<physics3d::Velocity3D>,
                                    world::Without<NavigationAvoidLayers>>;
    using LayeredAgentQuery = world::Query<world::Write<NavigationAgent>,
                                           world::Read<physics3d::Pose3D>,
                                           world::Write<physics3d::Velocity3D>,
                                           world::Read<NavigationAvoidLayers>>;
    using ObstacleQuery = world::Query<world::Read<NavigationObstacle>,
                                       world::Read<physics3d::Pose3D>,
                                       world::Without<physics3d::Velocity3D>,
                                       world::Without<NavigationAgent>>;
    using MovingObstacleQuery = world::Query<world::Read<NavigationObstacle>,
                                             world::Read<physics3d::Pose3D>,
                                             world::Read<physics3d::Velocity3D>,
                                             world::Without<NavigationAgent>>;
    std::optional<AgentQuery> agentQuery_;
    std::optional<LayeredAgentQuery> layeredAgentQuery_;
    std::optional<ObstacleQuery> obstacleQuery_;
    std::optional<MovingObstacleQuery> movingObstacleQuery_;
    std::vector<schema::ComponentRuntimeId> avoidReads_;
    std::vector<schema::ComponentRuntimeId> avoidWrites_;
    struct AgentRow {
        world::EntityHandle entity;
        NavigationAgent* agent = nullptr;
        const physics3d::Pose3D* pose = nullptr;
        physics3d::Velocity3D* velocity = nullptr;
        NavigationAvoidLayers layers;
    };
    std::vector<AgentRow> rows_;
    std::vector<navigation::AvoidingAgent> agents_;
    std::vector<navigation::Ground> velocities_;
    std::vector<navigation::AvoidingObstacle> obstacles_;
    /// Obstacles this step, the first of obstacles_ in use, and their points.
    std::size_t obstacleCount_ = 0;
    std::size_t obstaclePoints_ = 0;
    /// Adds an obstacle as its pose places it and its velocity moves it, or
    /// counts it left out.
    void addObstacle(world::EntityHandle entity,
                     const NavigationObstacle& obstacle,
                     const physics3d::Pose3D& pose,
                     const physics3d::Velocity3D* velocity);
    std::uint64_t avoided_ = 0;
    std::uint64_t obstaclesAvoided_ = 0;
    std::uint64_t obstaclesLeftOut_ = 0;
    /// A flow field kept for its goal, and when it was last asked.
    struct KeptFlow {
        navigation::Point goal{};
        std::unique_ptr<navigation::NavmeshFlow> field;
        navigation::FlowSettings room{.polygons = 0, .tiles = 0, .links = 0};
        std::uint64_t asked = 0;
    };
    std::vector<KeptFlow> flows_;
    std::uint64_t flowAskings_ = 0;
    std::uint64_t flowBuilds_ = 0;
    std::uint64_t flowsSpent_ = 0;
    std::uint64_t flowsRefused_ = 0;
    /// A goal this tick asked for, and whether its field was refused, so
    /// it is not tried again before the next.
    struct AskedGoal {
        navigation::Point goal{};
        bool refused = false;
    };
    /// At most kFlowGoalsPerTick.
    std::vector<AskedGoal> flowGoals_;
    /// Agents avoidance_ holds room for.
    std::size_t avoidingRoom_ = 0;
};

/// Adds `Navigation.next(fromX, fromY, fromZ, toX, toY, toZ)`, the next
/// corner of the way from one point to another and how far the way is,
/// answered from `navmesh`'s navmesh under the game's area costs (none
/// while it has none, and for a null `navmesh`);
/// `Navigation.flow(fromX, fromY, fromZ, toX, toY, toZ)`, the next place on
/// the way by a flow field built toward the goal (GameNavmesh::flow);
/// `Navigation.nextWithin(..., usable)`, the same keeping to the areas
/// `usable` names, bit n for area n; and `Navigation.area(name)`, an area's
/// number among `areas`, nought for none. Safe for untrusted code: they read,
/// and their searches are bounded.
[[nodiscard]] result::Status
addNavigationDoors(kest::DoorTable& doors, GameNavmesh* navmesh, const std::vector<GameArea>* areas);

/// The way's next turn across a grid, as `rawframe.navigation.GridStep`
/// lays it out: where to walk to, how far the whole way is, and whether it
/// reaches the end.
struct GridStep {
    double x = 0;
    double y = 0;
    float remaining = 0;
    bool found = false;
};

/// The game's tilemaps as grids: a solid tile's cell closed, a costed
/// tile's at its cost a meter, every other cell and an empty one at one.
/// Each is made on its first asking and kept: the tilemaps do not change
/// while the game runs.
class GameGrids {
public:
    explicit GameGrids(std::vector<GameTilemapResource> tilemaps) noexcept;

    /// Tilemap `id`'s grid, none for a tilemap the game does not declare
    /// or one a grid cannot be made of.
    [[nodiscard]] navigation::Grid* grid(std::uint64_t id);
    /// The next turn of the cheapest way across tilemap `id`'s cells from
    /// one point to another, in the map's meters from its top-left corner
    /// with +Y up, on eight neighbours with `diagonal`, else on four: the
    /// middle of the cell it turns at next, or the end itself once nothing
    /// turns before it. Off the map, from a closed cell, for a tilemap that
    /// is no grid, or with no way on, the point itself, nought, not found.
    [[nodiscard]] GridStep step(std::uint64_t id, double fromX, double fromY, double toX, double toY, bool diagonal);
    /// Tilemap `id`'s side of a cell in meters, nought for none.
    [[nodiscard]] double cell(std::uint64_t id) const noexcept;
    /// Begins a tick, whose flow field goals are its own.
    void beginTick() noexcept;
    /// As `step`, by a flow field built toward the goal's cell and kept for
    /// every later asking, the least lately asked of kGridFlowGoalsPerTick
    /// given up for another: the middle of the next cell, or in the goal's cell
    /// the goal itself, and what the way costs from here. None for a goal
    /// past the first kGridFlowGoalsPerTick this tick asked for, kept or
    /// not (a map, a cell and the moves are one goal), and for a map
    /// of more than kMostGridFlowCellsAsked cells, whose field would cost
    /// too much to build on an asking.
    [[nodiscard]] GridStep
    flowStep(std::uint64_t id, double fromX, double fromY, double toX, double toY, bool diagonal);
    /// Fields built, and askings answered no way for a tick's goals being
    /// spent.
    [[nodiscard]] std::uint64_t flowBuilds() const noexcept {
        return flowBuilds_;
    }
    [[nodiscard]] std::uint64_t flowsSpent() const noexcept {
        return flowsSpent_;
    }
    /// Logs both as `navigation_grid_summary`, where a field was asked for.
    void report(diagnostics::Emitter& emitter) const;

private:
    std::vector<GameTilemapResource> tilemaps_;
    std::map<std::uint64_t, std::unique_ptr<navigation::Grid>> grids_;
    /// What a grid flow field is for: its map, goal cell and moves.
    struct GridGoal {
        std::uint64_t id = 0;
        navigation::GridCell cell;
        bool diagonal = false;
        friend bool operator==(const GridGoal&, const GridGoal&) = default;
    };
    /// A field kept for its goal, and when it was last asked.
    struct KeptGridFlow {
        GridGoal goal;
        std::unique_ptr<navigation::GridFlow> field;
        std::uint64_t asked = 0;
    };
    std::vector<KeptGridFlow> flows_;
    std::uint64_t flowAskings_ = 0;
    std::uint64_t flowBuilds_ = 0;
    std::uint64_t flowsSpent_ = 0;
    /// The goals this tick asked for, at most kGridFlowGoalsPerTick.
    std::vector<GridGoal> flowGoals_;
};

/// The goals `Navigation.gridFlow` answers in one tick, and the fields a
/// game keeps, one number as kFlowGoalsPerTick is; and the most cells a map
/// may have to be asked by one.
inline constexpr std::size_t kGridFlowGoalsPerTick = 4;
inline constexpr std::size_t kMostGridFlowCellsAsked = 65536;

/// Adds `Navigation.gridFlow(tilemap, fromX, fromY, toX, toY, diagonal)`,
/// the next cell by a flow field toward the goal (GameGrids::flowStep),
/// safe for untrusted code as each field is bounded by
/// kMostGridFlowCellsAsked cells and a tick by kGridFlowGoalsPerTick goals;
/// and
/// `Navigation.gridNext(tilemap, fromX, fromY, toX, toY, diagonal)`,
/// the next turn of the cheapest way across tilemap `tilemap`'s cells, in
/// the map's meters from its top-left corner with +Y up, on eight
/// neighbours or four; answered from `grids` (none for a null `grids`, a
/// client's). Safe for untrusted code: it reads the game's own documents,
/// and its search is bounded.
[[nodiscard]] result::Status addGridDoors(kest::DoorTable& doors, GameGrids* grids);

/// Tells the navmesh and the grids where each tick begins, by the first
/// system that runs in it, so a tick's goals are counted from its start
/// whichever side of the bake they are asked on. Either may be null.
class NavigationTicks final : public KestStaging {
public:
    NavigationTicks(GameNavmesh* navmesh, GameGrids* grids) noexcept : navmesh_(navmesh), grids_(grids) {
    }
    void begin(world::SystemContext& context) noexcept override;
    void end(bool /*kept*/) noexcept override {
    }

private:
    GameNavmesh* navmesh_;
    GameGrids* grids_;
    std::optional<std::uint64_t> tick_;
};

} // namespace rawframe::world_kest
