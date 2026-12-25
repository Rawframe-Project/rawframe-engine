// A stand packed for the device: every plant found again near enough, in
// chunks that bound it; its bytes read back, and others refused; and what a
// plant is drawn as, at each distance.

#include "rawframe/base/sha256.h"
#include "rawframe/stand/errors.h"
#include "rawframe/stand/packed.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>

using namespace rawframe;
using namespace rawframe::stand;

namespace {

/// Two kinds, `count` plants over a kilometer and a half.
Stand wood(std::uint32_t count) {
    Stand made;
    made.kinds.push_back({.name = "oak",
                          .height = 14,
                          .reach = 6.5,
                          .levels = {{52, 6, 1, 2}, {174, 16, 3, 2}},
                          .shadows = {{200, 3, 2, false}, {660, 7, 8, true}},
                          .solid = Solid{0.4, 9}});
    made.kinds.push_back(
        {.name = "reed", .height = 1.5, .reach = 0.4, .levels = {{90, 90, 5, 6}}, .shadows = {}, .solid = {}});
    std::uint32_t state = 7;
    const auto kDrawn = [&state] {
        state = (state * 1664525U) + 1013904223U;
        return static_cast<double>(state >> 8U) / 16777216.0;
    };
    for (std::uint32_t each = 0; each < count; ++each) {
        const double kX = (kDrawn() * 1500) - 700;
        const double kZ = 8000 + (kDrawn() * 1500);
        made.plants.push_back({.kind = each % 5 == 0 ? 1U : 0U,
                               .at = {kX, 20 * std::sin(kX / 90), kZ},
                               .turn = kDrawn() * 359,
                               .high = 0.4 + kDrawn(),
                               .wide = 0.4 + kDrawn(),
                               .color = each & 0xFFFFFFU});
    }
    return made;
}

bool refused(std::span<const std::byte> bytes, const StandLimits& limits = {}) {
    const auto kRead = packedFrom(bytes, limits);
    return !kRead.has_value() && kRead.error().domain() == kStandDomain &&
           kRead.error().code() == code(StandError::BadPacked);
}

} // namespace

RAWFRAME_TEST(EveryPlantIsFoundInItsChunk) {
    const Stand kStand = wood(1000);
    const Packed kPacked = packed(kStand);
    RAWFRAME_EXPECT(kPacked.plants.size() == 1000 && kPacked.chunks.size() == 16 && packed(kStand) == kPacked);
    std::vector<int> found(1000);
    double farthest = 0;
    double widest = 0;
    for (std::size_t each = 0; each < kPacked.plants.size(); ++each) {
        const Chunk& kChunk = kPacked.chunks[each / kChunkPlants];
        const Standing kStanding = standingOf(kChunk, kPacked.plants[each]);
        // The color says which it was.
        const Plant& kPlant = kStand.plants.at(kStanding.color);
        ++found[kStanding.color];
        for (std::size_t axis = 0; axis < 3; ++axis) {
            farthest = std::max(farthest, std::abs(static_cast<double>(kStanding.at.at(axis)) - kPlant.at.at(axis)));
            RAWFRAME_EXPECT(kStanding.at.at(axis) >= kChunk.least.at(axis) &&
                            kStanding.at.at(axis) <= kChunk.most.at(axis));
        }
        RAWFRAME_EXPECT(kStanding.kind == kPlant.kind &&
                        std::abs(static_cast<double>(kStanding.high) - kPlant.high) < 0.0003 &&
                        std::abs(static_cast<double>(kStanding.wide) - kPlant.wide) < 0.0003 &&
                        std::abs((static_cast<double>(kStanding.turn) * 57.29577951308232) - kPlant.turn) < 0.01);
        // Its crown too is within what the chunk fills.
        const PackedKind& kKind = kPacked.kinds[kStanding.kind];
        RAWFRAME_EXPECT(kStanding.at[1] + (kKind.height * kStanding.high) <= kChunk.most[1] + 0.001F &&
                        kStanding.at[0] - (kKind.reach * kStanding.wide) >= kChunk.least[0] - 0.001F);
        widest = std::max(widest, static_cast<double>(kChunk.most[0] - kChunk.least[0]));
    }
    // To half a centimeter, eight kilometers off; and a chunk is a sixteenth
    // of the ground, hardly wider than a quarter of it and the crowns.
    RAWFRAME_EXPECT(farthest < 0.005 && widest < 450);
    RAWFRAME_EXPECT(std::ranges::all_of(found, [](int times) {
        return times == 1;
    }));
    // The kinds a chunk counts are those it has.
    std::uint32_t counted = 0;
    for (const Chunk& kChunk : kPacked.chunks) {
        for (const auto& [kKind, kCount] : kChunk.kinds) {
            counted += kCount;
        }
    }
    RAWFRAME_EXPECT(counted == 1000);
}

