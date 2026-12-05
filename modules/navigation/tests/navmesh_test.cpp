// Navmeshes: a floor with a wall baked for an agent, a path around
// the wall's end, the same bytes from the same geometry, the wall removed
// by baking its tiles again and the path then straight, an island the
// path cannot reach, a point off the navmesh, settings Maul Nav refuses,
// and volumes marking ground as an area or closing it.

#include "rawframe/navigation/errors.h"
#include "rawframe/navigation/navmesh.h"
#include "rawframe/test/test.h"

#include <cmath>
#include <cstdio>

using namespace rawframe;
using namespace rawframe::navigation;

namespace {

/// A box's top and sides.
Mesh box(Point low, Point high) {
    Mesh mesh;
    for (int corner = 0; corner < 8; ++corner) {
        mesh.vertices.push_back({(corner & 1) != 0 ? high[0] : low[0],
                                 (corner & 2) != 0 ? high[1] : low[1],
                                 (corner & 4) != 0 ? high[2] : low[2]});
    }
    // Top, then the four sides, wound outward.
    mesh.indices = {2, 6, 7, 2, 7, 3, 0, 1, 3, 0, 3, 2, 4, 6, 7, 4, 7, 5,
                    0, 2, 6, 0, 6, 4, 1, 5, 7, 1, 7, 3, 0, 4, 5, 0, 5, 1};
    return mesh;
}

/// A flat floor at height 0.
Mesh floor(double minX, double minZ, double maxX, double maxZ) {
    return Mesh{.vertices = {{minX, 0, minZ}, {maxX, 0, minZ}, {maxX, 0, maxZ}, {minX, 0, maxZ}},
                .indices = {0, 2, 1, 0, 3, 2}};
}

bool near(const Point& point, const Point& expected, double within) {
    return std::abs(point[0] - expected[0]) <= within && std::abs(point[1] - expected[1]) <= within &&
           std::abs(point[2] - expected[2]) <= within;
}

} // namespace

RAWFRAME_TEST(ASearchFindsAsLongAPathAsItsSettingsLetIt) {
    // A corridor a kilometer and a half long: past the default length, the
    // search ends short; with a longer one, it arrives.
    const std::vector<Mesh> kCorridor = {floor(0, 0, 1500, 20)};
    const Area kLot{.minX = 0, .minZ = 0, .maxX = 1500, .maxZ = 20};
    for (const double kLongest : {1000.0, 2000.0}) {
        auto made = Navmesh::create({.longestPath = kLongest});
        RAWFRAME_EXPECT(made.has_value());
        if (!made.has_value()) {
            continue;
        }
        RAWFRAME_EXPECT((*made)->bake(kCorridor, kLot).has_value());
        const auto kPath = (*made)->path({2, 0, 10}, {1498, 0, 10});
        RAWFRAME_EXPECT(kPath.has_value());
        if (kPath.has_value()) {
            std::printf("longest %.0f m: end %d, %.1f m\n", kLongest, static_cast<int>(kPath->end), kPath->length);
            RAWFRAME_EXPECT(kLongest < 1500 ? kPath->end == PathEnd::Partial
                                            : kPath->end == PathEnd::Reached && std::abs(kPath->length - 1496) < 1);
        }
    }
    // Too few nodes for the way round the wall: short of it.
    auto cramped = Navmesh::create({.searchNodes = 2});
    RAWFRAME_EXPECT(cramped.has_value());
    if (cramped.has_value()) {
        const std::vector<Mesh> kWalled = {floor(0, 0, 20, 20), box({8, 0, 0}, {12, 2, 14})};
        RAWFRAME_EXPECT((*cramped)->bake(kWalled, {.minX = 0, .minZ = 0, .maxX = 20, .maxZ = 20}).has_value());
        const auto kShort = (*cramped)->path({2, 0, 2}, {18, 0, 2});
        RAWFRAME_EXPECT(kShort.has_value() && kShort->end == PathEnd::Partial);
    }
    // Refused: no nodes, more than Maul Nav's, a length of nought, past
    // its bound, or not a number.
    for (const Settings& kWrong : {Settings{.searchNodes = 0},
                                   Settings{.searchNodes = kMostSearchNodes + 1},
                                   Settings{.longestPath = 0},
                                   Settings{.longestPath = kLongestPath * 2},
                                   Settings{.longestPath = NAN}}) {
        const auto kRefused = Navmesh::create(kWrong);
        RAWFRAME_EXPECT(!kRefused.has_value() && kRefused.error().code() == code(NavigationError::Invalid));
    }
}

