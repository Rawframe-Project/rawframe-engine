// Where a cover's clumps stand: as many as the ground's shares ask for, each
// in its own cell and on its ground; the same clump for every camera that
// sees it; one ring taking over from another without a gap; none by a
// cleared line, on a bank too steep, or where there is no ground; and
// gathered where a kind drifts.

#include "rawframe/cover/cover.h"
#include "rawframe/cover/placement.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <string>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::cover;

namespace {

/// A ground of one height, of the same shares everywhere, west of `end`.
class Flat final : public Ground {
public:
    explicit Flat(std::vector<float> shares, float height = 2, float steepness = 0, double end = 1e9)
        : shares_(std::move(shares)), height_(height), steepness_(steepness), end_(end) {
    }
    std::optional<Point> at(double x, double /*z*/, std::span<float> shares) const override {
        if (x >= end_) {
            return std::nullopt;
        }
        std::ranges::copy(shares_, shares.begin());
        return Point{.height = height_, .steepness = steepness_};
    }

private:
    std::vector<float> shares_;
    float height_;
    float steepness_;
    double end_;
};

constexpr std::string_view kDraws = "draw 0 0000000000000001 0000000000000002\n";

Cover read(const std::string& text) {
    auto made = parseCover(text);
    RAWFRAME_EXPECT(made.has_value());
    return made.has_value() ? *std::move(made) : Cover{};
}

/// How many of the hundred by hundred cells about the origin grow each kind.
std::map<std::uint32_t, int> grown(const Cover& cover, const Ground& ground, std::span<const Cleared> lines = {}) {
    std::map<std::uint32_t, int> count;
    for (std::int32_t row = -50; row < 50; ++row) {
        for (std::int32_t column = -50; column < 50; ++column) {
            if (const auto kClump = clumpAt(cover, 0, column, row, ground, lines)) {
                ++count[kClump->kind];
            }
        }
    }
    return count;
}

} // namespace

RAWFRAME_TEST(TheGroundsSharesSayHowManyClumpsGrow) {
    const Cover kCover =
        read("cover 1\nseed 3\nring 0.5 20 30\nkind wheat\non wheat 1 0.7 0.9\non stubble 0.5 0.1 0.2\n" +
             std::string{kDraws} + "kind grass\non turf 1 0.2 0.4\n" + std::string{kDraws});
    RAWFRAME_EXPECT(layersOf(kCover) == (std::vector<std::string_view>{"wheat", "stubble", "turf"}));
    const Flat kGround{{0.4F, 0.2F, 0.3F}};
    auto count = grown(kCover, kGround);
    // Of 10,000 cells: wheat 0.4 and half of 0.2, grass 0.3.
    RAWFRAME_EXPECT(std::abs(count[0] - 5000) < 200 && std::abs(count[1] - 3000) < 200);
    int stubble = 0;
    for (std::int32_t row = -50; row < 50; ++row) {
        for (std::int32_t column = -50; column < 50; ++column) {
            const auto kClump = clumpAt(kCover, 0, column, row, kGround, {});
            if (!kClump.has_value()) {
                continue;
            }
            // In its own cell, on the ground, as high as its layer lets it.
            RAWFRAME_EXPECT(std::floor(kClump->x / 0.5) == column && std::floor(kClump->z / 0.5) == row);
            RAWFRAME_EXPECT(kClump->y == 2 && kClump->yaw >= 0 && kClump->yaw < 6.2832F && kClump->random >= 0 &&
                            kClump->random < 1);
            const Growth& kGrowth = kCover.kinds[kClump->kind].on[kClump->growth];
            RAWFRAME_EXPECT(kClump->height >= static_cast<float>(kGrowth.least) &&
                            kClump->height <= static_cast<float>(kGrowth.most));
            stubble += kGrowth.layer == "stubble" ? 1 : 0;
        }
    }
    RAWFRAME_EXPECT(std::abs(stubble - 1000) < 150);
    // Bare of every layer, or where there is no ground, nothing.
    RAWFRAME_EXPECT(grown(kCover, Flat{{0, 0, 0}}).empty() && grown(kCover, Flat{{1, 0, 0}, 0, 0, -1e9}).empty());
    // Another seed grows another field.
    Cover other = kCover;
    other.seed = 4;
    RAWFRAME_EXPECT(clumpAt(other, 0, 1, 1, Flat{{1, 0, 0}}, {})->x !=
                    clumpAt(kCover, 0, 1, 1, Flat{{1, 0, 0}}, {})->x);
}

