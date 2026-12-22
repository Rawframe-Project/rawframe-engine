// Navmeshes: a floor with a wall baked for an agent, a path around
// the wall's end, the same bytes from the same geometry, the wall removed
// by baking its tiles again and the path then straight, an island the
// path cannot reach, a point off the navmesh, settings Maul Nav refuses,
// and volumes marking ground as an area or closing it.

#include "rawframe/navigation/errors.h"
#include "rawframe/navigation/navmesh.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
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

RAWFRAME_TEST(ALinkCrossesAGapWhileItIsThereAndEnabled) {
    auto made = Navmesh::create({});
    RAWFRAME_EXPECT(made.has_value());
    if (!made.has_value()) {
        return;
    }
    Navmesh& navmesh = **made;
    // Two floors four meters apart, as the island test's.
    const std::vector<Mesh> kIslands = {floor(0, 0, 8, 8), floor(12, 0, 20, 8)};
    RAWFRAME_EXPECT(navmesh.bake(kIslands, {.minX = 0, .minZ = 0, .maxX = 20, .maxZ = 8}).has_value());
    const auto kReached = [&navmesh](const Point& from, const Point& to) {
        const auto kPath = navmesh.path(from, to);
        return kPath.has_value() && kPath->end == PathEnd::Reached;
    };
    // Added, the link is not crossed until a commit.
    const auto kJump = navmesh.addLink(
        {.start = {7, 0, 4}, .end = {13, 0, 4}, .cost = 3, .kind = static_cast<std::uint8_t>(LinkKind::Jump)});
    RAWFRAME_EXPECT(kJump.has_value());
    if (!kJump.has_value()) {
        return;
    }
    RAWFRAME_EXPECT(!kReached({2, 0, 4}, {18, 0, 4}) && !navmesh.link(*kJump).has_value());
    RAWFRAME_EXPECT(navmesh.commit().has_value());
    const auto kAcross = navmesh.path({2, 0, 4}, {18, 0, 4});
    RAWFRAME_EXPECT(kAcross.has_value() && kAcross->end == PathEnd::Reached);
    if (kAcross.has_value()) {
        // The path says where the link is taken and lands, and what it is.
        RAWFRAME_EXPECT(kAcross->links.size() == 1);
        if (kAcross->links.size() == 1 && kAcross->links[0].point + 1 < kAcross->points.size()) {
            const PathLink& kTaken = kAcross->links[0];
            RAWFRAME_EXPECT(kTaken.link == *kJump && kTaken.kind == static_cast<std::uint8_t>(LinkKind::Jump));
            RAWFRAME_EXPECT(near(kAcross->points[kTaken.point], {7, 0.1, 4}, 0.3) &&
                            near(kAcross->points[kTaken.point + 1], {13, 0.1, 4}, 0.3));
        }
        // Straight along: sixteen meters, the link's six among them.
        RAWFRAME_EXPECT(std::abs(kAcross->length - 16) < 0.5);
    }
    const auto kState = navmesh.link(*kJump);
    RAWFRAME_EXPECT(kState.has_value() && kState->attached && kState->enabled);
    // One way: not back.
    RAWFRAME_EXPECT(!kReached({18, 0, 4}, {2, 0, 4}));
    // Disabled, as a door locked, then enabled again.
    RAWFRAME_EXPECT(navmesh.enableLink(*kJump, false).has_value() && navmesh.commit().has_value());
    RAWFRAME_EXPECT(!kReached({2, 0, 4}, {18, 0, 4}));
    const auto kLocked = navmesh.link(*kJump);
    RAWFRAME_EXPECT(kLocked.has_value() && kLocked->attached && !kLocked->enabled);
    RAWFRAME_EXPECT(navmesh.enableLink(*kJump, true).has_value() && navmesh.commit().has_value());
    RAWFRAME_EXPECT(kReached({2, 0, 4}, {18, 0, 4}));
    // A tile baked again keeps the link, snapped again.
    RAWFRAME_EXPECT(navmesh.bake(kIslands, {.minX = 0, .minZ = 0, .maxX = 20, .maxZ = 8}).has_value());
    RAWFRAME_EXPECT(kReached({2, 0, 4}, {18, 0, 4}));
    // Removed, it is gone, and gone again is refused.
    RAWFRAME_EXPECT(navmesh.removeLink(*kJump).has_value() && navmesh.commit().has_value());
    RAWFRAME_EXPECT(!kReached({2, 0, 4}, {18, 0, 4}) && !navmesh.link(*kJump).has_value());
    RAWFRAME_EXPECT(!navmesh.removeLink(*kJump).has_value() && !navmesh.enableLink(*kJump, true).has_value());

    // Both ways, and with ends that snap to nothing: never crossed.
    const auto kBoth = navmesh.addLink({.start = {7, 0, 2}, .end = {13, 0, 2}, .twoWay = true});
    const auto kAstray = navmesh.addLink({.start = {7, 0, 40}, .end = {13, 0, 40}});
    RAWFRAME_EXPECT(kBoth.has_value() && kAstray.has_value() && navmesh.commit().has_value());
    RAWFRAME_EXPECT(kReached({18, 0, 4}, {2, 0, 4}) && kReached({2, 0, 4}, {18, 0, 4}));
    if (kAstray.has_value()) {
        const auto kAstrayState = navmesh.link(*kAstray);
        RAWFRAME_EXPECT(kAstrayState.has_value() && !kAstrayState->attached);
    }

    // Refused: a point not finite, a kind past the last, a radius, cost or
    // width past its bound or below nought, and a point far past the ground.
    const std::array<Link, 7> kWrong = {
        Link{.start = {NAN, 0, 0}, .end = {13, 0, 4}},
        Link{.start = {7, 0, 4}, .end = {13, 0, 4}, .kind = kLinkKinds},
        Link{.start = {7, 0, 4}, .end = {13, 0, 4}, .radius = 1000},
        Link{.start = {7, 0, 4}, .end = {13, 0, 4}, .radius = -1},
        Link{.start = {7, 0, 4}, .end = {13, 0, 4}, .cost = 1e12},
        Link{.start = {7, 0, 4}, .end = {13, 0, 4}, .width = 1000},
        Link{.start = {7, 0, 4}, .end = {1e9, 0, 4}},
    };
    for (const Link& kLink : kWrong) {
        const auto kRefused = navmesh.addLink(kLink);
        RAWFRAME_EXPECT(!kRefused.has_value() && kRefused.error().code() == code(NavigationError::Invalid));
    }
}