RAWFRAME_TEST(APathGoesAroundAWallAndStraightOnceItIsGone) {
    auto made = Navmesh::create({});
    RAWFRAME_EXPECT(made.has_value());
    if (!made.has_value()) {
        return;
    }
    Navmesh& navmesh = **made;
    const Area kLot{.minX = 0, .minZ = 0, .maxX = 20, .maxZ = 20};
    // A wall two meters high from one side of the floor to fourteen meters
    // in.
    const std::vector<Mesh> kWalled = {floor(0, 0, 20, 20), box({8, 0, 0}, {12, 2, 14})};
    RAWFRAME_EXPECT(navmesh.bake(kWalled, kLot).has_value());
    RAWFRAME_EXPECT(navmesh.statistics().tiles == 4 && navmesh.statistics().polygons > 0);
    const auto kAround = navmesh.path({2, 0, 2}, {18, 0, 2});
    RAWFRAME_EXPECT(kAround.has_value());
    if (!kAround.has_value()) {
        return;
    }
    RAWFRAME_EXPECT(kAround->end == PathEnd::Reached && kAround->points.size() >= 4);
    // Past the wall's end, kept the agent's radius from it (to the cell),
    // and back; on the navmesh's surface, a cell's height over the floor.
    bool past = false;
    for (const Point& kCorner : kAround->points) {
        past = past || (kCorner[2] > 14.3 && kCorner[2] < 15.2);
    }
    RAWFRAME_EXPECT(past && kAround->length > 28 && near(kAround->points.back(), {18, 0.1, 2}, 0.01));
    RAWFRAME_EXPECT(kAround->points.size() == 4 && near(kAround->points[1], {7.8, 0.1, 14.4}, 0.01) &&
                    near(kAround->points[2], {12.4, 0.1, 14.4}, 0.01));
    std::printf("around: %zu points, %.3f m, fingerprint %016llx\n",
                kAround->points.size(),
                kAround->length,
                static_cast<unsigned long long>(navmesh.fingerprint()));

    // The same geometry gives the same bytes, here and on every platform.
    // A tile records the format and generator that baked it, so a Maul Nav
    // that moves either moves this value; its commit says which.
    RAWFRAME_EXPECT(navmesh.fingerprint() == 0x2881b85ec98ca6c6ULL);
    auto again = Navmesh::create({});
    RAWFRAME_EXPECT(again.has_value() && (*again)->bake(kWalled, kLot).has_value());
    RAWFRAME_EXPECT(again.has_value() && (*again)->fingerprint() == navmesh.fingerprint());

    // The wall gone from the tiles it stood on: straight across.
    const std::vector<Mesh> kOpen = {floor(0, 0, 20, 20)};
    RAWFRAME_EXPECT(navmesh.bake(kOpen, {.minX = 8, .minZ = 0, .maxX = 12, .maxZ = 14}).has_value());
    const auto kStraight = navmesh.path({2, 0, 2}, {18, 0, 2});
    RAWFRAME_EXPECT(kStraight.has_value() && kStraight->end == PathEnd::Reached && kStraight->points.size() == 2 &&
                    std::abs(kStraight->length - 16) < 0.05);
    RAWFRAME_EXPECT(navmesh.statistics().bakes == 2 && navmesh.statistics().searches == 2);
}

