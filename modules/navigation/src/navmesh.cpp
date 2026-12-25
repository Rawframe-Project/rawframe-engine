#include "rawframe/navigation/navmesh.h"

#include "rawframe/navigation/errors.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <map>
#include <maul-nav/bake.h>
#include <maul-nav/linkgen.h>
#include <maul-nav/navflow.h>
#include <maul-nav/navmesh.h>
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

/// Maul Nav's answer as this module's.
result::Status checked(mnavResult outcome, std::string_view why) {
    switch (outcome) {
    case mnav_success:
        return {};
    // Room the navmesh was made with, or memory: more would succeed. A
    // value past a bound Maul Nav publishes is the input's fault.
    case mnav_errorCapacity:
        return refuse(NavigationError::Limit, why);
    default:
        return std::unexpected<result::Error>{
            refuse(NavigationError::Invalid, why).error().withContext("outcome", std::to_string(outcome))};
    }
}

bool finite(const Point& point) noexcept {
    return std::isfinite(point[0]) && std::isfinite(point[1]) && std::isfinite(point[2]);
}

mnavPos3 posOf(const Point& point) noexcept {
    return mnavPos3{.x = point[0], .y = point[1], .z = point[2]};
}

Point pointOf(const mnavPos3& point) noexcept {
    return {point.x, point.y, point.z};
}

/// Maul Nav's query filter for `costs`, the default for none; refused for
/// a cost out of its bounds.
result::Result<mnavQueryFilter> filterOf(const PathCosts* costs) {
    mnavQueryFilter filter = mnavDefaultQueryFilter();
    if (costs == nullptr) {
        return filter;
    }
    for (std::size_t area = 0; area < kAreaTypes; ++area) {
        const double kMeter = costs->perMeter[area];
        const double kEntering = costs->entering[area];
        if (!(kMeter >= MNAV_MIN_AREA_COST && kMeter <= MNAV_MAX_AREA_COST) ||
            !(kEntering >= 0 && kEntering <= MNAV_MAX_ENTER_COST)) {
            return refuse(NavigationError::Invalid,
                          "an area costs a thousandth to a million a meter, and nought to a million to enter");
        }
        filter.costs[area] = static_cast<float>(kMeter);
        filter.enterCosts[area] = static_cast<float>(kEntering);
    }
    filter.areas = costs->usable;
    return filter;
}

/// How near a portal a point is on it, in meters, and the most portals a
/// flow step passes for a point on them.
constexpr double kOnThePortal = 0.001;
constexpr std::size_t kFlowHops = 64;

/// A tile's place in the grid: its column and row.
using Place = std::pair<std::int32_t, std::int32_t>;

/// A committed tile: its bytes and its polygons.
struct Tile {
    std::vector<std::uint8_t> bytes;
    std::uint64_t polygons = 0;
};

} // namespace

struct Navmesh::State {
    /// The navmesh's def, which holds the def its tiles are baked with.
    mnavNavmeshDef def{};
    mnavNavmesh* navmesh = nullptr;
    mnavBaker* baker = nullptr;
    mnavQuery* query = nullptr;
    /// Every committed tile, in place order.
    std::map<Place, Tile> tiles;
    NavmeshStatistics statistics;
    /// The most tile slots Maul Nav may hold, which never gives one back: a
    /// commit that adds tiles and takes others away may hold both at once.
    std::size_t tileSlots = 0;
    /// Commits made, bakes and link commits both: a flow field is current
    /// while it holds the count it was built at.
    std::uint64_t commits = 0;

    State() = default;
    State(const State&) = delete;
    State& operator=(const State&) = delete;
    ~State() {
        mnavDestroyQuery(query);
        mnavDestroyBaker(baker);
        mnavDestroyNavmesh(navmesh);
    }

    [[nodiscard]] double tileSide() const noexcept {
        return static_cast<double>(def.bake.cellSize) * def.bake.tileCells;
    }

