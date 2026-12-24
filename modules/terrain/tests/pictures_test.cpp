// A ground as pictures: a texel a sample, the layers four a picture with
// their smaller levels, and nothing of any layer over a hole.

#include "rawframe/terrain/pictures.h"
#include "rawframe/test/test.h"

#include <cstddef>
#include <cstring>
#include <numeric>

using namespace rawframe;
using namespace rawframe::terrain;

RAWFRAME_TEST(AGroundsPicturesHoldItsSamples) {
    // Five samples by three, five layers: the first everywhere but the last
    // column, which is the fifth's.
    Ground ground;
    ground.terrain.columns = 5;
    ground.terrain.rows = 3;
    ground.terrain.cell = 2;
    ground.terrain.heights.resize(15);
    std::iota(ground.terrain.heights.begin(), ground.terrain.heights.end(), -7);
    for (const char* const kName : {"a", "b", "c", "d", "e"}) {
        ground.terrain.layers.push_back({.name = kName});
    }
    for (std::size_t sample = 0; sample < 15; ++sample) {
        const bool kLast = sample % 5 == 4;
        ground.terrain.weights.insert(
            ground.terrain.weights.end(),
            {static_cast<std::uint8_t>(kLast ? 0 : 255), 0, 0, 0, static_cast<std::uint8_t>(kLast ? 255 : 0)});
    }
    const Pictures kWhole = picturesOf(ground);
    RAWFRAME_EXPECT(kWhole.columns == 5 && kWhole.rows == 3 && kWhole.cell == 2);
    RAWFRAME_EXPECT(texture::validate(kWhole.height).has_value() && kWhole.height.levels.size() == 1 &&
                    kWhole.height.format == texture::Format::R32Float);
    float first = 0;
    float last = 0;
    std::memcpy(&first, kWhole.height.levels[0].bytes.data(), sizeof first);
    std::memcpy(&last, kWhole.height.levels[0].bytes.data() + (14 * sizeof last), sizeof last);
    RAWFRAME_EXPECT(first == -0.007F && last == 0.007F);
    // Made as a game loads, never cooked.
    RAWFRAME_EXPECT(!texture::encode(kWhole.height).has_value());
    RAWFRAME_EXPECT(kWhole.weights.size() == 2);
    if (kWhole.weights.size() != 2) {
        return;
    }
    const auto kAt = [](const texture::Texture& picture, std::size_t level, std::size_t texel, std::size_t channel) {
        return std::to_integer<int>(picture.levels[level].bytes[(texel * 4) + channel]);
    };
    for (const texture::Texture& kPicture : kWhole.weights) {
        // Five by three, two by one, one.
        RAWFRAME_EXPECT(texture::validate(kPicture).has_value() && kPicture.levels.size() == 3);
    }
    RAWFRAME_EXPECT(kAt(kWhole.weights[0], 0, 0, 0) == 255 && kAt(kWhole.weights[0], 0, 4, 0) == 0);
    RAWFRAME_EXPECT(kAt(kWhole.weights[1], 0, 0, 0) == 0 && kAt(kWhole.weights[1], 0, 4, 0) == 255);
    // The second texel of the smaller level is the mean of the last three
    // columns, a third of them the fifth layer's.
    RAWFRAME_EXPECT(kAt(kWhole.weights[0], 1, 0, 0) == 255 && kAt(kWhole.weights[0], 1, 1, 0) == 170);
    RAWFRAME_EXPECT(kAt(kWhole.weights[1], 1, 1, 0) == 85 && kAt(kWhole.weights[1], 1, 1, 1) == 0);
    // The first two columns of cells open: the samples between them have no
    // ground beside them, the third column's still have.
    ground.terrain.holes = {1, 1, 0, 0, 1, 1, 0, 0};
    const Pictures kOpen = picturesOf(ground);
    RAWFRAME_EXPECT(kAt(kOpen.weights[0], 0, 0, 0) == 0 && kAt(kOpen.weights[0], 0, 1, 0) == 0 &&
                    kAt(kOpen.weights[0], 0, 2, 0) == 255);
    // And which cells they are, a texel each, the last column and row none.
    RAWFRAME_EXPECT(kWhole.holes.levels.empty() && texture::validate(kOpen.holes).has_value());
    std::vector<int> holes;
    for (const std::byte kByte : kOpen.holes.levels.front().bytes) {
        holes.push_back(std::to_integer<int>(kByte));
    }
    const std::vector<int> kOpened = {255, 255, 0, 0, 0, 255, 255, 0, 0, 0, 0, 0, 0, 0, 0};
    RAWFRAME_EXPECT(holes == kOpened);
    // No layers, no weights.
    ground.terrain.layers.clear();
    ground.terrain.weights.clear();
    RAWFRAME_EXPECT(picturesOf(ground).weights.empty());
}
