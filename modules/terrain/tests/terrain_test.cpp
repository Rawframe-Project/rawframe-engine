// Terrain documents: heights, layers' weights and holes read and written
// back as read; brushes that raise, smooth, and paint where they
// reach and nowhere else; and what is not a terrain refused by its line.

#include "rawframe/terrain/terrain.h"
#include "rawframe/test/test.h"

#include <cmath>
#include <optional>
#include <string_view>

using namespace rawframe;
using namespace rawframe::terrain;

namespace {

constexpr std::string_view kSlope = "terrain 2\n"
                                    "grid 4 3\n"
                                    "cell 2\n"
                                    "beside east valley.terrain\n"
                                    "layer grass 0000000000000011\n"
                                    "layer rock 0000000000000022\n"
                                    "heights\n"
                                    "0 0 0.5 1\n"
                                    "0 0.25 1 1.5\n"
                                    "0 0.5 1.5 2.125\n"
                                    "weights rock\n"
                                    "00004080\n"
                                    "000080ff\n"
                                    "0000c0ff\n"
                                    "holes\n"
                                    "100\n"
                                    "000\n";

Terrain read(std::string_view text) {
    auto made = parseTerrain(text);
    RAWFRAME_EXPECT(made.has_value());
    return made.has_value() ? *made : Terrain{};
}

Terrain flat(std::uint32_t side) {
    std::string text = "terrain 2\ngrid " + std::to_string(side) + " " + std::to_string(side) +
                       "\ncell 1\nlayer a 00000000000000a1\nlayer b 00000000000000b2\nheights\n";
    for (std::uint32_t row = 0; row < side; ++row) {
        for (std::uint32_t column = 0; column < side; ++column) {
            text += column == 0 ? "0" : " 0";
        }
        text += "\n";
    }
    return read(text);
}

} // namespace

RAWFRAME_TEST(ATerrainIsWrittenAsItReads) {
    const Terrain kSlopeRead = read(kSlope);
    RAWFRAME_EXPECT(kSlopeRead.columns == 4 && kSlopeRead.rows == 3 && kSlopeRead.layers.size() == 2);
    RAWFRAME_EXPECT(kSlopeRead.heights.size() == 12 && kSlopeRead.heights[11] == 2125);
    // The first layer covers what the second leaves of each sample.
    RAWFRAME_EXPECT(kSlopeRead.weights.size() == 24 && kSlopeRead.weights[4] == 0xbf && kSlopeRead.weights[5] == 0x40);
    RAWFRAME_EXPECT(kSlopeRead.holes == (std::vector<std::uint8_t>{1, 0, 0, 0, 0, 0}));
    RAWFRAME_EXPECT(kSlopeRead.beside[1] == "valley.terrain" && kSlopeRead.beside[0].empty());
    RAWFRAME_EXPECT(writeTerrain(kSlopeRead) == kSlope);
    // Unpainted, every sample is its first layer's; with no layers, none's.
    RAWFRAME_EXPECT(flat(2).weights == (std::vector<std::uint8_t>{255, 0, 255, 0, 255, 0, 255, 0}));
    const Terrain kPlain = read("terrain 2\ngrid 2 2\nheights\n0 0\n0 0 # flat\n");
    RAWFRAME_EXPECT(kPlain.weights.empty() && kPlain.holes.empty() && kPlain.cell == 1);
    // A layer nowhere and holes that are none are left out.
    const Terrain kBare = read("terrain 2\ngrid 2 2\nlayer a 00000000000000a1\nlayer b 00000000000000b2\nheights\n"
                               "0 0\n0 0\nweights b\n0000\n0000\nholes\n0\n");
    RAWFRAME_EXPECT(kBare == flat(2) && writeTerrain(kBare) == writeTerrain(flat(2)));
    // A cell of more digits than nine is written as it is, not rounded.
    const Terrain kFine = read("terrain 2\ngrid 2 2\ncell 0.2000000011\nheights\n0 0\n0 0\n");
    RAWFRAME_EXPECT(kFine.cell == 0.2000000011 && read(writeTerrain(kFine)) == kFine);
}

