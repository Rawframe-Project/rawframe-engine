// The stand document: what it says, read and written back, and each way it
// can be wrong refused at its line.

#include "rawframe/stand/errors.h"
#include "rawframe/stand/stand.h"
#include "rawframe/test/test.h"

#include <string>
#include <string_view>

using namespace rawframe;
using namespace rawframe::stand;

namespace {

constexpr std::string_view kWood = "stand 1\n"
                                   "# a wood by the river\n"
                                   "kind oak 14 6.5\n"
                                   "level 52 6 b0c3f1a2d4e59687 a1e844c906888b94\n"
                                   "level 174 16 77aa1c02be4d9f35 a1e844c906888b94\n"
                                   "shadow 200 77aa1c02be4d9f35 a1e844c906888b94\n"
                                   "outline 660 5b6c7d8e9fa0b1c2 e53c9e8db1a33302\n"
                                   "solid 0.4 9\n"
                                   "kind reed 1.5 0.4\n"
                                   "level 90 30 0c1d2e3f40516273 d42b8d7ca0f22201\n"
                                   "plant oak 12.5 0.25 -340\n"
                                   "plant reed 1 0 2 90 1.2 1.1 e0ffd0\n"
                                   "plant oak 31 0.5 -322.25 270 0.8\n";

bool refusedAt(std::string_view text, std::string_view line, const StandLimits& limits = {}) {
    const auto kRead = parseStand(text, limits);
    return !kRead.has_value() && kRead.error().domain() == kStandDomain &&
           kRead.error().code() == code(StandError::BadSource) &&
           kRead.error().description().starts_with("stand line " + std::string{line} + ":");
}

} // namespace

RAWFRAME_TEST(AStandSaysWhatStandsWhere) {
    const auto kRead = parseStand(kWood);
    RAWFRAME_EXPECT(kRead.has_value());
    if (!kRead.has_value()) {
        return;
    }
    RAWFRAME_EXPECT(kRead->kinds.size() == 2 && kRead->plants.size() == 3);
    const Kind& kOak = kRead->kinds[0];
    RAWFRAME_EXPECT(kOak.name == "oak" && kOak.height == 14 && kOak.reach == 6.5 && kOak.levels.size() == 2 &&
                    kOak.levels[1] == (Level{174, 16, 0x77aa1c02be4d9f35, 0xa1e844c906888b94}) &&
                    kOak.shadows.size() == 2 &&
                    kOak.shadows[0] == (Shadow{200, 0x77aa1c02be4d9f35, 0xa1e844c906888b94, false}) &&
                    kOak.shadows[1] == (Shadow{660, 0x5b6c7d8e9fa0b1c2, 0xe53c9e8db1a33302, true}));
    RAWFRAME_EXPECT(kRead->kinds[1].shadows.empty());
    RAWFRAME_EXPECT(kOak.solid == (Solid{0.4, 9}) && !kRead->kinds[1].solid.has_value());
    // What a line leaves out is as its mesh is.
    RAWFRAME_EXPECT(kRead->plants[0] == (Plant{0, {12.5, 0.25, -340}, 0, 1, 1, 0xFFFFFF}) &&
                    kRead->plants[1] == (Plant{1, {1, 0, 2}, 90, 1.2, 1.1, 0xE0FFD0}) &&
                    kRead->plants[2] == (Plant{0, {31, 0.5, -322.25}, 270, 0.8, 1, 0xFFFFFF}));
    const std::string kWritten = writeStand(*kRead);
    const auto kAgain = parseStand(kWritten);
    RAWFRAME_EXPECT(kAgain.has_value() && *kAgain == *kRead && writeStand(*kAgain) == kWritten);
    RAWFRAME_EXPECT(kWritten.contains("\nplant oak 12.5 0.25 -340\n") &&
                    kWritten.contains("\nplant oak 31 0.5 -322.25 270 0.8\n"));
}

