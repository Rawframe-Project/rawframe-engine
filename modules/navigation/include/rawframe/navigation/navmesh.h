#pragma once

// Navigation: a navmesh for one agent,
// baked from triangle geometry by Maul Nav, headlessly and tile by tile,
// the same bytes on every platform for the same geometry and settings; and
// paths over its committed tiles, found the same way everywhere. A navmesh
// changes only by tiles baked again over an area and committed together,
// between searches. Coordinates are the World's: meters, right-handed, +Y
// up. Maul Nav's types stay inside this module.

#include "rawframe/result/result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace rawframe::navigation {

/// A point in the World, in meters.
using Point = std::array<double, 3>;

/// The agent a navmesh is for: its radius,
/// which walkable ground keeps from walls; its height, which it needs free
/// above the ground; the highest ledge it steps up or down; and the
/// steepest slope it walks, in degrees.
struct Agent {
    double radius = 0.4;
    double height = 1.8;
    double step = 0.4;
    double maxSlope = 45;
};

/// The most nodes one path search may visit, and the longest path one may
/// find, Maul Nav's bounds.
inline constexpr std::int32_t kMostSearchNodes = 1048576;
inline constexpr double kLongestPath = 1.0e7;

/// How a navmesh is baked: where its tile grid starts, a cell's side on
/// the ground and its height, a tile's side in cells, the agent, the
/// smallest region kept in square meters, and the named limits on the work
/// (Maul Nav's own where nought). And how far one search goes: the polygons
/// it may visit (1 to kMostSearchNodes) and the longest path it finds, in
/// meters (above nought, to kLongestPath); a path past either ends short of
/// its end, as near as the search came.
struct Settings {
    Point origin{};
    double cellSize = 0.2;
    double cellHeight = 0.1;
    std::int32_t tileCells = 64;
    Agent agent;
    double minRegionArea = 2;
    std::int32_t maximumTiles = 0;
    std::uint64_t maximumMemoryBytes = 0;
    std::int32_t searchNodes = 8192;
    double longestPath = 1000;
};

/// The area types a navmesh's ground may be of, Maul Nav's: 0 is none,
/// 1 plain ground, and 2 to 63 a game's own (mud, water, a road).
inline constexpr std::size_t kAreaTypes = 64;

/// Triangles the agent may walk on or be blocked by: World points and three
/// indices a triangle, wound either way; and each triangle's area, 1 to
/// kAreaTypes - 1, or none for plain ground everywhere.
struct Mesh {
    std::vector<Point> vertices;
    std::vector<std::int32_t> indices;
    std::vector<std::uint8_t> areas;
};

/// What a volume does to the walkable ground inside it: gives it the
/// volume's area, or closes it, so that an agent keeps its radius from it
/// as from a wall.
enum class VolumeKind : std::uint8_t {
    Area,
    Closed
};

/// A prism standing on a ring of ground points, each (x, z) in the World,
/// the last joined back to the first, from minY to maxY: the ground whose
/// cells' centers the ring holds, by the even-odd rule. An area volume's
/// area is 1 to kAreaTypes - 1; of the area volumes holding a cell, the
/// last wins.
struct Volume {
    std::vector<std::array<double, 2>> ring;
    double minY = 0;
    double maxY = 0;
    VolumeKind kind = VolumeKind::Area;
    std::uint8_t area = 1;
};

/// What a path may cross and what that costs, by area: a meter of it, from
/// a thousandth to a million; stepping into it from another, nought to a
/// million; and the areas it may use, bit n for area n. By default every
/// area costs one a meter, nothing to enter, and may be used.
struct PathCosts {
    std::array<double, kAreaTypes> perMeter{};
    std::array<double, kAreaTypes> entering{};
    std::uint64_t usable = ~std::uint64_t{0};

    PathCosts() noexcept {
        perMeter.fill(1);
    }
};

/// The ground an area covers, from its smallest X and Z to its largest.
struct Area {
    double minX = 0;
    double minZ = 0;
    double maxX = 0;
    double maxZ = 0;
};

/// How a path search ended: the end reached; short of it, toward the
/// nearest place to it the search could reach (its nodes or length spent,
/// or no way on); or not begun, the start or the end being off the navmesh.
enum class PathEnd : std::uint8_t {
    Reached,
    Partial,
    OffMesh
};

/// How an agent crosses a link, Maul Nav's kinds; a game names its own from
/// kFirstGameLinkKind to kLinkKinds - 1.
enum class LinkKind : std::uint8_t {
    Jump = 0,
    Drop = 1,
    Climb = 2,
    Ladder = 3,
    Door = 4,
    Teleport = 5,
};
inline constexpr std::uint8_t kFirstGameLinkKind = 6;
inline constexpr std::uint8_t kLinkKinds = 64;

