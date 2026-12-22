// Cover documents: read and written back as read, and what is not a cover
// refused by its line.

#include "rawframe/cover/cover.h"
#include "rawframe/cover/errors.h"
#include "rawframe/test/test.h"

#include <string>
#include <string_view>

using namespace rawframe;
using namespace rawframe::cover;

namespace {

constexpr std::string_view kField = "cover 1\n"
                                    "seed 7\n"
                                    "ring 0.32 13 17.5\n"
                                    "ring 0.64 43 52\n"
                                    "clear line 3.55\n"
                                    "kind wheat\n"
                                    "on wheat 1 0.76 0.92\n"
                                    "on stubble 0.6 0.14 0.2\n"
                                    "bare 0.52 0.8\n"
                                    "draw 0 b0c3f1a2d4e59687 a1e844c906888b94\n"
                                    "draw 0 0000000000000001 a1e844c906888b94\n"
                                    "draw 1 77aa1c02be4d9f35 a1e844c906888b94\n"
                                    "kind poppy\n"
                                    "on verge 0.2 0.4 0.7\n"
                                    "drift 32 0.56 0.74\n"
                                    "wide 0.88 1.16\n"
                                    "draw 0 0c1d2e3f40516273 d42b8d7ca0f22201\n";

constexpr std::string_view kRing = "cover 1\nring 1 4 5\n";
constexpr std::string_view kGrass = "kind grass\non grass 1 0.1 0.2\ndraw 0 0000000000000001 0000000000000002\n";

/// Whether `text` is refused, naming line `line`.
bool refusedAt(const std::string& text, int line) {
    const auto kRead = parseCover(text);
    return !kRead.has_value() && kRead.error().code() == code(CoverError::BadSource) &&
           kRead.error().description().find("cover line " + std::to_string(line) + ":") != std::string::npos;
}

} // namespace

RAWFRAME_TEST(ACoverIsWrittenAsItReads) {
    const auto kRead = parseCover(kField);
    RAWFRAME_EXPECT(kRead.has_value());
    if (!kRead.has_value()) {
        return;
    }
    RAWFRAME_EXPECT(kRead->seed == 7 && kRead->rings.size() == 2 && kRead->rings[1].to == 52);
    RAWFRAME_EXPECT(kRead->clears.size() == 1 && kRead->clears[0].spline == "line");
    RAWFRAME_EXPECT(kRead->kinds.size() == 2 && kRead->kinds[0].draws.size() == 3 && kRead->kinds[0].on.size() == 2);
    RAWFRAME_EXPECT(kRead->kinds[0].bare == (Range{.from = 0.52, .to = 0.8}) && !kRead->kinds[1].bare.has_value());
    RAWFRAME_EXPECT(writeCover(*kRead) == kField);
    // Comments, spaces, and the seed left out: the same cover, in one form.
    const auto kLoose = parseCover("# a lawn\ncover 1\r\n  ring 1.0\t4 5 # near\n\n" + std::string{kGrass});
    RAWFRAME_EXPECT(kLoose.has_value() && writeCover(*kLoose) == "cover 1\nseed 0\nring 1 4 5\n" + std::string{kGrass});
}