    /// Puts back what `staged` held before a bake that failed, so nothing
    /// it staged reaches a later commit.
    void unstage(const std::vector<Place>& staged) {
        for (const Place& kPlace : staged) {
            const auto kFound = tiles.find(kPlace);
            if (kFound != tiles.end()) {
                static_cast<void>(
                    mnavNavmesh_StageTile(navmesh, kFound->second.bytes.data(), kFound->second.bytes.size()));
            } else {
                static_cast<void>(mnavNavmesh_StageTileRemoval(navmesh, kPlace.first, kPlace.second));
            }
        }
    }

    [[nodiscard]] mnavNearest nearestOf(const Point& point, double reach) const noexcept {
        mnavNearest nearest{};
        const auto kReach = static_cast<float>(reach);
        if (mnavNavmesh_FindNearest(
                navmesh, posOf(point), mnavVec3{.x = kReach, .y = kReach * 2, .z = kReach}, nullptr, &nearest) !=
            mnav_success) {
            nearest.polygon.slot = 0;
        }
        return nearest;
    }
};

Navmesh::Navmesh(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

Navmesh::~Navmesh() = default;

result::Result<std::unique_ptr<Navmesh>> Navmesh::create(const Settings& settings) {
    auto state = std::make_unique<State>();
    mnavNavmeshDef& navmeshDef = state->def;
    navmeshDef = mnavDefaultNavmeshDef();
    mnavBakeDef& def = navmeshDef.bake;
    def.origin = posOf(settings.origin);
    def.cellSize = static_cast<float>(settings.cellSize);
    def.cellHeight = static_cast<float>(settings.cellHeight);
    def.tileCells = settings.tileCells;
    def.agent = mnavAgentProfile{.radius = static_cast<float>(settings.agent.radius),
                                 .height = static_cast<float>(settings.agent.height),
                                 .stepHeight = static_cast<float>(settings.agent.step),
                                 .maxSlopeDegrees = static_cast<float>(settings.agent.maxSlope)};
    def.minRegionArea = static_cast<float>(settings.minRegionArea);
    if (settings.maximumTiles > 0) {
        navmeshDef.limits.tiles = settings.maximumTiles;
    }
    // The memory both the navmesh and a bake may hold.
    if (settings.maximumMemoryBytes > 0) {
        navmeshDef.limits.memoryBytes = settings.maximumMemoryBytes;
        def.limits.memoryBytes = settings.maximumMemoryBytes;
    }
    // Tiles are baked again in place as the World changes.
    navmeshDef.tier = mnav_tierDynamic;
    const mnavNavmeshDefResult kMade = mnavCreateNavmesh(&navmeshDef, &state->navmesh);
    if (kMade.result != mnav_success) {
        return std::unexpected<result::Error>{checked(kMade.result, "a navmesh's settings were refused")
                                                  .error()
                                                  .withContext("setting", std::to_string(kMade.setting))
                                                  .withContext("bake setting", std::to_string(kMade.bakeSetting))};
    }
    RAWFRAME_TRY(checked(mnavCreateBaker(&def, &state->baker).result, "a navmesh's baker could not be made"));
    // Maul Nav holds the length as a float: a value past the bound would
    // round to one inside it.
    if (settings.searchNodes < 1 || settings.searchNodes > kMostSearchNodes ||
        !(settings.longestPath > 0 && settings.longestPath <= kLongestPath)) {
        return refuse(NavigationError::Invalid,
                      "a search visits 1 to 1,048,576 nodes, and finds paths above nought up to ten thousand km");
    }
    mnavQueryDef query = mnavDefaultQueryDef();
    query.limits.nodes = settings.searchNodes;
    query.limits.pathLength = static_cast<float>(settings.longestPath);
    RAWFRAME_TRY(checked(mnavCreateQuery(&query, &state->query), "a navmesh's search could not be made"));
    return std::unique_ptr<Navmesh>{new Navmesh{std::move(state)}};
}

result::Status Navmesh::bake(std::span<const Mesh> meshes, const Area& area, std::span<const Volume> volumes) {
    State& state = *state_;
    const Point kOrigin = pointOf(state.def.bake.origin);
    // The meshes in the grid's frame, as Maul Nav reads them.
    std::vector<std::vector<mnavVec3>> vertices;
    std::vector<mnavTriangleMesh> input;
    vertices.reserve(meshes.size());
    for (const Mesh& kMesh : meshes) {
        if (kMesh.indices.size() % 3 != 0) {
            return refuse(NavigationError::Invalid, "a mesh's indices are not whole triangles");
        }
        if (!kMesh.areas.empty() && (kMesh.areas.size() * 3 != kMesh.indices.size() ||
                                     std::ranges::any_of(kMesh.areas, [](std::uint8_t triangle) {
                                         return triangle == mnav_areaNone || triangle >= kAreaTypes;
                                     }))) {
            return refuse(NavigationError::Invalid, "a mesh has an area, 1 to 63, for each of its triangles or none");
        }
        std::vector<mnavVec3>& relative = vertices.emplace_back();
        relative.reserve(kMesh.vertices.size());
        for (const Point& kVertex : kMesh.vertices) {
            relative.push_back(mnavVec3{.x = static_cast<float>(kVertex[0] - kOrigin[0]),
                                        .y = static_cast<float>(kVertex[1] - kOrigin[1]),
                                        .z = static_cast<float>(kVertex[2] - kOrigin[2])});
        }
        input.push_back(mnavTriangleMesh{.vertices = relative.data(),
                                         .vertexCount = static_cast<std::int32_t>(relative.size()),
                                         .indices = kMesh.indices.data(),
                                         .triangleCount = static_cast<std::int32_t>(kMesh.indices.size() / 3),
                                         .areas = kMesh.areas.empty() ? nullptr : kMesh.areas.data()});
    }
    // The volumes in the grid's frame too.
    std::vector<std::vector<mnavVec2>> rings;
    std::vector<mnavBakeVolume> volumeInput;
    rings.reserve(volumes.size());
    for (const Volume& kVolume : volumes) {
        const bool kFinite = std::ranges::all_of(kVolume.ring, [](const std::array<double, 2>& point) {
            return std::isfinite(point[0]) && std::isfinite(point[1]);
        });
        if (kVolume.ring.size() < 3 || !kFinite || !std::isfinite(kVolume.minY) || !std::isfinite(kVolume.maxY) ||
            kVolume.maxY < kVolume.minY ||
            (kVolume.kind == VolumeKind::Area && (kVolume.area == mnav_areaNone || kVolume.area >= kAreaTypes))) {
            return refuse(NavigationError::Invalid,
                          "a volume has three finite points or more, its heights in order, and an area 1 to 63");
        }
        std::vector<mnavVec2>& ring = rings.emplace_back();
        ring.reserve(kVolume.ring.size());
        for (const std::array<double, 2>& kPoint : kVolume.ring) {
            ring.push_back(mnavVec2{.x = static_cast<float>(kPoint[0] - kOrigin[0]),
                                    .y = static_cast<float>(kPoint[1] - kOrigin[2])});
        }
        volumeInput.push_back(
            mnavBakeVolume{.points = ring.data(),
                           .pointCount = static_cast<std::int32_t>(ring.size()),
                           .minY = static_cast<float>(kVolume.minY - kOrigin[1]),
                           .maxY = static_cast<float>(kVolume.maxY - kOrigin[1]),
                           .kind = kVolume.kind == VolumeKind::Area ? mnav_volumeArea : mnav_volumeExclude,
                           .area = kVolume.kind == VolumeKind::Area ? kVolume.area : mnavAreaType{mnav_areaNone}});
    }
    // Each corner's tile place, checked as a number before it is one: an
    // area far from the grid's origin has places no tile index holds. The
    // largest index is left out, so the loops below never step past it.
    const double kSide = state.tileSide();
    const double kFirstColumn = std::floor((area.minX - kOrigin[0]) / kSide);
    const double kLastColumn = std::floor((area.maxX - kOrigin[0]) / kSide);
    const double kFirstRow = std::floor((area.minZ - kOrigin[2]) / kSide);
    const double kLastRow = std::floor((area.maxZ - kOrigin[2]) / kSide);
    const auto kIndexed = [](double place) {
        return place >= std::numeric_limits<std::int32_t>::min() && place < std::numeric_limits<std::int32_t>::max();
    };
    if (!std::isfinite(area.minX) || !std::isfinite(area.minZ) || !std::isfinite(area.maxX) ||
        !std::isfinite(area.maxZ) || area.maxX < area.minX || area.maxZ < area.minZ || !kIndexed(kFirstColumn) ||
        !kIndexed(kLastColumn) || !kIndexed(kFirstRow) || !kIndexed(kLastRow) ||
        (kLastColumn - kFirstColumn + 1.0) * (kLastRow - kFirstRow + 1.0) >
            static_cast<double>(state.def.limits.tiles)) {
        return refuse(NavigationError::Invalid, "a bake's area is not finite, is backward, or is past the tiles");
    }
    // Which triangles each tile has, listed once: without it every tile reads
    // them all. Its tiles are the same to the byte, so where there is none
    // (meshes a bake refuses, or triangles in more tiles than it may list) the
    // bakes below read them all and say what is wrong.
    mnavTileIndex* listed = nullptr;
    if (kFirstColumn != kLastColumn || kFirstRow != kLastRow) {
        static_cast<void>(mnavCreateTileIndex(
            &state.def.bake, input.data(), static_cast<std::int32_t>(input.size()), &listed, nullptr));
    }
    const std::unique_ptr<mnavTileIndex, decltype(&mnavDestroyTileIndex)> kIndex{listed, &mnavDestroyTileIndex};
    std::vector<Place> staged;
    std::map<Place, Tile> made;
    for (auto column = static_cast<std::int32_t>(kFirstColumn); column <= static_cast<std::int32_t>(kLastColumn);
         ++column) {
        for (auto row = static_cast<std::int32_t>(kFirstRow); row <= static_cast<std::int32_t>(kLastRow); ++row) {
            mnavBakeReport report{};
            const mnavBakeInput kInput{.meshes = input.data(),
                                       .meshCount = static_cast<std::int32_t>(input.size()),
                                       .volumes = volumeInput.data(),
                                       .volumeCount = static_cast<std::int32_t>(volumeInput.size()),
                                       .index = kIndex.get()};
            const result::Status kBaked = checked(mnavBaker_BakeTile(state.baker, &kInput, column, row, &report),
                                                  "a navmesh tile could not be baked");
            if (!kBaked.has_value()) {
                state.unstage(staged);
                return std::unexpected<result::Error>{kBaked.error()
                                                          .clone()
                                                          .withContext("column", std::to_string(column))
                                                          .withContext("row", std::to_string(row))
                                                          .withContext("stage", std::to_string(report.stage))};
            }
            staged.emplace_back(column, row);
            if (report.polygonCount == 0) {
                static_cast<void>(mnavNavmesh_StageTileRemoval(state.navmesh, column, row));
                continue;
            }
            std::size_t size = 0;
            static_cast<void>(mnavBaker_CopyTile(state.baker, nullptr, 0, &size));
            std::vector<std::uint8_t> bytes(size);
            mnavTileResult staging{};
            if (mnavBaker_CopyTile(state.baker, bytes.data(), bytes.size(), &size) == mnav_success) {
                staging = mnavNavmesh_StageTile(state.navmesh, bytes.data(), bytes.size());
            } else {
                staging.result = mnav_errorCapacity;
            }
            if (staging.result != mnav_success) {
                state.unstage(staged);
                return checked(staging.result, "a navmesh tile could not be staged");
            }
            made.emplace(Place{column, row},
                         Tile{.bytes = std::move(bytes), .polygons = static_cast<std::uint64_t>(report.polygonCount)});
        }
    }
    if (result::Status committed =
            checked(mnavNavmesh_Commit(state.navmesh), "a navmesh's tiles could not be committed");
        !committed.has_value()) {
        state.unstage(staged);
        return committed;
    }
    const auto kNew = static_cast<std::size_t>(std::ranges::count_if(made, [&state](const auto& tile) {
        return !state.tiles.contains(tile.first);
    }));
    state.tileSlots = std::max(state.tileSlots, state.tiles.size() + kNew);
    for (const Place& kPlace : staged) {
        state.tiles.erase(kPlace);
    }
    state.tiles.merge(made);
    ++state.commits;
    ++state.statistics.bakes;
    state.statistics.tilesBaked += staged.size();
    state.statistics.tiles = static_cast<std::uint32_t>(state.tiles.size());
    state.statistics.polygons = 0;
    for (const auto& [kPlace, kTile] : state.tiles) {
        state.statistics.polygons += kTile.polygons;
    }
    return {};
}

result::Result<Path> Navmesh::path(const Point& from, const Point& to, double reach, const PathCosts* costs) {
    State& state = *state_;
    if (!finite(from) || !finite(to) || !(std::isfinite(reach) && reach >= 0)) {
        return refuse(NavigationError::Invalid, "a path's ends or reach are not finite");
    }
    RAWFRAME_TRY_ASSIGN(const mnavQueryFilter filter, filterOf(costs));
    ++state.statistics.searches;
    const mnavNearest kStart = state.nearestOf(from, reach);
    const mnavNearest kEnd = state.nearestOf(to, reach);
    if (kStart.polygon.slot == 0 || kEnd.polygon.slot == 0) {
        return Path{};
    }
    mnavPath found{};
    RAWFRAME_TRY(checked(
        mnavQuery_FindPath(
            state.query, state.navmesh, kStart.polygon, kStart.point, kEnd.polygon, kEnd.point, &filter, &found),
        "a path could not be searched for"));
    Path path{.end = found.end == mnav_pathFound ? PathEnd::Reached : PathEnd::Partial, .length = 0};
    path.links.reserve(static_cast<std::size_t>(found.linkCount));
    for (std::int32_t at = 0; at < found.linkCount; ++at) {
        const mnavPathLink& kCrossed = found.links[at];
        path.links.push_back(
            PathLink{.link = LinkId{.slot = kCrossed.link.slot, .generation = kCrossed.link.generation},
                     .kind = static_cast<std::uint8_t>(kCrossed.kind),
                     .point = static_cast<std::size_t>(kCrossed.point)});
    }
    path.points.reserve(static_cast<std::size_t>(found.pointCount));
    for (std::int32_t at = 0; at < found.pointCount; ++at) {
        path.points.push_back(pointOf(found.points[at]));
        if (at > 0) {
            const Point& kFrom = path.points[static_cast<std::size_t>(at) - 1];
            const Point& kTo = path.points.back();
            // The square root IEEE 754 rounds exactly, not a C library's
            // hypot, whose last bit differs between platforms.
            const double kX = kTo[0] - kFrom[0];
            const double kY = kTo[1] - kFrom[1];
            const double kZ = kTo[2] - kFrom[2];
            path.length += std::sqrt((kX * kX) + (kY * kY) + (kZ * kZ));
        }
    }
    return path;
}

std::optional<Point> Navmesh::nearest(const Point& point, double reach) const {
    if (!finite(point) || !(std::isfinite(reach) && reach >= 0)) {
        return std::nullopt;
    }
    const mnavNearest kNearest = state_->nearestOf(point, reach);
    if (kNearest.polygon.slot == 0) {
        return std::nullopt;
    }
    return pointOf(kNearest.point);
}

namespace {

mnavLinkId idOf(LinkId link) noexcept {
    return mnavLinkId{.slot = link.slot, .generation = link.generation};
}

} // namespace

result::Result<LinkId> Navmesh::addLink(const Link& link) {
    if (!finite(link.start) || !finite(link.end) || !std::isfinite(link.radius) || !std::isfinite(link.cost) ||
        !std::isfinite(link.width) || link.kind >= kLinkKinds) {
        return refuse(NavigationError::Invalid, "a link's points, radius, cost and width are finite, its kind 0 to 63");
    }
    const mnavLinkDef kDef{.start = posOf(link.start),
                           .end = posOf(link.end),
                           .radius = static_cast<float>(link.radius),
                           .cost = static_cast<float>(link.cost),
                           .kind = link.kind,
                           .twoWay = link.twoWay,
                           .width = static_cast<float>(link.width)};
    mnavLinkId made{};
    const mnavResult kStaged = mnavStageLink(state_->navmesh, &kDef, &made);
    // A value past one of Maul Nav's bounds is the link's fault; room is
    // the navmesh's.
    if (kStaged == mnav_errorLimit) {
        return refuse(NavigationError::Invalid, "a link lies too far out, or its radius, cost or width is too large");
    }
    RAWFRAME_TRY(checked(kStaged, "a link was refused"));
    return LinkId{.slot = made.slot, .generation = made.generation};
}

result::Status Navmesh::removeLink(LinkId link) {
    return checked(mnavStageLinkRemoval(state_->navmesh, idOf(link)), "no such link to remove");
}

result::Status Navmesh::enableLink(LinkId link, bool enabled) {
    return checked(mnavLink_StageEnable(state_->navmesh, idOf(link), enabled), "no such link to enable");
}

result::Status Navmesh::commit() {
    RAWFRAME_TRY(checked(mnavNavmesh_Commit(state_->navmesh), "a navmesh's links could not be committed"));
    ++state_->commits;
    return {};
}

std::optional<LinkState> Navmesh::link(LinkId link) const {
    mnavLinkState state{};
    if (mnavLink_GetState(state_->navmesh, idOf(link), &state) != mnav_success) {
        return std::nullopt;
    }
    return LinkState{.attached = state.attached, .enabled = state.enabled};
}

result::Result<std::vector<Link>> Navmesh::generateLinks(const LinkGeneration& generation) {
    mnavLinkGenDef def = mnavDefaultLinkGenDef();
    def.spacing = static_cast<float>(generation.spacing);
    def.dropMax = static_cast<float>(generation.dropMax);
    def.jumpMax = static_cast<float>(generation.jumpMax);
    def.climbMax = static_cast<float>(generation.climbMax);
    def.detour = static_cast<float>(generation.detour);
    def.filterDistance = static_cast<float>(generation.filterDistance);
    def.radius = static_cast<float>(generation.radius);
    def.dropCost = static_cast<float>(generation.dropCost);
    def.jumpCost = static_cast<float>(generation.jumpCost);
    def.dropKind = generation.dropKind;
    def.jumpKind = generation.jumpKind;
    std::vector<mnavLinkDef> found(kMaximumGeneratedLinks);
    std::int32_t count = 0;
    const mnavResult kMade = mnavQuery_GenerateLinks(state_->query,
                                                     state_->navmesh,
                                                     &def,
                                                     nullptr,
                                                     nullptr,
                                                     found.data(),
                                                     static_cast<std::int32_t>(found.size()),
                                                     &count);
    if (kMade == mnav_errorCapacity || (kMade == mnav_errorLimit && count > 0)) {
        return refuse(NavigationError::Limit,
                      "more links were made than one generation gives, or a landing meets more polygons than one may");
    }
    if (kMade == mnav_errorLimit) {
        return refuse(NavigationError::Invalid,
                      "a link generation's value is past its bound, or a landing meets more polygons than one may");
    }
    RAWFRAME_TRY(checked(kMade, "links could not be made"));
    std::vector<Link> links;
    links.reserve(static_cast<std::size_t>(count));
    for (std::int32_t at = 0; at < count; ++at) {
        const mnavLinkDef& kMadeLink = found[static_cast<std::size_t>(at)];
        links.push_back(Link{.start = pointOf(kMadeLink.start),
                             .end = pointOf(kMadeLink.end),
                             .radius = kMadeLink.radius,
                             .cost = kMadeLink.cost,
                             .kind = static_cast<std::uint8_t>(kMadeLink.kind),
                             .twoWay = kMadeLink.twoWay,
                             .width = kMadeLink.width});
    }
    return links;
}

struct NavmeshFlow::State {
    mnavNavFlow* field = nullptr;
    /// The navmesh it was last built on, and its commits then; null before
    /// a build, or after one that failed.
    const Navmesh::State* on = nullptr;
    std::uint64_t commits = 0;

    State() = default;
    State(const State&) = delete;
    State& operator=(const State&) = delete;
    ~State() {
        mnavDestroyNavFlow(field);
    }
};

NavmeshFlow::NavmeshFlow(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

NavmeshFlow::~NavmeshFlow() = default;

result::Result<std::unique_ptr<NavmeshFlow>> NavmeshFlow::create(const FlowSettings& settings) {
    if (settings.polygons < 1 || settings.polygons > MNAV_MAX_NAV_FLOW_POLYGONS || settings.tiles < 1 ||
        settings.tiles > MNAV_MAX_NAV_FLOW_TILES || settings.links < 1 || settings.links > MNAV_MAX_NAV_FLOW_LINKS) {
        return refuse(NavigationError::Invalid,
                      "a flow field holds 1 to 16,777,216 polygons and 1 to 1,048,576 tile slots and links");
    }
    mnavNavFlowDef def = mnavDefaultNavFlowDef();
    def.limits.polygons = static_cast<std::int32_t>(settings.polygons);
    def.limits.tiles = static_cast<std::int32_t>(settings.tiles);
    def.limits.links = static_cast<std::int32_t>(settings.links);
    auto state = std::make_unique<State>();
    RAWFRAME_TRY(checked(mnavCreateNavFlow(&def, &state->field), "a flow field could not be made"));
    return std::unique_ptr<NavmeshFlow>(new NavmeshFlow(std::move(state)));
}

FlowSettings Navmesh::flowRoom() const noexcept {
    const State& state = *state_;
    const FlowSettings kLeast;
    const auto kRoom = [](std::uint64_t held, std::uint64_t least, std::uint64_t most) {
        return static_cast<std::size_t>(std::min(std::bit_ceil(std::max(held, least)), most));
    };
    return FlowSettings{.polygons = kRoom(state.statistics.polygons, 1024, MNAV_MAX_NAV_FLOW_POLYGONS),
                        .tiles = kRoom(state.tileSlots, kLeast.tiles, MNAV_MAX_NAV_FLOW_TILES),
                        .links = kRoom(static_cast<std::uint64_t>(state.def.limits.links), 1, MNAV_MAX_NAV_FLOW_LINKS)};
}

bool NavmeshFlow::current(const Navmesh& navmesh) const noexcept {
    return state_->on == navmesh.state_.get() && state_->commits == navmesh.state_->commits;
}

result::Status
Navmesh::buildFlow(NavmeshFlow& flow, std::span<const Point> goals, double reach, const PathCosts* costs) {
    State& state = *state_;
    NavmeshFlow::State& field = *flow.state_;
    field.on = nullptr;
    if (goals.size() > kMaximumFlowGoals || !(std::isfinite(reach) && reach >= 0) ||
        !std::ranges::all_of(goals, [](const Point& goal) {
            return finite(goal);
        })) {
        return refuse(NavigationError::Invalid, "a flow field's goals are finite, at most 64, and its reach too");
    }
    RAWFRAME_TRY_ASSIGN(const mnavQueryFilter filter, filterOf(costs));
    std::array<mnavNavFlowGoal, kMaximumFlowGoals> snapped{};
    std::int32_t count = 0;
    for (const Point& kGoal : goals) {
        const mnavNearest kNearest = state.nearestOf(kGoal, reach);
        if (kNearest.polygon.slot != 0) {
            snapped[static_cast<std::size_t>(count)] =
                mnavNavFlowGoal{.polygon = kNearest.polygon, .point = kNearest.point};
            ++count;
        }
    }
    RAWFRAME_TRY(checked(mnavNavFlow_Build(field.field, state.navmesh, snapped.data(), count, &filter),
                         "a flow field could not be built"));
    field.on = &state;
    field.commits = state.commits;
    return {};
}

result::Result<FlowStep> Navmesh::flowStep(const NavmeshFlow& flow, const Point& from, double reach) const {
    const State& state = *state_;
    if (!finite(from) || !(std::isfinite(reach) && reach >= 0)) {
        return refuse(NavigationError::Invalid, "a flow step's point or reach is not finite");
    }
    if (!flow.current(*this)) {
        return refuse(NavigationError::Invalid, "the flow field was not built on the navmesh as it now is");
    }
    FlowStep step{.toward = from};
    const mnavNearest kNearest = state.nearestOf(from, reach);
    if (kNearest.polygon.slot == 0) {
        return step;
    }
    const Point kFrom = pointOf(kNearest.point);
    step.toward = kFrom;
    mnavPolygonId polygon = kNearest.polygon;
    mnavPolygonFlow way{};
    double meters = 0;
    // A point on a portal (as one that walked to it is) still lies in the
    // polygon it came from: its way on is the next polygon's.
    for (std::size_t hop = 0; hop < kFlowHops; ++hop) {
        RAWFRAME_TRY(checked(mnavNavFlow_GetFlow(flow.state_->field, state.navmesh, polygon, &way),
                             "a flow field could not be read"));
        if (!std::isfinite(way.cost)) {
            return step;
        }
        // The nearest point of the portal from left to right, which is one
        // point on a goal's polygon and at a link's takeoff.
        const Point kLeft = pointOf(way.left);
        const Point kRight = pointOf(way.right);
        double along = 0;
        double across = 0;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            along += (kFrom[axis] - kLeft[axis]) * (kRight[axis] - kLeft[axis]);
            across += (kRight[axis] - kLeft[axis]) * (kRight[axis] - kLeft[axis]);
        }
        const double kAt = across > 0 ? std::clamp(along / across, 0.0, 1.0) : 0.0;
        meters = 0;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            step.toward[axis] = kLeft[axis] + (kAt * (kRight[axis] - kLeft[axis]));
            const double kSpan = step.toward[axis] - kFrom[axis];
            meters += kSpan * kSpan;
        }
        if (way.next.slot == 0 || way.link.slot != 0 || meters > kOnThePortal * kOnThePortal) {
            break;
        }
        polygon = way.next;
    }
    step.found = true;
    step.arrived = way.next.slot == 0 && way.link.slot == 0;
    if (way.link.slot != 0) {
        step.link = LinkId{.slot = way.link.slot, .generation = way.link.generation};
    }
    step.remaining = way.cost + std::sqrt(meters);
    return step;
}

std::uint64_t Navmesh::fingerprint() const noexcept {
    std::uint64_t hash = MNAV_HASH_INIT;
    for (const auto& [kPlace, kTile] : state_->tiles) {
        const std::array<std::int32_t, 2> kAt{kPlace.first, kPlace.second};
        hash = mnavHash64(hash, kAt.data(), static_cast<std::int64_t>(sizeof kAt));
        hash = mnavHash64(hash, kTile.bytes.data(), static_cast<std::int64_t>(kTile.bytes.size()));
    }
    return hash;
}

const NavmeshStatistics& Navmesh::statistics() const noexcept {
    return state_->statistics;
}

} // namespace rawframe::navigation