RAWFRAME_TEST(APackedStandIsReadBackFromItsBytes) {
    const Packed kPacked = packed(wood(130));
    std::vector<std::byte> bytes = bytesOf(kPacked);
    // The head; two kinds, of two levels and of one, the first with two
    // shadows; three chunks; and sixteen bytes a plant.
    RAWFRAME_EXPECT(bytes.size() == 16 + (2 * 24) + (3 * 24) + (2 * 24) + (3 * 16) + (130 * 16));
    const auto kRead = packedFrom(bytes);
    RAWFRAME_EXPECT(kRead.has_value() && *kRead == kPacked);
    RAWFRAME_EXPECT(packedFrom(bytesOf(packed(wood(0)))).has_value());
    // Cut short, one byte more, of another generation, past a limit.
    RAWFRAME_EXPECT(refused(std::span{bytes}.first(bytes.size() - 1)) && refused(std::span{bytes}.first(10)));
    RAWFRAME_EXPECT(refused(bytes, {.mostPlants = 129}) && refused(bytes, {.mostKinds = 1}));
    bytes.push_back(std::byte{0});
    RAWFRAME_EXPECT(refused(bytes));
    bytes.pop_back();
    const auto kWith = [&bytes](std::size_t at, std::uint32_t word) {
        std::vector<std::byte> changed = bytes;
        for (std::uint32_t each = 0; each < 4; ++each) {
            changed[at + each] = static_cast<std::byte>(word >> (each * 8U));
        }
        return changed;
    };
    constexpr std::size_t kFirstShadow = 16 + 20 + (2 * 24) + 4;
    constexpr std::size_t kFirstChunk = 16 + (2 * 24) + (3 * 24) + (2 * 24);
    constexpr std::size_t kFirstPlant = kFirstChunk + (3 * 16);
    RAWFRAME_EXPECT(refused(kWith(4, 1)));
    // The second level beginning to change before the first one ends; more
    // levels in all than a stand may have.
    RAWFRAME_EXPECT(refused(kWith(16 + 20 + 24 + 4, 0x42F60000)) && refused(bytes, {.mostLevelsInAll = 2}));
    // Solid without a height, and wider than a stand's kind may be.
    RAWFRAME_EXPECT(refused(kWith(16 + 12, 0)) && refused(kWith(16 + 8, 0x42000000)));
    // A shadow that ends past the next one, and one that is neither an outline
    // nor none; more than a kind may have.
    RAWFRAME_EXPECT(refused(kWith(kFirstShadow, 0x44480000)) && refused(kWith(kFirstShadow + 20, 2)) &&
                    refused(bytes, {.mostShadows = 1}));
    // A height that is not a number, an origin without end, no step, a plant of
    // a third kind, and one of no height.
    RAWFRAME_EXPECT(refused(kWith(16, 0x7FC00000)));
    RAWFRAME_EXPECT(refused(kWith(kFirstChunk, 0x7F800000)) && refused(kWith(kFirstChunk + 12, 0)));
    RAWFRAME_EXPECT(refused(kWith(kFirstPlant + 12, 0x02000000)) && refused(kWith(kFirstPlant + 8, 0x10000000)));
}

RAWFRAME_TEST(ACookedStandsBytesAreTheSameEverywhere) {
    Stand small = wood(0);
    small.plants = {{.kind = 0, .at = {12.5, 0.25, -340}, .turn = 0, .high = 1, .wide = 1, .color = 0xFFFFFF},
                    {.kind = 1, .at = {-3, 0.5, -352}, .turn = 90, .high = 1.25, .wide = 0.5, .color = 0xE0FFD0}};
    base::Sha256 digest;
    digest.update(bytesOf(packed(small)));
    const base::Sha256Digest kDigest = digest.finish();
    std::uint64_t first = 0;
    for (std::size_t each = 0; each < 8; ++each) {
        first = (first << 8U) | std::to_integer<std::uint64_t>(kDigest.at(each));
    }
    // Another number is another generation of the form.
    RAWFRAME_EXPECT(first == 0xdb8a0232d75cdebbULL);
}

RAWFRAME_TEST(APlantGivesItsPixelsToTheNextLevelOverTheMargin) {
    const Packed kPacked = packed(wood(1));
    const auto kAt = [&kPacked](float meters) {
        const auto kShown = shownAt(kPacked.kinds[0], meters);
        return kShown.has_value() ? std::pair{static_cast<int>(kShown->level), kShown->share} : std::pair{-1, 0.0F};
    };
    // Whole before the margin of six meters, half in its middle, and the
    // next one whole past it; past the last level's own margin, nothing.
    RAWFRAME_EXPECT(kAt(45) == (std::pair{0, 1.0F}) && kAt(49) == (std::pair{0, 0.5F}));
    RAWFRAME_EXPECT(kAt(52) == (std::pair{1, 1.0F}) && kAt(170) == (std::pair{1, 0.25F}) && kAt(174).first == -1);
}