RAWFRAME_TEST(AnIslandIsReachedOnlyPartWayAndAPointOffTheNavmeshNotAtAll) {
    auto made = Navmesh::create({});
    RAWFRAME_EXPECT(made.has_value());
    if (!made.has_value()) {
        return;
    }
    Navmesh& navmesh = **made;
    const std::vector<Mesh> kIslands = {floor(0, 0, 8, 8), floor(12, 0, 20, 8)};
    RAWFRAME_EXPECT(navmesh.bake(kIslands, {.minX = 0, .minZ = 0, .maxX = 20, .maxZ = 8}).has_value());
    const auto kAcross = navmesh.path({2, 0, 2}, {18, 0, 2});
    RAWFRAME_EXPECT(kAcross.has_value() && kAcross->end == PathEnd::Partial && !kAcross->points.empty());
    // No edge of the start island leads on: the path is its start.
    RAWFRAME_EXPECT(kAcross.has_value() && kAcross->points.size() == 1);
    const auto kOff = navmesh.path({2, 0, 2}, {2, 0, 50});
    RAWFRAME_EXPECT(kOff.has_value() && kOff->end == PathEnd::OffMesh && kOff->points.empty());
    RAWFRAME_EXPECT(!navmesh.nearest({2, 0, 50}).has_value());
    const auto kNearest = navmesh.nearest({2, 1, 2});
    RAWFRAME_EXPECT(kNearest.has_value() && near(*kNearest, {2, 0.1, 2}, 0.01));
    const auto kNotFinite = navmesh.path({NAN, 0, 0}, {2, 0, 2});
    RAWFRAME_EXPECT(!kNotFinite.has_value() && kNotFinite.error().code() == code(NavigationError::Invalid));
    // Finite but far past what Maul Nav's floats hold, or too small to
    // tell from nought: a program may pass any of them.
    for (const double kHostile : {1e300, -1e300, 4e38, -4e38, 1e-300, -0.0}) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            Point at{2, 0, 2};
            at[axis] = kHostile;
            const auto kFrom = navmesh.path(at, {2, 0, 2});
            const auto kTo = navmesh.path({2, 0, 2}, at);
            RAWFRAME_EXPECT(!kFrom.has_value() || kFrom->points.size() <= 2);
            RAWFRAME_EXPECT(!kTo.has_value() || kTo->points.size() <= 2);
            static_cast<void>(navmesh.nearest(at));
            static_cast<void>(navmesh.nearest({2, 0, 2}, kHostile));
        }
    }
}

RAWFRAME_TEST(SettingsAndAreasMaulNavRefusesAreRefused) {
    const auto kFlat = Navmesh::create({.cellSize = 0});
    RAWFRAME_EXPECT(!kFlat.has_value() && kFlat.error().code() == code(NavigationError::Invalid));
    const auto kTall = Navmesh::create({.agent = {.height = 0}});
    RAWFRAME_EXPECT(!kTall.has_value());
    auto made = Navmesh::create({.maximumTiles = 2});
    RAWFRAME_EXPECT(made.has_value());
    if (!made.has_value()) {
        return;
    }
    const std::vector<Mesh> kFloor = {floor(0, 0, 20, 20)};
    // Four tiles where two may be, a backward area, and a mesh that is not
    // whole triangles: nothing is committed.
    RAWFRAME_EXPECT(!(*made)->bake(kFloor, {.minX = 0, .minZ = 0, .maxX = 20, .maxZ = 20}).has_value());
    RAWFRAME_EXPECT(!(*made)->bake(kFloor, {.minX = 5, .minZ = 0, .maxX = 1, .maxZ = 1}).has_value());
    // Finite, but so far from the grid that no tile index holds its places.
    RAWFRAME_EXPECT(!(*made)->bake(kFloor, {.minX = 0, .minZ = 0, .maxX = 1e30, .maxZ = 1}).has_value());
    RAWFRAME_EXPECT(!(*made)->bake(kFloor, {.minX = -1e30, .minZ = 0, .maxX = 1, .maxZ = 1}).has_value());
    RAWFRAME_EXPECT(!(*made)->bake(kFloor, {.minX = 0, .minZ = 1e30, .maxX = 1, .maxZ = 1e30}).has_value());
    const std::vector<Mesh> kTorn = {Mesh{.vertices = {{0, 0, 0}, {1, 0, 0}}, .indices = {0, 1}}};
    RAWFRAME_EXPECT(!(*made)->bake(kTorn, {.minX = 0, .minZ = 0, .maxX = 1, .maxZ = 1}).has_value());
    RAWFRAME_EXPECT((*made)->statistics().tiles == 0 && (*made)->statistics().bakes == 0);
    // Two tiles, then two more elsewhere: each bake fits, but the navmesh
    // holds two, so the second runs out of room and keeps the first's.
    const std::vector<Mesh> kWide = {floor(0, 0, 80, 20)};
    RAWFRAME_EXPECT((*made)->bake(kWide, {.minX = 1, .minZ = 1, .maxX = 1, .maxZ = 1}).has_value());
    RAWFRAME_EXPECT((*made)->bake(kWide, {.minX = 30, .minZ = 1, .maxX = 30, .maxZ = 1}).has_value());
    const auto kFull = (*made)->bake(kWide, {.minX = 60, .minZ = 1, .maxX = 60, .maxZ = 1});
    RAWFRAME_EXPECT(!kFull.has_value() && kFull.error().code() == code(NavigationError::Limit));
    RAWFRAME_EXPECT((*made)->statistics().tiles == 2);
}

