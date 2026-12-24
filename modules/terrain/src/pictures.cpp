#include "rawframe/terrain/pictures.h"

#include <algorithm>
#include <array>
#include <bit>
#include <utility>

namespace rawframe::terrain {

namespace {

/// Whether any of the cells round a sample is ground.
bool grounded(const Terrain& terrain, std::uint32_t column, std::uint32_t row) noexcept {
    for (std::uint32_t z = row == 0 ? 0 : row - 1; z <= row && z + 1 < terrain.rows; ++z) {
        for (std::uint32_t x = column == 0 ? 0 : column - 1; x <= column && x + 1 < terrain.columns; ++x) {
            if (!holeAt(terrain, x, z)) {
                return true;
            }
        }
    }
    return false;
}

/// The level after `from`: each side halved, rounding down and never below
/// one, each texel the mean of those it covers, rounded to nearest.
texture::Level halved(const texture::Level& from) {
    texture::Level made{.width = std::max(from.width / 2, 1U), .height = std::max(from.height / 2, 1U), .bytes = {}};
    made.bytes.reserve(std::size_t{made.width} * made.height * kLayersAPicture);
    for (std::uint32_t row = 0; row < made.height; ++row) {
        // An odd side's last texel covers three.
        const std::uint32_t kTop = row * from.height / made.height;
        const std::uint32_t kBottom = (row + 1) * from.height / made.height;
        for (std::uint32_t column = 0; column < made.width; ++column) {
            const std::uint32_t kLeft = column * from.width / made.width;
            const std::uint32_t kRight = (column + 1) * from.width / made.width;
            const std::uint32_t kCount = (kBottom - kTop) * (kRight - kLeft);
            for (std::size_t channel = 0; channel < kLayersAPicture; ++channel) {
                std::uint32_t sum = 0;
                for (std::uint32_t z = kTop; z < kBottom; ++z) {
                    for (std::uint32_t x = kLeft; x < kRight; ++x) {
                        sum += std::to_integer<std::uint32_t>(
                            from.bytes[(((std::size_t{z} * from.width) + x) * kLayersAPicture) + channel]);
                    }
                }
                made.bytes.push_back(static_cast<std::byte>((sum + (kCount / 2)) / kCount));
            }
        }
    }
    return made;
}

} // namespace

Pictures picturesOf(const Ground& ground) {
    const Terrain& kTerrain = ground.terrain;
    Pictures made{.columns = kTerrain.columns,
                  .rows = kTerrain.rows,
                  .cell = static_cast<float>(kTerrain.cell),
                  .height = {.format = texture::Format::R32Float, .levels = {}},
                  .weights = {},
                  .holes = {.format = texture::Format::R8, .levels = {}}};
    texture::Level heights{.width = kTerrain.columns, .height = kTerrain.rows, .bytes = {}};
    heights.bytes.reserve(kTerrain.heights.size() * sizeof(float));
    for (const std::int32_t kEach : kTerrain.heights) {
        const auto kBytes = std::bit_cast<std::array<std::byte, sizeof(float)>>(static_cast<float>(kEach / 1000.0));
        heights.bytes.insert(heights.bytes.end(), kBytes.begin(), kBytes.end());
    }
    made.height.levels.push_back(std::move(heights));
    if (!kTerrain.holes.empty()) {
        texture::Level level{.width = kTerrain.columns, .height = kTerrain.rows, .bytes = {}};
        level.bytes.reserve(kTerrain.heights.size());
        for (std::uint32_t row = 0; row < kTerrain.rows; ++row) {
            for (std::uint32_t column = 0; column < kTerrain.columns; ++column) {
                const bool kHole =
                    row + 1 < kTerrain.rows && column + 1 < kTerrain.columns && holeAt(kTerrain, column, row);
                level.bytes.push_back(kHole ? std::byte{255} : std::byte{0});
            }
        }
        made.holes.levels.push_back(std::move(level));
    }
    const std::size_t kLayers = kTerrain.layers.size();
    for (std::size_t first = 0; first < kLayers; first += kLayersAPicture) {
        texture::Level level{.width = kTerrain.columns, .height = kTerrain.rows, .bytes = {}};
        level.bytes.reserve(kTerrain.heights.size() * kLayersAPicture);
        for (std::uint32_t row = 0; row < kTerrain.rows; ++row) {
            for (std::uint32_t column = 0; column < kTerrain.columns; ++column) {
                const std::size_t kSample = (std::size_t{row} * kTerrain.columns) + column;
                const bool kGrounded = grounded(kTerrain, column, row);
                for (std::size_t layer = first; layer < first + kLayersAPicture; ++layer) {
                    level.bytes.push_back(kGrounded && layer < kLayers
                                              ? std::byte{kTerrain.weights[(kSample * kLayers) + layer]}
                                              : std::byte{0});
                }
            }
        }
        texture::Texture picture{.format = texture::Format::Rgba8, .levels = {}};
        picture.levels.push_back(std::move(level));
        while (picture.levels.back().width > 1 || picture.levels.back().height > 1) {
            picture.levels.push_back(halved(picture.levels.back()));
        }
        made.weights.push_back(std::move(picture));
    }
    return made;
}

} // namespace rawframe::terrain
