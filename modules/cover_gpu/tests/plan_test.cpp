// What a frame grows, before the device does: every clump the plain code
// has is in a block the plan lists, and there is room for it; what is out
// of view or of reach is not listed; and past the most a frame may hold,
// the furthest go without and are counted.

#include "fields.h"
#include "rawframe/cover/placement.h"
#include "rawframe/cover_gpu/plan.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <map>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::cover_gpu;

namespace {

/// The blocks a plan lists of a ring: their first cells.
std::vector<std::pair<std::int32_t, std::int32_t>> blocksOf(const Plan& plan, std::uint32_t ring) {
    std::vector<std::pair<std::int32_t, std::int32_t>> made;
    for (const Batch& batch : plan.batches) {
        for (std::uint32_t at = 0; batch.growing.what[1] == ring && at < batch.blocks; ++at) {
            const std::size_t kWord = batch.growing.what[3] + (std::size_t{at} * 12);
            made.emplace_back(static_cast<std::int32_t>(plan.words[kWord]),
                              static_cast<std::int32_t>(plan.words[kWord + 1]));
        }
    }
    return made;
}

/// A plan that knows nothing of any before it.
Plan planned(std::span<const Shown> covers,
             std::span<const GroundAt> grounds,
             const View& view,
             const MaterialPlace& materials,
             std::uint32_t mostInstances) {
    BlockGrounds none;
    return cover_gpu::planned(covers, grounds, view, materials, mostInstances, none);
}

bool same(const Plan& one, const Plan& other) {
    const auto kRoom = [](const Plan& plan) {
        std::vector<std::uint32_t> made{plan.instances};
        for (const Range& range : plan.ranges) {
            made.insert(made.end(), {range.first, range.room});
        }
        for (const Batch& batch : plan.batches) {
            made.insert(made.end(), {batch.ground, batch.blocks, batch.growing.what[3]});
        }
        return made;
    };
    return one.words == other.words && one.leftOut == other.leftOut && kRoom(one) == kRoom(other);
}

} // namespace

RAWFRAME_TEST(APlanIsTheSameWithWhatThoseBeforeItFound) {
    const cover::Cover kCover = cover_fixture::field();
    terrain::Terrain hills = cover_fixture::hills(0, 65, 2, true);
    const terrain::Terrain kEast = cover_fixture::hills(128, 65, 2, false);
    std::array<GroundAt, 2> grounds = {GroundAt{.position = {-64, 0, 0}, .terrain = &hills},
                                       GroundAt{.position = {64, 0, 0}, .terrain = &kEast}};
    const std::array<Shown, 1> kShown = {Shown{.cover = &kCover, .lines = {}}};
    BlockGrounds kept;
    const auto kHolds = [&](double x) {
        const View kView{.eye = {x, 6, 64}};
        kept.keep(grounds);
        const Plan kPlan = cover_gpu::planned(kShown, grounds, kView, {}, 1U << 20U, kept);
        RAWFRAME_EXPECT(!kPlan.batches.empty() && same(kPlan, planned(kShown, grounds, kView, {}, 1U << 20U)));
    };
    // Over the seam and past where the blocks behind give up their places.
    for (double x = -60; x < 190; x += 9) {
        kHolds(x);
    }
    kHolds(-60);
    // One that lies elsewhere, and then one that changed after it was let go.
    grounds[0].position = {-60, 2, 0};
    kHolds(-60);
    kept.keep(std::span{grounds}.last(1));
    std::ranges::fill(hills.heights, 9000);
    kHolds(-60);
}