RAWFRAME_TEST(APathWeighsItsAreasCostsAndKeepsToTheUsableOnes) {
    // A floor twenty meters square with a strip of mud (area 2) across its
    // middle but for a road (plain ground) at its east end.
    Mesh west = floor(0, 0, 20, 8);
    Mesh mud = floor(0, 8, 16, 12);
    mud.areas = {2, 2};
    Mesh road = floor(16, 8, 20, 12);
    Mesh east = floor(0, 12, 20, 20);
    const std::vector<Mesh> kGround = {west, mud, road, east};
    auto made = Navmesh::create({});
    RAWFRAME_EXPECT(made.has_value() &&
                    (*made)->bake(kGround, {.minX = 0, .minZ = 0, .maxX = 20, .maxZ = 20}).has_value());
    if (!made.has_value()) {
        return;
    }
    Navmesh& navmesh = **made;
    // Straight across the mud while it costs one.
    const auto kStraight = navmesh.path({2, 0, 2}, {2, 0, 18});
    RAWFRAME_EXPECT(kStraight.has_value() && kStraight->end == PathEnd::Reached && kStraight->length < 16.5);
    // At ten a meter, round by the road, longer.
    PathCosts dear;
    dear.perMeter[2] = 10;
    const auto kRound = navmesh.path({2, 0, 2}, {2, 0, 18}, 2, &dear);
    RAWFRAME_EXPECT(kRound.has_value() && kRound->end == PathEnd::Reached && kRound->length > 30);
    // Not usable at all: round by the road too.
    PathCosts dry;
    dry.usable &= ~(std::uint64_t{1} << 2U);
    const auto kDry = navmesh.path({2, 0, 2}, {2, 0, 18}, 2, &dry);
    RAWFRAME_EXPECT(kDry.has_value() && kDry->end == PathEnd::Reached && kDry->length > 30);
    // A cost out of its bounds is refused, and so are areas not one a
    // triangle or out of range.
    PathCosts free;
    free.perMeter[2] = 0;
    const auto kFree = navmesh.path({2, 0, 2}, {2, 0, 18}, 2, &free);
    RAWFRAME_EXPECT(!kFree.has_value() && kFree.error().code() == code(NavigationError::Invalid));
    Mesh torn = floor(0, 0, 4, 4);
    torn.areas = {2};
    const std::vector<Mesh> kTorn = {torn};
    RAWFRAME_EXPECT(!navmesh.bake(kTorn, {.minX = 0, .minZ = 0, .maxX = 4, .maxZ = 4}).has_value());
    torn.areas = {2, 64};
    const std::vector<Mesh> kOutOfRange = {torn};
    RAWFRAME_EXPECT(!navmesh.bake(kOutOfRange, {.minX = 0, .minZ = 0, .maxX = 4, .maxZ = 4}).has_value());
}