RAWFRAME_TEST(BrushesChangeOnlyWhatTheyReach) {
    Terrain ground = flat(9);
    // A meter up at the middle, falling to nought at two meters out.
    RAWFRAME_EXPECT(raise(ground, Brush{.x = 4, .z = 4, .radius = 2}, 1) > 0);
    RAWFRAME_EXPECT(ground.heights[(4 * 9) + 4] == 1000);
    RAWFRAME_EXPECT(ground.heights[(4 * 9) + 5] > 0 && ground.heights[(4 * 9) + 5] < 1000);
    RAWFRAME_EXPECT(ground.heights[(4 * 9) + 6] == 0 && ground.heights[0] == 0);
    // Smoothing lowers the peak toward its neighbors, and leaves the far
    // corner as it was.
    RAWFRAME_EXPECT(smooth(ground, Brush{.x = 4, .z = 4, .radius = 3}, 1) > 0);
    RAWFRAME_EXPECT(ground.heights[(4 * 9) + 4] < 1000 && ground.heights[(4 * 9) + 4] > 0 && ground.heights[0] == 0);
    // Painting covers a sample wholly at the brush's middle and less
    // toward its edge, the other layer giving way, and paints only a layer
    // the terrain names.
    RAWFRAME_EXPECT(paint(ground, Brush{.x = 1, .z = 1, .radius = 1.5}, 1) == 9);
    const auto kWeight = [&ground](std::size_t column, std::size_t row, std::size_t layer) {
        return ground.weights[(((row * 9) + column) * 2) + layer];
    };
    RAWFRAME_EXPECT(kWeight(1, 1, 1) == 255 && kWeight(1, 1, 0) == 0 && kWeight(3, 1, 1) == 0);
    RAWFRAME_EXPECT(kWeight(2, 1, 1) > kWeight(2, 2, 1) && kWeight(2, 2, 1) > 0);
    RAWFRAME_EXPECT(kWeight(2, 1, 0) + kWeight(2, 1, 1) == 255);
    RAWFRAME_EXPECT(paint(ground, Brush{.x = 1, .z = 1, .radius = 1.5}, 7) == 0);
    // A cell is the layer's that covers most of its four samples: not yet
    // the first cell's, a quarter covered at three of them, then it is.
    RAWFRAME_EXPECT(strongestLayer(ground, 0, 0) == 0);
    RAWFRAME_EXPECT(paint(ground, Brush{.x = 0, .z = 0, .radius = 3}, 1) > 0);
    RAWFRAME_EXPECT(strongestLayer(ground, 0, 0) == 1 && strongestLayer(ground, 4, 4) == 0);
    // And it writes and reads back as it stands.
    RAWFRAME_EXPECT(read(writeTerrain(ground)) == ground);
}

RAWFRAME_TEST(TheGroundIsSampledOnItsMeshesTriangles) {
    // The slope's heights where its samples are, and between them on the
    // mesh's two triangles a cell, not blended across all four.
    Terrain kGround = read(kSlope);
    // Nothing stands over the hole in its first cell.
    RAWFRAME_EXPECT(!heightAt(kGround, 1, 1).has_value() && !layerAt(kGround, 1, 1).has_value());
    kGround.holes.clear();
    const auto kNear = [](std::optional<double> height, double expected) {
        return height.has_value() && std::abs(*height - expected) < 1e-9;
    };
    RAWFRAME_EXPECT(kNear(heightAt(kGround, 0, 0), 0) && kNear(heightAt(kGround, 2, 2), 0.25));
    RAWFRAME_EXPECT(kNear(heightAt(kGround, 6, 4), 2.125) && kNear(heightAt(kGround, 1, 3), 0.125));
    RAWFRAME_EXPECT(kNear(heightAt(kGround, 3.5, 1.5), 0.6875));
    RAWFRAME_EXPECT(!heightAt(kGround, 6.1, 0).has_value() && !heightAt(kGround, -0.1, 0).has_value());
    // The layer strongest at a point, its samples' weights blended there:
    // along the first row the rock passes half on the last sample.
    RAWFRAME_EXPECT(layerAt(kGround, 5.9, 0) == 0 && layerAt(kGround, 6, 0) == 1 && layerAt(kGround, 6, 4) == 1);
    RAWFRAME_EXPECT(layerAt(kGround, 3.9, 2) == 0 && layerAt(kGround, 4, 2) == 1);
    RAWFRAME_EXPECT(!layerAt(kGround, 0, 4.5).has_value());
}