RAWFRAME_TEST(EveryClumpIsInABlockListedAndHasRoom) {
    const cover::Cover kCover = cover_fixture::field();
    const terrain::Terrain kWest = cover_fixture::hills(0, 33, 2, true);
    const terrain::Terrain kEast = cover_fixture::hills(64, 33, 2, false);
    const std::array<GroundAt, 2> kGrounds = {GroundAt{.position = {9000, 1, 40}, .terrain = &kWest},
                                              GroundAt{.position = {9064, 1, 40}, .terrain = &kEast}};
    const std::vector<cover::Cleared> kLines = {{.points = {{9000, 60}, {9050, 66}, {9128, 60}}, .meters = 3.55}};
    const View kView{.eye = {9055, 6, 70}};
    const std::array<Shown, 1> kShown = {Shown{.cover = &kCover, .lines = kLines}};
    const Plan kPlan = planned(kShown, kGrounds, kView, {}, 1U << 20U);
    RAWFRAME_EXPECT(kPlan.ranges.size() == 5 && kPlan.leftOut == 0);
    const cover_fixture::TerrainGround kGround{kGrounds, cover::layersOf(kCover)};
    for (std::uint32_t ring = 0; ring < 2; ++ring) {
        const auto kBlocks = blocksOf(kPlan, ring);
        std::map<std::uint32_t, std::uint32_t> count;
        for (const cover::Clump& clump : cover::clumpsAround(kCover, ring, kView.eye, kGround, kLines)) {
            const double kCell = kCover.rings[ring].cell;
            const std::pair kBlock = {cover::cornerOf(static_cast<std::int32_t>(std::floor(clump.x / kCell))),
                                      cover::cornerOf(static_cast<std::int32_t>(std::floor(clump.z / kCell)))};
            RAWFRAME_EXPECT(std::ranges::contains(kBlocks, kBlock));
            ++count[clump.kind];
        }
        RAWFRAME_EXPECT(count.size() == 2);
        // The ranges: two of the wheat's near, the grass's, and then far the
        // wheat's and the moss's.
        const std::array<std::pair<std::uint32_t, std::uint32_t>, 5> kOf = {{{0, 0}, {0, 0}, {0, 1}, {1, 0}, {1, 2}}};
        for (std::size_t range = 0; range < kOf.size(); ++range) {
            RAWFRAME_EXPECT(kOf[range].first != ring || kPlan.ranges[range].room >= count[kOf[range].second]);
        }
    }
    // Nothing past the reach: the nearest cell of each is within it.
    for (const auto& [kColumn, kRow] : blocksOf(kPlan, 0)) {
        const auto kOff = [](double first, double eye) {
            return std::max({(first * 0.32) - eye, eye - ((first + 32) * 0.32), 0.0});
        };
        RAWFRAME_EXPECT(std::hypot(kOff(kColumn, 9055), kOff(kRow, 70)) <= 17.5);
    }
}

RAWFRAME_TEST(WhatIsOutOfViewIsNotListed) {
    const cover::Cover kCover = cover_fixture::field();
    const terrain::Terrain kHills = cover_fixture::hills(0, 65, 2, false);
    const std::array<GroundAt, 1> kGrounds = {GroundAt{.terrain = &kHills}};
    const std::array<Shown, 1> kShown = {Shown{.cover = &kCover, .lines = {}}};
    View view{.eye = {64, 6, 64}};
    const std::size_t kAll = blocksOf(planned(kShown, kGrounds, view, {}, 1U << 20U), 1).size();
    // Only what is east of the eye.
    view.planes[0] = {1, 0, 0, 0};
    view.planeCount = 1;
    const auto kEast = blocksOf(planned(kShown, kGrounds, view, {}, 1U << 20U), 1);
    RAWFRAME_EXPECT(!kEast.empty() && kEast.size() < kAll);
    // A block is there as long as a clump of it may reach into view: as far
    // outside as the tallest is high, and a cell.
    for (const auto& [kColumn, kRow] : kEast) {
        RAWFRAME_EXPECT((kColumn + 32) * 0.64 >= 64 - 0.92 - 0.64);
    }
    // One whose side is a meter outside is, and one two meters outside not.
    const auto kReaching = [&](float outside) {
        view.planes[0] = {1, 0, 0, static_cast<float>(64 - (96 * 0.64)) - outside};
        return std::ranges::any_of(blocksOf(planned(kShown, kGrounds, view, {}, 1U << 20U), 1), [](const auto& block) {
            return block.first == 64;
        });
    };
    RAWFRAME_EXPECT(kReaching(1) && !kReaching(2));
    // Above everything it grows, nothing.
    view.planes[0] = {0, 1, 0, -20};
    RAWFRAME_EXPECT(planned(kShown, kGrounds, view, {}, 1U << 20U).batches.empty());
}

