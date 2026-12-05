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

/// A path: how it ended, its corners from the start point on, the corridor
/// pulled tight, and last the end point (or, short of it, the place
/// reached); and its length in meters.
struct Path {
    PathEnd end = PathEnd::OffMesh;
    std::vector<Point> points;
    double length = 0;
};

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

    /// A hash of every tile's bytes in place order (x, then z): equal
    /// navmeshes give equal fingerprints on every platform.
    [[nodiscard]] std::uint64_t fingerprint() const noexcept;

    [[nodiscard]] const NavmeshStatistics& statistics() const noexcept;

    struct State;

private:
    explicit Navmesh(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

} // namespace rawframe::navigation