RAWFRAME_TEST(AVolumeMarksTheGroundItHoldsOrClosesIt) {
    // One plain floor twenty meters square; a volume across its middle but
    // for its east end makes that strip mud (area 2).
    const std::vector<Mesh> kGround = {floor(0, 0, 20, 20)};
    const std::vector<Volume> kMud = {
        Volume{.ring = {{0, 8}, {16, 8}, {16, 12}, {0, 12}}, .minY = -1, .maxY = 1, .area = 2}};
    auto made = Navmesh::create({});
    RAWFRAME_EXPECT(made.has_value() &&
                    (*made)->bake(kGround, {.minX = 0, .minZ = 0, .maxX = 20, .maxZ = 20}, kMud).has_value());
    if (!made.has_value()) {
        return;
    }
    Navmesh& navmesh = **made;
    // Straight across while mud costs one, round by the east end at ten.
    const auto kStraight = navmesh.path({2, 0, 2}, {2, 0, 18});
    RAWFRAME_EXPECT(kStraight.has_value() && kStraight->end == PathEnd::Reached && kStraight->length < 16.5);
    PathCosts dear;
    dear.perMeter[2] = 10;
    const auto kRound = navmesh.path({2, 0, 2}, {2, 0, 18}, 2, &dear);
    RAWFRAME_EXPECT(kRound.has_value() && kRound->end == PathEnd::Reached && kRound->length > 30);
    // A volume above the ground holds none of it: straight across at ten.
    const std::vector<Volume> kHigh = {
        Volume{.ring = {{0, 8}, {16, 8}, {16, 12}, {0, 12}}, .minY = 3, .maxY = 4, .area = 2}};
    RAWFRAME_EXPECT(navmesh.bake(kGround, {.minX = 0, .minZ = 0, .maxX = 20, .maxZ = 20}, kHigh).has_value());
    const auto kUnder = navmesh.path({2, 0, 2}, {2, 0, 18}, 2, &dear);
    RAWFRAME_EXPECT(kUnder.has_value() && kUnder->end == PathEnd::Reached && kUnder->length < 16.5);
    // Closed the whole way across: the far side is out of reach.
    const std::vector<Volume> kRiver = {
        Volume{.ring = {{-1, 8}, {21, 8}, {21, 12}, {-1, 12}}, .minY = -1, .maxY = 1, .kind = VolumeKind::Closed}};
    RAWFRAME_EXPECT(navmesh.bake(kGround, {.minX = 0, .minZ = 0, .maxX = 20, .maxZ = 20}, kRiver).has_value());
    const auto kCut = navmesh.path({2, 0, 2}, {2, 0, 18});
    RAWFRAME_EXPECT(kCut.has_value() && kCut->end != PathEnd::Reached);
    // A ring of two points, heights backward, a point not finite, and an
    // area out of range are refused, the navmesh left as it was.
    const std::vector<std::vector<Volume>> kWrong = {
        {Volume{.ring = {{0, 0}, {4, 4}}, .minY = -1, .maxY = 1}},
        {Volume{.ring = {{0, 0}, {4, 0}, {4, 4}}, .minY = 1, .maxY = -1}},
        {Volume{.ring = {{0, 0}, {4, 0}, {4, std::nan("")}}, .minY = -1, .maxY = 1}},
        {Volume{.ring = {{0, 0}, {4, 0}, {4, 4}}, .minY = -1, .maxY = 1, .area = 0}},
        {Volume{.ring = {{0, 0}, {4, 0}, {4, 4}}, .minY = -1, .maxY = 1, .area = 64}},
    };
    for (const std::vector<Volume>& kVolumes : kWrong) {
        const result::Status kBaked = navmesh.bake(kGround, {.minX = 0, .minZ = 0, .maxX = 20, .maxZ = 20}, kVolumes);
        RAWFRAME_EXPECT(!kBaked.has_value() && kBaked.error().code() == code(NavigationError::Invalid));
    }
    const auto kStill = navmesh.path({2, 0, 2}, {2, 0, 18});
    RAWFRAME_EXPECT(kStill.has_value() && kStill->end != PathEnd::Reached);
}