RAWFRAME_TEST(LinksAreMadeForDropsOffALedgeAndJumpsAcrossAGap) {
    auto made = Navmesh::create({});
    RAWFRAME_EXPECT(made.has_value());
    if (!made.has_value()) {
        return;
    }
    Navmesh& navmesh = **made;
    // A ledge two meters high, with a floor beside it below, across a gap
    // a meter wide from the first floor: a drop off the ledge lands on it,
    // and a jump crosses the gap. The ledge has no bottom face, which
    // would be ground under its top with room to stand. Each floor's edge
    // is the agent's radius in, so the jump is longer than the gap.
    Mesh ledge = box({0, 0, 10}, {8, 2, 18});
    ledge.indices.resize(30);
    const std::vector<Mesh> kGround = {floor(0, 0, 20, 8), ledge, floor(8.5, 9, 20, 18)};
    RAWFRAME_EXPECT(navmesh.bake(kGround, {.minX = 0, .minZ = 0, .maxX = 20, .maxZ = 18}).has_value());
    const LinkGeneration kFar{.jumpMax = 3};
    const auto kLinks = navmesh.generateLinks(kFar);
    RAWFRAME_EXPECT(kLinks.has_value() && !kLinks->empty());
    if (!kLinks.has_value()) {
        return;
    }
    std::size_t drops = 0;
    std::size_t jumps = 0;
    for (const Link& kLink : *kLinks) {
        drops += kLink.kind == static_cast<std::uint8_t>(LinkKind::Drop) && kLink.start[1] > 1.5 ? 1 : 0;
        jumps += kLink.kind == static_cast<std::uint8_t>(LinkKind::Jump) ? 1 : 0;
    }
    std::printf("generated: %zu links, %zu drops off the ledge, %zu jumps\n", kLinks->size(), drops, jumps);
    RAWFRAME_EXPECT(drops > 0 && jumps > 0);
    // The same navmesh gives the same links.
    const auto kAgain = navmesh.generateLinks(kFar);
    RAWFRAME_EXPECT(kAgain.has_value() && std::ranges::equal(*kAgain, *kLinks, [](const Link& one, const Link& other) {
                        return one.start == other.start && one.end == other.end && one.radius == other.radius &&
                               one.cost == other.cost && one.kind == other.kind && one.twoWay == other.twoWay &&
                               one.width == other.width;
                    }));
    // Off the ledge before them, nought; with them, down.
    RAWFRAME_EXPECT(navmesh.path({4, 2, 14}, {4, 0, 4}).has_value());
    const auto kStuck = navmesh.path({4, 2, 14}, {4, 0, 4});
    RAWFRAME_EXPECT(kStuck.has_value() && kStuck->end != PathEnd::Reached);
    for (const Link& kLink : *kLinks) {
        RAWFRAME_EXPECT(navmesh.addLink(kLink).has_value());
    }
    RAWFRAME_EXPECT(navmesh.commit().has_value());
    const auto kDown = navmesh.path({4, 2, 14}, {4, 0, 4});
    RAWFRAME_EXPECT(kDown.has_value() && kDown->end == PathEnd::Reached && kDown->links.size() == 2);
    if (kDown.has_value() && kDown->links.size() == 2) {
        // Off the ledge first, from the corner the path reaches on it.
        RAWFRAME_EXPECT(kDown->links[0].kind == static_cast<std::uint8_t>(LinkKind::Drop) &&
                        kDown->links[0].point == 1 && kDown->points[1][1] > 1.5 && kDown->points[2][1] < 0.5);
        RAWFRAME_EXPECT(kDown->links[1].kind == static_cast<std::uint8_t>(LinkKind::Jump) &&
                        kDown->links[1].point > kDown->links[0].point);
    }
    // No jumps asked, none made; a spacing under a cell is refused.
    const auto kDropsOnly = navmesh.generateLinks({.jumpMax = 0});
    RAWFRAME_EXPECT(kDropsOnly.has_value() && std::ranges::none_of(*kDropsOnly, [](const Link& link) {
                        return link.kind == static_cast<std::uint8_t>(LinkKind::Jump);
                    }));
    const auto kFine = navmesh.generateLinks({.spacing = 0.01});
    RAWFRAME_EXPECT(!kFine.has_value() && kFine.error().code() == code(NavigationError::Invalid));
}