RAWFRAME_TEST(WhatIsNotATerrainIsRefusedByItsLine) {
    for (const std::string_view kText : {
             "grid 2 2\n",
             "terrain 1\n",
             "terrain 2\ngrid 1 2\nheights\n0\n0\n",
             "terrain 2\ngrid 256 2\n",
             "terrain 2\ngrid 2 2\ncell 0\n",
             "terrain 2\ngrid 2 2\nbeside up hill.terrain\n",
             "terrain 2\ngrid 2 2\nbeside west a.terrain\nbeside west b.terrain\n",
             "terrain 2\ngrid 2 2\nheights\n0 0\n",
             "terrain 2\ngrid 2 2\nheights\n0 0\n0 x\n",
             "terrain 2\ngrid 2 2\nheights\n0 0\n0 20000\n",
             "terrain 2\ngrid 2 2\nlayer a 0000000000000001\nlayer a 0000000000000002\n",
             "terrain 2\ngrid 2 2\nlayer a grass.rfmaterial\n",
             "terrain 2\nheights\n",
             "terrain 2\ngrid 2 2\nlayer a 0000000000000001\nlayer b 0000000000000002\nlayer c "
             "0000000000000003\nheights\n0 0\n0 0\nweights a\n0000\n0000\n",
             "terrain 2\ngrid 2 2\nlayer a 0000000000000001\nlayer b 0000000000000002\nlayer c "
             "0000000000000003\nheights\n0 0\n0 0\nweights d\n",
             "terrain 2\ngrid 2 2\nlayer a 0000000000000001\nlayer b 0000000000000002\nlayer c "
             "0000000000000003\nheights\n0 0\n0 0\nweights b\n0000\n",
             "terrain 2\ngrid 2 2\nlayer a 0000000000000001\nlayer b 0000000000000002\nlayer c "
             "0000000000000003\nheights\n0 0\n0 0\nweights b\n00\n0000\n",
             "terrain 2\ngrid 2 2\nlayer a 0000000000000001\nlayer b 0000000000000002\nlayer c "
             "0000000000000003\nheights\n0 0\n0 0\nweights b\n000g\n0000\n",
             "terrain 2\ngrid 2 2\nlayer a 0000000000000001\nlayer b 0000000000000002\nlayer c "
             "0000000000000003\nheights\n0 0\n0 0\nweights c\n0000\n0000\nweights b\n",
             "terrain 2\ngrid 2 2\nlayer a 0000000000000001\nlayer b 0000000000000002\nlayer c "
             "0000000000000003\nheights\n0 0\n0 0\nweights b\n8000\n0000\nweights c\n8000\n",
             "terrain 2\ngrid 2 2\nlayer a 0000000000000001\nlayer b 0000000000000002\nlayer c "
             "0000000000000003\nheights\n0 0\n0 0\nholes\n1\n",
             "terrain 2\ngrid 2 2\nlayer a 0000000000000001\nlayer b 0000000000000002\nlayer c "
             "0000000000000003\nheights\n0 0\n0 0\nholes\n2\n",
             "terrain 2\ngrid 2 2\nlayer a 0000000000000001\nlayer b 0000000000000002\nlayer c "
             "0000000000000003\nheights\n0 0\n0 0\nholes\n0\nweights b\n",
         }) {
        const auto kRead = parseTerrain(kText);
        RAWFRAME_EXPECT(!kRead.has_value());
        RAWFRAME_EXPECT(kRead.has_value() || kRead.error().description().find("terrain line") != std::string::npos);
    }
}
