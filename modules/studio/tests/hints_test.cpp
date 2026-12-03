// A field's typed control: a labelled number shown by its label and
// typed back as its number, a color as #RRGGBBAA, a range said and a value
// past it told, and the values a field is chosen from.

#include "../src/hints.h"
#include "rawframe/test/test.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>

using namespace rawframe::studio;

namespace {

Catalog::Field motion() {
    return Catalog::Field{
        .name = "motion", .kind = "unsigned", .labels = {{0, "static"}, {1, "kinematic"}, {2, "dynamic"}}};
}

} // namespace

RAWFRAME_TEST(ALabelledNumberIsShownAndTypedByItsLabel) {
    RAWFRAME_EXPECT(shownAs(motion(), "2") == "dynamic");
    RAWFRAME_EXPECT(shownAs(motion(), "7") == "7");
    RAWFRAME_EXPECT(typedAs(motion(), "kinematic") == "1");
    RAWFRAME_EXPECT(typedAs(motion(), "2") == "2");
    RAWFRAME_EXPECT((choicesOf(motion()) == std::vector<std::string>{"static", "kinematic", "dynamic"}));
    RAWFRAME_EXPECT((choicesOf(Catalog::Field{.kind = "truth"}) == std::vector<std::string>{"true", "false"}));
    RAWFRAME_EXPECT(choicesOf(Catalog::Field{.kind = "real"}).empty());
}

RAWFRAME_TEST(AColorIsShownAndTypedAsItsHexDigits) {
    const Catalog::Field kColor{.name = "color", .kind = "unsigned", .color = true};
    RAWFRAME_EXPECT(shownAs(kColor, "4294967295") == "#FFFFFFFF");
    RAWFRAME_EXPECT(typedAs(kColor, "#ff0000") == "4278190335");
    RAWFRAME_EXPECT(typedAs(kColor, "#11223344") == std::to_string(0x11223344U));
    RAWFRAME_EXPECT(!colorOf("#ff00").has_value() && !colorOf("ff0000").has_value() && !colorOf("#gg0000").has_value());
}

RAWFRAME_TEST(ARangeIsSaidAndAValuePastItTold) {
    const Catalog::Field kSide{.name = "side", .kind = "real", .least = 4.0, .most = 100.0, .unit = "m"};
    RAWFRAME_EXPECT(hintText(kSide) == "m, 4 to 100");
    RAWFRAME_EXPECT(hintText(Catalog::Field{.least = 0.0}) == "from 0");
    RAWFRAME_EXPECT(hintText(Catalog::Field{}).empty());
    RAWFRAME_EXPECT(pastRange(kSide, "101") && pastRange(kSide, "3.5") && !pastRange(kSide, "20"));
    RAWFRAME_EXPECT(!pastRange(kSide, "wide"));
}

RAWFRAME_TEST(AnAssetFieldIsChosenFromItsKindsAssets) {
    const Catalog::Field kTexture{.name = "texture", .kind = "unsigned", .asset = "texture"};
    const std::vector<Asset> kAssets{{.kind = "texture", .id = 7, .name = "brick.png"},
                                     {.kind = "sound", .id = 8, .name = "jump.sound"},
                                     {.kind = "texture", .id = 9, .name = "hud.png"}};
    RAWFRAME_EXPECT((assetChoices(kTexture, kAssets) == std::vector<std::string>{"none", "brick.png", "hud.png"}));
    RAWFRAME_EXPECT(assetChoices(Catalog::Field{.kind = "unsigned"}, kAssets).empty());
    RAWFRAME_EXPECT(typedAs(kTexture, "none") == "0");
    RAWFRAME_EXPECT(typedAs(kTexture, "brick.png") == "brick.png");
}

// A turn shown in degrees and typed back sets the same quaternion:
// each axis alone, and all three together, read back as typed.
RAWFRAME_TEST(ATurnInDegreesReadsBackAsTyped) {
    for (const std::array<double, 3> kTyped : {std::array<double, 3>{0, 90, 0},
                                               std::array<double, 3>{30, 0, 0},
                                               std::array<double, 3>{0, 0, -45},
                                               std::array<double, 3>{20, -70, 15}}) {
        const std::array<double, 3> kRead = degreesOf(quaternionOf(kTyped));
        for (std::size_t axis = 0; axis < 3; ++axis) {
            RAWFRAME_EXPECT(std::abs(kRead[axis] - kTyped[axis]) < 0.01);
        }
    }
    // A quarter turn about Y is the quaternion every engine writes for it.
    const std::array<double, 4> kQuarter = quaternionOf({0, 90, 0});
    RAWFRAME_EXPECT(std::abs(kQuarter[1] - std::sqrt(0.5)) < 1e-9 && std::abs(kQuarter[3] - std::sqrt(0.5)) < 1e-9);
    RAWFRAME_EXPECT((degreesOf({0, 0, 0, 1}) == std::array<double, 3>{0, 0, 0}));
}

// A turn typed is written as the same bits on every platform: the engine's
// own sine and cosine, never the C library's, so a scene an agent writes on
// Linux and one written on Windows match.
RAWFRAME_TEST(ATurnTypedIsWrittenAsTheSameBitsEverywhere) {
    const std::array<double, 4> kWritten = quaternionOf({20, -70, 15});
    constexpr std::array<std::uint64_t, 4> kBits = {
        0x3fb13a70da474833ULL, 0xbfe283dd1cf3688eULL, 0x3fca1e24269638e7ULL, 0x3fe92d8258250752ULL};
    for (std::size_t part = 0; part < 4; ++part) {
        RAWFRAME_EXPECT(std::bit_cast<std::uint64_t>(kWritten[part]) == kBits[part]);
    }
}