namespace {

/// Walks from `from` by `flow`, at most half a meter a step and `steps`
/// steps, across a link where the way takes one to its landing: where it
/// arrives, the links it crossed, and whether it arrived.
struct FlowWalk {
    Point at{};
    std::size_t links = 0;
    bool arrived = false;
};

FlowWalk walkFlow(const Navmesh& navmesh, const NavmeshFlow& flow, Point from, std::size_t steps) {
    FlowWalk walk{.at = from};
    for (std::size_t step = 0; step < steps; ++step) {
        const auto kStep = navmesh.flowStep(flow, walk.at);
        if (!kStep.has_value() || !kStep->found) {
            return walk;
        }
        const double kX = kStep->toward[0] - walk.at[0];
        const double kZ = kStep->toward[2] - walk.at[2];
        const double kFar = std::sqrt((kX * kX) + (kZ * kZ));
        if (kStep->arrived && kFar < 0.05) {
            walk.arrived = true;
            return walk;
        }
        if (kStep->link.has_value() && kFar < 0.05) {
            const auto kLink = navmesh.link(*kStep->link);
            if (!kLink.has_value()) {
                return walk;
            }
            // The landing is the link's end, which the test knows.
            walk.at = {13, 0, walk.at[2]};
            ++walk.links;
            continue;
        }
        const double kPace = std::min(0.5, kFar);
        walk.at = kFar > 0 ? Point{walk.at[0] + (kX / kFar * kPace), kStep->toward[1], walk.at[2] + (kZ / kFar * kPace)}
                           : kStep->toward;
    }
    return walk;
}

} // namespace