RAWFRAME_TEST(WhatIsNotACoverIsRefusedByItsLine) {
    const std::string kStart{kRing};
    const std::string kWhole = kStart + std::string{kGrass};
    RAWFRAME_EXPECT(parseCover(kWhole).has_value());
    RAWFRAME_EXPECT(refusedAt("", 1) && refusedAt("cover 2\n", 1) && refusedAt("scatter 1\n", 1));
    // No kind; a kind with no layer or no mesh, told at the next or the end.
    RAWFRAME_EXPECT(refusedAt(kStart, 3));
    RAWFRAME_EXPECT(refusedAt(kStart + "kind a\ndraw 0 0000000000000001 0000000000000002\nkind b\n", 5));
    RAWFRAME_EXPECT(refusedAt(kStart + "kind a\non grass 1 0.1 1\n", 5));
    // Rings that overlap, end before they begin, or reach too many cells.
    RAWFRAME_EXPECT(refusedAt(kStart + "ring 2 4.5 9\n", 3) && refusedAt("cover 1\nring 1 5 5\n", 2) &&
                    refusedAt("cover 1\nring 0.1 20 26\n", 2) && refusedAt("cover 1\nring 0.01 1 2\n", 2));
    // Numbers that are not finite, out of range, or not numbers.
    for (const std::string_view kBad : {"nan", "inf", "-1", "2", "one", "1x", ""}) {
        RAWFRAME_EXPECT(refusedAt(kStart + "kind a\non grass " + std::string{kBad} + " 0.1 1\n", 4));
    }
    RAWFRAME_EXPECT(refusedAt(kStart + "kind a\non grass 1 1 0.5\n", 4));
    // A clump of no height has no shape to draw.
    RAWFRAME_EXPECT(refusedAt(kStart + "kind a\non grass 1 0 0\n", 4) &&
                    refusedAt(kStart + "kind a\non grass 1 0 1\n", 4) &&
                    refusedAt(kStart + "kind a\non grass 1 0.0009 1\n", 4));
    // A ring the cover does not have, identities not of sixteen digits.
    RAWFRAME_EXPECT(refusedAt(kStart + "kind a\ndraw 1 0000000000000001 0000000000000002\n", 4) &&
                    refusedAt(kStart + "kind a\ndraw 0 1 0000000000000002\n", 4) &&
                    refusedAt(kStart + "kind a\ndraw 0 000000000000000A 0000000000000002\n", 4));
    // Nought, which is no one's identity.
    RAWFRAME_EXPECT(refusedAt(kStart + "kind a\ndraw 0 0000000000000000 0000000000000002\n", 4) &&
                    refusedAt(kStart + "kind a\ndraw 0 0000000000000001 0000000000000000\n", 4));
    // Ranges whose two ends are one in floats, or too near to divide by.
    RAWFRAME_EXPECT(refusedAt(kStart + "kind a\nbare 0 1e-50\n", 4) &&
                    refusedAt(kStart + "kind a\nbare 0 1e-40\n", 4) &&
                    refusedAt(kStart + "kind a\ndrift 8 0.5 0.500000000001\n", 4) &&
                    refusedAt("cover 1\nring 1 5 5.00000000001\n", 2));
    // What is named twice, or comes after the kinds began.
    RAWFRAME_EXPECT(refusedAt(kWhole + "kind grass\n", 6) && refusedAt(kWhole + "on grass 1 0.1 1\n", 6) &&
                    refusedAt(kWhole + "ring 1 6 7\n", 6) && refusedAt(kWhole + "seed 1\n", 6) &&
                    refusedAt("cover 1\nseed 1\nseed 2\n", 3) && refusedAt(kWhole + "bare 0 1\nbare 0 1\n", 7));
    // One past each count.
    RAWFRAME_EXPECT(refusedAt("cover 1\nring 1 1 2\nring 1 2 3\nring 1 3 4\nring 1 4 5\nring 1 5 6\n", 6));
    std::string many = kStart;
    for (int each = 0; each < 5; ++each) {
        many += each == 0 ? "kind a\n" : "";
        many += "draw 0 0000000000000001 0000000000000002\n";
    }
    RAWFRAME_EXPECT(refusedAt(many, 8));
    // One layer more than all kinds may grow on together.
    many = kStart;
    for (int each = 0; each < 65; ++each) {
        many += each % 16 == 0
                    ? (each == 0 ? "" : std::string{kGrass}.substr(30)) + "kind k" + std::to_string(each) + "\n"
                    : "";
        many += "on l" + std::to_string(each) + " 1 1 1\n";
    }
    RAWFRAME_EXPECT(refusedAt(many, 76));
    // What changes nothing.
    RAWFRAME_EXPECT(refusedAt(kStart + "clear line 0\n", 3) && refusedAt(kStart + "kind a\non grass 0 1 1\n", 4) &&
                    refusedAt(kStart + "ring 2 8 9\n" + std::string{kGrass}, 7));
    RAWFRAME_EXPECT(refusedAt(kStart + "kind " + std::string(65, 'a') + "\n", 3));
}