RAWFRAME_TEST(PastTheRoomAFrameHasTheFurthestGoWithout) {
    const cover::Cover kCover = cover_fixture::field();
    const terrain::Terrain kHills = cover_fixture::hills(0, 65, 2, false);
    const std::array<GroundAt, 1> kGrounds = {GroundAt{.terrain = &kHills}};
    const std::array<Shown, 1> kShown = {Shown{.cover = &kCover, .lines = {}}};
    const View kView{.eye = {64, 6, 64}};
    const Plan kWhole = planned(kShown, kGrounds, kView, {}, 1U << 20U);
    const Plan kTight = planned(
        kShown,
        kGrounds,
        kView,
        [](std::uint64_t material) {
            return material == 0xA1 ? 3U : 4U;
        },
        kWhole.instances / 2);
    RAWFRAME_EXPECT(kWhole.leftOut == 0 && kTight.instances <= kWhole.instances / 2 &&
                    kTight.instances > kWhole.instances / 3 && kTight.leftOut == kWhole.instances - kTight.instances);
    // Of every ring, each block kept is nearer than any left out.
    const auto kAway = [&](std::uint32_t ring, const std::pair<std::int32_t, std::int32_t>& block) {
        const double kCell = kCover.rings[ring].cell;
        const auto kOff = [kCell](double first, double eye) {
            return std::max({(first * kCell) - eye, eye - ((first + 32) * kCell), 0.0});
        };
        return std::hypot(kOff(block.first, kView.eye[0]), kOff(block.second, kView.eye[2]));
    };
    double furthest = 0;
    double nearest = 1e9;
    for (std::uint32_t ring = 0; ring < 2; ++ring) {
        const auto kKept = blocksOf(kTight, ring);
        for (const auto& block : blocksOf(kWhole, ring)) {
            if (std::ranges::contains(kKept, block)) {
                furthest = std::max(furthest, kAway(ring, block));
            } else {
                nearest = std::min(nearest, kAway(ring, block));
            }
        }
    }
    // The ground's height counts too, a little.
    RAWFRAME_EXPECT(furthest > 0 && nearest < 1e9 && furthest < nearest + 3);
    // Room for none, and none is asked for.
    const Plan kNothing = planned(kShown, kGrounds, kView, {}, 10);
    RAWFRAME_EXPECT(kNothing.batches.empty() && kNothing.instances == 0 && kNothing.leftOut == kWhole.instances);
    // Nor is more written than there may be words, whatever they keep clear
    // of: here, each block of ten thousand lines past every one of them.
    const std::vector<cover::Cleared> kLines(10000, {.points = {{-500, 64}, {-400, 64}}, .meters = 600});
    const Plan kWordy = planned(std::array{Shown{.cover = &kCover, .lines = kLines}}, kGrounds, kView, {}, 1U << 20U);
    RAWFRAME_EXPECT(kWordy.leftOut > 0 && kWordy.instances > 0 && kWordy.words.size() < kMostBlockWords + 1000);
    // Each range has its material's place among the frame's.
    RAWFRAME_EXPECT(std::bit_cast<float>(kTight.words[3]) == 3 && std::bit_cast<float>(kTight.words[7]) == 4);
    // Fewer clumps asked for take less room.
    const std::array<Shown, 1> kHalf = {Shown{.cover = &kCover, .lines = {}, .density = 0.5F}};
    RAWFRAME_EXPECT(planned(kHalf, kGrounds, kView, {}, 1U << 20U).instances < kWhole.instances * 7 / 10);
}

RAWFRAME_TEST(WhatIsNoNumberGrowsNothing) {
    constexpr double kNone = std::numeric_limits<double>::quiet_NaN();
    constexpr double kEndless = std::numeric_limits<double>::infinity();
    const cover::Cover kCover = cover_fixture::field();
    const terrain::Terrain kHills = cover_fixture::hills(0, 65, 2, false);
    for (const double kBad : {kNone, kEndless, -kEndless}) {
        const auto kGrown = [&](const std::array<double, 3>& eye, const std::array<double, 3>& ground, float density) {
            const std::array<GroundAt, 1> kGrounds = {GroundAt{.position = ground, .terrain = &kHills}};
            const std::array<Shown, 1> kShown = {Shown{.cover = &kCover, .lines = {}, .density = density}};
            const Plan kPlan = planned(kShown, kGrounds, {.eye = eye}, {}, 1U << 20U);
            return !kPlan.batches.empty() || kPlan.instances > 0;
        };
        RAWFRAME_EXPECT(kGrown({64, 6, 64}, {}, 1));
        RAWFRAME_EXPECT(!kGrown({kBad, 6, 64}, {}, 1) && !kGrown({64, kBad, 64}, {}, 1) &&
                        !kGrown({64, 6, kBad}, {}, 1));
        RAWFRAME_EXPECT(!kGrown({64, 6, 64}, {0, kBad, 0}, 1) && !kGrown({64, 6, 64}, {kBad, 0, 0}, 1));
        RAWFRAME_EXPECT(!kGrown({64, 6, 64}, {}, static_cast<float>(kBad)));
    }
}