RAWFRAME_TEST(AFlowFieldLeadsEveryPlaceToTheNearestGoal) {
    auto made = Navmesh::create({});
    auto field = NavmeshFlow::create();
    RAWFRAME_EXPECT(made.has_value() && field.has_value());
    if (!made.has_value() || !field.has_value()) {
        return;
    }
    Navmesh& navmesh = **made;
    NavmeshFlow& flow = **field;
    // The wall of the first test: two meters high, from the floor's south
    // side fourteen meters in.
    const Area kLot{.minX = 0, .minZ = 0, .maxX = 20, .maxZ = 20};
    const std::vector<Mesh> kWalled = {floor(0, 0, 20, 20), box({8, 0, 0}, {12, 2, 14})};
    RAWFRAME_EXPECT(navmesh.bake(kWalled, kLot).has_value());
    RAWFRAME_EXPECT(!flow.current(navmesh));
    const std::array<Point, 1> kBeyond = {Point{18, 0, 2}};
    RAWFRAME_EXPECT(navmesh.buildFlow(flow, kBeyond).has_value() && flow.current(navmesh));
    // From the west side the way goes round the wall's north end, about as
    // far as the path, and following it arrives.
    const auto kPath = navmesh.path({2, 0, 2}, {18, 0, 2});
    const auto kFirst = navmesh.flowStep(flow, {2, 0, 2});
    RAWFRAME_EXPECT(kPath.has_value() && kFirst.has_value());
    if (kPath.has_value() && kFirst.has_value()) {
        std::printf("flow: toward %.2f %.2f %.2f, %.3f m; path %.3f m\n",
                    kFirst->toward[0],
                    kFirst->toward[1],
                    kFirst->toward[2],
                    kFirst->remaining,
                    kPath->length);
        RAWFRAME_EXPECT(kFirst->found && !kFirst->arrived && !kFirst->link.has_value());
        // The field weighs each polygon from its portal's middle, so it
        // runs longer than the path pulled tight, but not by half.
        RAWFRAME_EXPECT(kFirst->remaining >= kPath->length && kFirst->remaining < kPath->length * 1.5);
    }
    const FlowWalk kWalked = walkFlow(navmesh, flow, {2, 0, 2}, 200);
    RAWFRAME_EXPECT(kWalked.arrived && near(kWalked.at, {18, 0.1, 2}, 0.3));
    // Of two goals, the nearer: the north-west corner from beside it.
    const std::array<Point, 2> kTwo = {Point{18, 0, 2}, Point{2, 0, 18}};
    RAWFRAME_EXPECT(navmesh.buildFlow(flow, kTwo).has_value());
    const auto kNear = navmesh.flowStep(flow, {2, 0, 14});
    RAWFRAME_EXPECT(kNear.has_value() && kNear->found && kNear->remaining < 5);
    // Off the navmesh, nothing is found where the point is.
    const auto kOff = navmesh.flowStep(flow, {2, 0, 40});
    RAWFRAME_EXPECT(kOff.has_value() && !kOff->found && (kOff->toward == Point{2, 0, 40}));
    // Baked again, the field is no longer current until it is built again.
    RAWFRAME_EXPECT(navmesh.bake(kWalled, kLot).has_value() && !flow.current(navmesh));
    const auto kStale = navmesh.flowStep(flow, {2, 0, 2});
    RAWFRAME_EXPECT(!kStale.has_value() && kStale.error().code() == code(NavigationError::Invalid));
    RAWFRAME_EXPECT(navmesh.buildFlow(flow, kTwo).has_value() && flow.current(navmesh));
    // Refused: too many goals, a goal not finite, a field of no room; and a
    // field too small for the navmesh.
    const std::vector<Point> kMany(kMaximumFlowGoals + 1, Point{2, 0, 2});
    RAWFRAME_EXPECT(!navmesh.buildFlow(flow, kMany).has_value());
    const std::array<Point, 1> kNan = {Point{NAN, 0, 2}};
    RAWFRAME_EXPECT(!navmesh.buildFlow(flow, kNan).has_value() && !flow.current(navmesh));
    const auto kNoRoom = NavmeshFlow::create({.polygons = 0});
    RAWFRAME_EXPECT(!kNoRoom.has_value() && kNoRoom.error().code() == code(NavigationError::Invalid));
    auto small = NavmeshFlow::create({.polygons = 1});
    RAWFRAME_EXPECT(small.has_value());
    if (small.has_value()) {
        const auto kCramped = navmesh.buildFlow(**small, kBeyond);
        RAWFRAME_EXPECT(!kCramped.has_value() && kCramped.error().code() == code(NavigationError::Limit));
    }
}