RAWFRAME_TEST(AStandThatIsNotOneIsRefusedAtItsLine) {
    const std::string kHead = "stand 1\nkind oak 14 6\n";
    const std::string kLevel = "level 52 6 b0c3f1a2d4e59687 a1e844c906888b94\n";
    RAWFRAME_EXPECT(refusedAt("", "1") && refusedAt("cover 1\n", "1") && refusedAt("stand 2\n", "1"));
    // A kind of no level, before another, before a plant, and at the end.
    RAWFRAME_EXPECT(refusedAt(kHead + "kind elm 3 1\n", "3") && refusedAt(kHead + "plant oak 0 0 0\n", "3") &&
                    refusedAt(kHead, "3"));
    // The same name twice; no size; one too large.
    RAWFRAME_EXPECT(refusedAt(kHead + kLevel + "kind oak 3 1\n", "4") && refusedAt("stand 1\nkind oak 0 1\n", "2") &&
                    refusedAt("stand 1\nkind oak 14 900\n", "2"));
    // A margin longer than its level, no mesh, one that begins to change
    // before the one before it ends, and one too many.
    RAWFRAME_EXPECT(
        refusedAt(kHead + "level 52 60 b0c3f1a2d4e59687 a1e844c906888b94\n", "3") &&
        refusedAt(kHead + "level 52 6 0000000000000000 a1e844c906888b94\n", "3") &&
        refusedAt(kHead + kLevel + "level 60 10 b0c3f1a2d4e59687 a1e844c906888b94\n", "4") &&
        refusedAt(kHead + kLevel + "level 90 10 b0c3f1a2d4e59687 a1e844c906888b94\n", "4", {.mostLevels = 1}) &&
        refusedAt(kHead + kLevel + "kind elm 3 1\n" + kLevel, "5", {.mostLevelsInAll = 1}) &&
        refusedAt(kHead + "level 0 0 b0c3f1a2d4e59687 a1e844c906888b94\n", "3"));
    // A shadow of no mesh, one that falls nowhere, one no farther than the one
    // before it, and one too many.
    const std::string kCast = " b0c3f1a2d4e59687 a1e844c906888b94\n";
    RAWFRAME_EXPECT(refusedAt(kHead + kLevel + "shadow 90 0000000000000000 a1e844c906888b94\n", "4") &&
                    refusedAt(kHead + kLevel + "shadow 0" + kCast, "4") &&
                    refusedAt(kHead + kLevel + "shadow 90" + kCast + "outline 90" + kCast, "5") &&
                    refusedAt(kHead + kLevel + "shadow 90" + kCast + "shadow 95" + kCast, "5", {.mostShadows = 1}));
    // Solid without a height, of none, too wide, and twice.
    RAWFRAME_EXPECT(refusedAt(kHead + "solid 0.4\n", "3") && refusedAt(kHead + "solid 0.4 0\n", "3") &&
                    refusedAt(kHead + "solid 21 9\n", "3") && refusedAt(kHead + "solid 1 9\nsolid 1 9\n", "4"));
    // A plant of no kind, half a place, one too far, a whole turn, no
    // height, no color, and more than a stand may have.
    const std::string kWhole = kHead + kLevel;
    for (const std::string_view kPlant : {"plant elm 0 0 0\n",
                                          "plant oak 0 0\n",
                                          "plant oak 0 0 nan\n",
                                          "plant oak 0 0 100001\n",
                                          "plant oak 0 0 0 360\n",
                                          "plant oak 0 0 0 0 0\n",
                                          "plant oak 0 0 0 0 1 1 E0FFD0\n",
                                          "plant oak 0 0 0 0 1 1 e0ffd0 1\n"}) {
        RAWFRAME_EXPECT(refusedAt(kWhole + std::string{kPlant}, "4"));
    }
    RAWFRAME_EXPECT(refusedAt(kWhole + "plant oak 0 0 0\nplant oak 1 0 0\n", "5", {.mostPlants = 1}));
    // Nothing of a kind comes after the plants.
    RAWFRAME_EXPECT(refusedAt(kWhole + "plant oak 0 0 0\n" + kLevel, "5") &&
                    refusedAt(kWhole + "plant oak 0 0 0\nkind elm 3 1\n", "5"));
}