RAWFRAME_TEST(EveryCameraSeesTheSameField) {
    // Twelve kilometers from the origin, as far from it as a long ride goes.
    const Cover kCover = read("cover 1\nring 0.5 10 14\nkind grass\non turf 0.8 0.2 0.4\n" + std::string{kDraws});
    const Flat kGround{{1.0F}};
    const std::vector<Clump> kHere = clumpsAround(kCover, 0, {3, 4, 12'000}, kGround, {});
    const std::vector<Clump> kThere = clumpsAround(kCover, 0, {8, 4, 12'003}, kGround, {});
    RAWFRAME_EXPECT(kHere.size() > 1000 && kThere.size() > 1000);
    std::map<std::pair<double, double>, const Clump*> seen;
    for (const Clump& each : kHere) {
        seen.emplace(std::pair{each.x, each.z}, &each);
    }
    int both = 0;
    for (const Clump& each : kThere) {
        const double kFromHere = std::hypot(each.x - 3, each.y - 4, each.z - 12'000);
        const auto kSame = seen.find({each.x, each.z});
        if (kSame != seen.end()) {
            // As high and wide too, but where an edge is taking it away.
            Clump same = *kSame->second;
            const double kFromThere = std::hypot(each.x - 8, each.y - 4, each.z - 12'003);
            RAWFRAME_EXPECT(std::max(kFromHere, kFromThere) > 10 || same.height == each.height);
            same.height = each.height;
            same.width = each.width;
            RAWFRAME_EXPECT(same == each);
            ++both;
        }
        // Whole to ten meters: what one shows there, the other does too.
        RAWFRAME_EXPECT(kFromHere > 10 || kSame != seen.end());
    }
    RAWFRAME_EXPECT(both > 500);
}

RAWFRAME_TEST(ARingTakesOverWhereTheOneBeforeThinsOut) {
    const Cover kCover = read("cover 1\nring 0.5 10 14\nring 1 30 40\nkind grass\non turf 1 0.2 0.4\n" +
                              std::string{kDraws} + "draw 1 0000000000000001 0000000000000002\n");
    const Flat kGround{{1.0F}, 0};
    const auto kShare = [&](std::uint32_t ring, double from, double to) {
        int count = 0;
        for (const Clump& each : clumpsAround(kCover, ring, {0, 0, 0}, kGround, {})) {
            const double kApart = std::hypot(each.x, each.z);
            count += kApart >= from && kApart < to ? 1 : 0;
        }
        // Against as many cells as the band has.
        const double kCells = 3.14159265 * ((to * to) - (from * from)) / std::pow(kCover.rings[ring].cell, 2);
        return count / kCells;
    };
    RAWFRAME_EXPECT(kShare(0, 0, 9.5) > 0.95 && kShare(1, 0, 9.9) == 0);
    RAWFRAME_EXPECT(kShare(1, 15, 29) > 0.95 && kShare(0, 14.1, 20) == 0 && kShare(1, 40.1, 50) == 0);
    // Between them, the two shares make one whole.
    RAWFRAME_EXPECT(std::abs(kShare(0, 10, 14) + kShare(1, 10, 14) - 1) < 0.12);
    // A camera high above sees what one as far away along the ground does.
    RAWFRAME_EXPECT(clumpsAround(kCover, 0, {0, 15, 0}, kGround, {}).empty() &&
                    !clumpsAround(kCover, 1, {0, 15, 0}, kGround, {}).empty());
}

RAWFRAME_TEST(NothingGrowsByAClearedLineOrOnASteepBank) {
    const std::string kLawn = "kind grass\non turf 1 0.2 0.4\n" + std::string{kDraws};
    const Cover kCover = read("cover 1\nring 0.5 20 30\nclear line 3.5\n" + kLawn);
    const std::vector<Cleared> kLines = {{.points = {{-30, -30}, {0, 0}, {0, 0}, {30, 0}}, .meters = 3.5}};
    int near = 0;
    for (std::int32_t row = -50; row < 50; ++row) {
        for (std::int32_t column = -50; column < 50; ++column) {
            const auto kClump = clumpAt(kCover, 0, column, row, Flat{{1.0F}}, kLines);
            const double kX = (column + 0.5) * 0.5;
            const double kZ = (row + 0.5) * 0.5;
            // To the nearer of the line's two halves, which meet at the origin.
            const double kToOrigin = std::hypot(kX, kZ);
            const double kApart =
                std::min(kX + kZ < 0 ? std::abs(kX - kZ) / std::sqrt(2) : kToOrigin, kX > 0 ? std::abs(kZ) : kToOrigin);
            // Its cell's middle stands for it, to half the cell's diagonal.
            RAWFRAME_EXPECT(kApart > 3.9 || kApart < 3.1 ? kClump.has_value() == (kApart > 3.5) : true);
            near += kClump.has_value() ? 0 : 1;
        }
    }
    RAWFRAME_EXPECT(near > 1000);
    // No line given for it clears nothing.
    RAWFRAME_EXPECT(grown(kCover, Flat{{1.0F}})[0] == 10'000);
    const Cover kSteep = read("cover 1\nring 0.5 20 30\nkind grass\non turf 1 0.2 0.4\nbare 0.5 0.9\n" +
                              std::string{kDraws} + "kind heath\non turf 1 0.2 0.4\n" + std::string{kDraws});
    RAWFRAME_EXPECT(grown(kSteep, Flat{{1.0F}, 0, 0.5F})[0] == 10'000);
    // Half way it is half as thick, and past it bare: no other kind takes
    // the places it leaves.
    auto half = grown(kSteep, Flat{{1.0F}, 0, 0.7F});
    RAWFRAME_EXPECT(std::abs(half[0] - 5000) < 200 && half[1] == 0);
    RAWFRAME_EXPECT(grown(kSteep, Flat{{1.0F}, 0, 0.9F}).empty());
}

RAWFRAME_TEST(AKindThatDriftsGathersInPatches) {
    const Cover kCover =
        read("cover 1\nring 0.5 20 30\nkind poppy\non turf 1 0.2 0.4\ndrift 8 0.5 0.6\n" + std::string{kDraws});
    const Flat kGround{{1.0F}};
    // Squares of two meters are full or empty far more often than chance
    // would leave them.
    int full = 0;
    int empty = 0;
    int squares = 0;
    for (std::int32_t row = -100; row < 100; row += 4) {
        for (std::int32_t column = -100; column < 100; column += 4) {
            int count = 0;
            for (std::int32_t each = 0; each < 16; ++each) {
                count += clumpAt(kCover, 0, column + (each % 4), row + (each / 4), kGround, {}).has_value() ? 1 : 0;
            }
            full += count == 16 ? 1 : 0;
            empty += count == 0 ? 1 : 0;
            ++squares;
        }
    }
    RAWFRAME_EXPECT(squares == 2500 && full > 400 && empty > 400);
}

RAWFRAME_TEST(ARingGoesWithoutAKindThatHasNoMeshForIt) {
    const std::string kRings = "cover 1\nring 0.5 10 14\nring 1 30 40\n";
    const std::string kOf = "kind poppy\non turf 0.3 0.4 0.7\n" + std::string{kDraws};
    const std::string kIn = "draw 1 0000000000000001 0000000000000002\n";
    const std::string kThen = "kind grass\non turf 0.7 0.2 0.4\n" + std::string{kDraws} + kIn;
    const Cover kNear = read(kRings + kOf + kThen);
    const Cover kBoth = read(kRings + kOf + kIn + kThen);
    const Flat kGround{{1.0F}};
    const std::vector<Clump> kLess = clumpsAround(kNear, 1, {0, 2, 0}, kGround, {});
    std::vector<Clump> grass = clumpsAround(kBoth, 1, {0, 2, 0}, kGround, {});
    const std::size_t kAll = grass.size();
    std::erase_if(grass, [](const Clump& each) {
        return each.kind == 0;
    });
    // Its cells are left empty, not another kind's.
    RAWFRAME_EXPECT(!kLess.empty() && kLess == grass && grass.size() < kAll);
    // The ring it has a mesh for shows it.
    RAWFRAME_EXPECT(std::ranges::contains(clumpsAround(kNear, 0, {0, 2, 0}, kGround, {}), 0U, &Clump::kind));
}

RAWFRAME_TEST(ACellsClumpIsTheSameOnEveryMachine) {
    // The numbers themselves: a field a game was made with does not move,
    // and the device's pass is held to these. Far out as near by.
    const Cover kCover = read("cover 1\nseed 7\nring 0.32 13 17.5\nclear line 3\nkind wheat\non wheat 1 0.76 0.92\n"
                              "drift 32 0.1 0.2\n" +
                              std::string{kDraws});
    const std::vector<Cleared> kLines = {{.points = {{0, 0}, {0, 12'000}}, .meters = 3}};
    const auto kAt = [&](std::int32_t column, std::int32_t row) {
        return clumpAt(kCover, 0, column, row, Flat{{1.0F}}, kLines);
    };
    const auto kNear = kAt(-20, 5);
    RAWFRAME_EXPECT(kNear.has_value() && kNear->x == -6.2798368835449221 && kNear->z == 1.6942657232284546 &&
                    kNear->height == 0x1.cffa06p-1F && kNear->yaw == 0x1.2f2b94p-2F && kNear->random == 0x1.6ba03ap-1F);
    const auto kNorth = kAt(41, 37'499);
    RAWFRAME_EXPECT(kNorth.has_value() && kNorth->x == 13.20319317817688 && kNorth->z == 11999.966015853883 &&
                    kNorth->height == 0x1.912278p-1F && kNorth->yaw == 0x1.383d74p+2F &&
                    kNorth->random == 0x1.1d0c8p-5F);
    const auto kWest = kAt(-37'511, -12);
    RAWFRAME_EXPECT(kWest.has_value() && kWest->x == -12003.38148262024 && kWest->z == -3.6355163955688479 &&
                    kWest->height == 0x1.b5eedap-1F && kWest->yaw == 0x1.068386p+2F && kWest->random == 0x1.9f5c68p-3F);
    // By the cleared line.
    RAWFRAME_EXPECT(!kAt(2, 9).has_value());
}