RAWFRAME_TEST(AFlowFieldHasRoomForANavmeshOfManyTiles) {
    // 66 by 66 tiles of eight meters: more than a field's default 4,096.
    auto made = Navmesh::create({.cellSize = 0.5, .tileCells = 16});
    RAWFRAME_EXPECT(made.has_value());
    if (!made.has_value()) {
        return;
    }
    Navmesh& navmesh = **made;
    const Area kLot{.minX = 0, .minZ = 0, .maxX = 528, .maxZ = 528};
    RAWFRAME_EXPECT(navmesh.bake(std::vector<Mesh>{floor(0, 0, 528, 528)}, kLot).has_value());
    RAWFRAME_EXPECT(navmesh.statistics().tiles == 66 * 66);
    const std::array<Point, 1> kFar = {Point{524, 0, 524}};
    auto small = NavmeshFlow::create();
    auto field = NavmeshFlow::create(navmesh.flowRoom());
    RAWFRAME_EXPECT(small.has_value() && field.has_value());
    if (!small.has_value() || !field.has_value()) {
        return;
    }
    const auto kCramped = navmesh.buildFlow(**small, kFar);
    RAWFRAME_EXPECT(!kCramped.has_value() && kCramped.error().code() == code(NavigationError::Limit));
    RAWFRAME_EXPECT(navmesh.buildFlow(**field, kFar).has_value());
    const auto kStep = navmesh.flowStep(**field, {4, 0, 4});
    RAWFRAME_EXPECT(kStep.has_value() && kStep->found && kStep->remaining > 700);
}

RAWFRAME_TEST(AFlowFieldTakesTheLinksAcrossWhatTheGroundDoesNot) {
    auto made = Navmesh::create({});
    auto field = NavmeshFlow::create();
    RAWFRAME_EXPECT(made.has_value() && field.has_value());
    if (!made.has_value() || !field.has_value()) {
        return;
    }
    Navmesh& navmesh = **made;
    NavmeshFlow& flow = **field;
    // Two floors four meters apart, the goal on the east one.
    const std::vector<Mesh> kIslands = {floor(0, 0, 8, 8), floor(12, 0, 20, 8)};
    RAWFRAME_EXPECT(navmesh.bake(kIslands, {.minX = 0, .minZ = 0, .maxX = 20, .maxZ = 8}).has_value());
    const std::array<Point, 1> kEast = {Point{18, 0, 4}};
    RAWFRAME_EXPECT(navmesh.buildFlow(flow, kEast).has_value());
    const auto kCut = navmesh.flowStep(flow, {2, 0, 4});
    RAWFRAME_EXPECT(kCut.has_value() && !kCut->found);
    // A jump across: a commit leaves the field behind, and built again it
    // leads to the takeoff, across, and on.
    const auto kJump = navmesh.addLink(
        {.start = {7, 0, 4}, .end = {13, 0, 4}, .cost = 3, .kind = static_cast<std::uint8_t>(LinkKind::Jump)});
    RAWFRAME_EXPECT(kJump.has_value() && navmesh.commit().has_value() && !flow.current(navmesh));
    RAWFRAME_EXPECT(navmesh.buildFlow(flow, kEast).has_value());
    const FlowWalk kWalked = walkFlow(navmesh, flow, {2, 0, 4}, 100);
    RAWFRAME_EXPECT(kWalked.arrived && kWalked.links == 1 && near(kWalked.at, {18, 0.1, 4}, 0.3));
}