/// A way from one point to another the ground does not make: a jump, a
/// drop, a ladder, a door. Each end snaps, at every bake and commit, to the
/// navmesh's nearest ground within `radius` meters (0 to 100) and the
/// agent's step in height; a link whose ends do not both snap is not
/// crossed. Crossing it costs `cost` (0 to a billion) on top of the way's
/// meters. One-way from start to end unless `twoWay`. A `width` above
/// nought (up to 100 m) makes the ends the middles of two edges that wide,
/// crossed at points no farther apart than the agent's radius, each
/// crossing taking one of the navmesh's links.
struct Link {
    Point start{};
    Point end{};
    double radius = 0.5;
    double cost = 0;
    std::uint8_t kind = 0;
    bool twoWay = false;
    double width = 0;
};

/// A link added to a navmesh: valid until it is removed.
struct LinkId {
    std::uint32_t slot = 0;
    std::uint32_t generation = 0;

    [[nodiscard]] bool operator==(const LinkId&) const noexcept = default;
};

/// A link as the last commit left it: whether both its ends snapped to the
/// ground, and whether it may be crossed.
struct LinkState {
    bool attached = false;
    bool enabled = false;
};

/// A link a path crosses: which, its kind, and the index in the path's
/// points of where it is taken; where it lands is the next point.
struct PathLink {
    LinkId link;
    std::uint8_t kind = 0;
    std::size_t point = 0;
};

/// How links are made from a baked navmesh's open edges: an edge sampled
/// every `spacing` meters (at least a cell), a drop to ground at most
/// `dropMax` below and a jump across a gap at most `jumpMax` wide (each 0
/// to 100, nought for none), a drop no deeper than `climbMax` both ways, a
/// link left out where the ground already walks there within `detour`
/// times as far (1 to a million, or nought to keep all) or where an earlier
/// link's ends lie within `filterDistance` of both of its, and each made
/// with `radius`, its kind's cost and kind.
struct LinkGeneration {
    double spacing = 1;
    double dropMax = 3;
    double jumpMax = 2;
    double climbMax = 0.5;
    double detour = 3;
    double filterDistance = 1;
    double radius = 0.5;
    double dropCost = 2;
    double jumpCost = 4;
    std::uint8_t dropKind = static_cast<std::uint8_t>(LinkKind::Drop);
    std::uint8_t jumpKind = static_cast<std::uint8_t>(LinkKind::Jump);
};

/// The most links one generation gives.
inline constexpr std::size_t kMaximumGeneratedLinks = 4096;

/// A path: how it ended, its corners from the start point on, the corridor
/// pulled tight, and last the end point (or, short of it, the place
/// reached); the links it crosses, in order; and its length in meters, a
/// link's straight across.
struct Path {
    PathEnd end = PathEnd::OffMesh;
    std::vector<Point> points;
    std::vector<PathLink> links;
    double length = 0;
};

/// The most goals one flow field is built toward.
inline constexpr std::size_t kMaximumFlowGoals = 64;

/// What a flow field holds room for: polygons, tile slots and links, each
/// at least the navmesh's for a build to succeed (Navmesh::flowRoom).
struct FlowSettings {
    /// 1 to 16,777,216.
    std::size_t polygons = 65536;
    /// 1 to 1,048,576.
    std::size_t tiles = 4096;
    /// 1 to 1,048,576.
    std::size_t links = 4096;
};

/// The way on from a point by a flow field: whether a goal is reached from
/// there (`found`), and whether the point is on a goal's polygon
/// (`arrived`); where to head, the nearest point of the way into the next
/// polygon, a link's takeoff point, or on a goal's polygon the goal; the
/// link taken there, if it is one's takeoff; and what the way costs from
/// the point, its meters weighed by the areas they cross, about. Off the
/// navmesh or where no goal is reached, nothing is found and `toward` is
/// the point.
struct FlowStep {
    bool found = false;
    bool arrived = false;
    Point toward{};
    std::optional<LinkId> link;
    double remaining = 0;
};

class NavmeshFlow;

/// What a navmesh holds and what its bakes did.
struct NavmeshStatistics {
    std::uint32_t tiles = 0;
    std::uint64_t bakes = 0;
    std::uint64_t tilesBaked = 0;
    std::uint64_t polygons = 0;
    std::uint64_t searches = 0;
};

class Navmesh {
public:
    /// An empty navmesh for these settings; refused for a setting Maul Nav
    /// refuses (`Invalid`, with the setting named).
    [[nodiscard]] static result::Result<std::unique_ptr<Navmesh>> create(const Settings& settings);

    Navmesh(const Navmesh&) = delete;
    Navmesh& operator=(const Navmesh&) = delete;
    ~Navmesh();

    /// Bakes every tile `area` touches from `meshes`, with `volumes` marking
    /// or closing ground, and commits them in place of what those tiles
    /// held: a tile with no walkable ground left is removed. Either every
    /// tile is replaced or, refused (a mesh's areas not one a triangle, or
    /// out of 1 to kAreaTypes - 1; a volume's ring under three points or
    /// not finite, its heights backward, or its area out of range), none is.
    [[nodiscard]] result::Status
    bake(std::span<const Mesh> meshes, const Area& area, std::span<const Volume> volumes = {});

    /// The cheapest path from `from` to `to` under `costs` (every area
    /// costing one a meter without), each end first moved to the navmesh's
    /// nearest point within `reach` meters along the ground and twice that
    /// up and down; refused for a point that is not finite or a cost out of
    /// its bounds.
    [[nodiscard]] result::Result<Path>
    path(const Point& from, const Point& to, double reach = 2, const PathCosts* costs = nullptr);

    /// The navmesh's nearest point to `point` within `reach`, none off it.
    [[nodiscard]] std::optional<Point> nearest(const Point& point, double reach = 2) const;

    /// Adds `link`, crossed from the next bake or commit on, enabled.
    /// Refused (`Invalid`) for a point not finite or past where the
    /// navmesh's ground may lie, a radius, cost or width out of its bounds,
    /// a kind of kLinkKinds or more, or edge ends at one place; `Limit` for
    /// more crossings than the navmesh has room for.
    /// The order links are added in breaks ties: of two links that make
    /// ways of one cost, which is taken can change with it, so links that
    /// are to give one way on every machine are added in one order.
    [[nodiscard]] result::Result<LinkId> addLink(const Link& link);
    /// Removes a link from the next commit on; refused for one not there.
    [[nodiscard]] result::Status removeLink(LinkId link);
    /// Lets a link be crossed or not from the next commit on, as a door is
    /// unlocked and locked; refused for one not there.
    [[nodiscard]] result::Status enableLink(LinkId link, bool enabled);
    /// Commits the links added, removed, enabled and disabled since the
    /// last bake or commit, snapping every link's ends again.
    [[nodiscard]] result::Status commit();
    /// A committed link's state; none for one not committed or removed.
    [[nodiscard]] std::optional<LinkState> link(LinkId link) const;
    /// The links `generation` makes from every open edge of the committed
    /// navmesh, in tile, polygon, edge and sample order: the same navmesh
    /// gives the same links. Refused for a value out of its bounds, and
    /// (`Limit`) past kMaximumGeneratedLinks.
    [[nodiscard]] result::Result<std::vector<Link>> generateLinks(const LinkGeneration& generation);

    /// Room for a flow field over the navmesh as it now is, and as it may
    /// grow before a power of two of polygons or tile slots is passed.
    [[nodiscard]] FlowSettings flowRoom() const noexcept;
    /// Builds `flow` over the committed navmesh: every polygon's cheapest
    /// way on to the nearest of `goals` under `costs` (every area costing
    /// one a meter without), each goal moved to the navmesh's nearest point
    /// within `reach` as a path's ends are, and left out off it. A thousand
    /// agents going to one place read one field instead of searching a
    /// thousand times. The same calls in the same order give the same field
    /// on every platform; of ways that cost the same, the one taken hangs on
    /// the order tiles and links were added in. Refused (`Invalid`) for a goal or reach not finite,
    /// a cost out of its bounds or more than kMaximumFlowGoals goals, and
    /// (`Limit`) for a navmesh of more polygons, tile slots or links than
    /// the field holds room for.
    [[nodiscard]] result::Status
    buildFlow(NavmeshFlow& flow, std::span<const Point> goals, double reach = 2, const PathCosts* costs = nullptr);
    /// The way on from `from`, moved to the navmesh's nearest point within
    /// `reach`, by `flow`. Refused (`Invalid`) for a point or reach not
    /// finite, or a field not built on this navmesh as it now is (see
    /// NavmeshFlow::current).
    [[nodiscard]] result::Result<FlowStep> flowStep(const NavmeshFlow& flow, const Point& from, double reach = 2) const;

    /// A hash of every tile's bytes in place order (x, then z): equal
    /// navmeshes give equal fingerprints on every platform. Links are not
    /// in it; whoever adds them folds them in.
    [[nodiscard]] std::uint64_t fingerprint() const noexcept;

    [[nodiscard]] const NavmeshStatistics& statistics() const noexcept;

    struct State;

private:
    friend class NavmeshFlow;
    explicit Navmesh(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

/// A flow field over a navmesh: every polygon's way on toward goals, built
/// by Navmesh::buildFlow and read by Navmesh::flowStep until the navmesh
/// is baked or committed again.
class NavmeshFlow {
public:
    /// A field with room `settings` gives; refused (`Invalid`) for a room
    /// out of its bounds, and (`Limit`) when memory runs out.
    [[nodiscard]] static result::Result<std::unique_ptr<NavmeshFlow>> create(const FlowSettings& settings = {});

    NavmeshFlow(const NavmeshFlow&) = delete;
    NavmeshFlow& operator=(const NavmeshFlow&) = delete;
    ~NavmeshFlow();

    /// Whether the field was built on `navmesh` as it now is: not since
    /// baked or committed.
    [[nodiscard]] bool current(const Navmesh& navmesh) const noexcept;

    struct State;

private:
    friend class Navmesh;
    explicit NavmeshFlow(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

} // namespace rawframe::navigation
