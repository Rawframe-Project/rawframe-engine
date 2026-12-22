#pragma once

// The ground and the cover this module's tests grow: hills of two
// terrains side by side, one with holes, and kinds that use every line a
// cover has; and the same terrains as the plain code asks them.

#include "rawframe/cover/cover.h"
#include "rawframe/cover/placement.h"
#include "rawframe/cover_gpu/plan.h"
#include "rawframe/terrain/terrain.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::cover_fixture {

/// `side` samples a side, `cell` meters apart, of five layers, so the fifth
/// is in a second picture; hills that go on from one to the next at `left`.
inline terrain::Terrain hills(double left, std::uint32_t side, double cell, bool holes) {
    terrain::Terrain made{.columns = side, .rows = side, .cell = cell, .beside = {}, .layers = {}, .heights = {}};
    for (const std::string_view kName : {"rock", "turf", "verge", "stubble", "wheat"}) {
        made.layers.push_back({.name = std::string{kName}, .material = made.layers.size() + 1});
    }
    const std::size_t kSamples = std::size_t{side} * side;
    made.weights.resize(kSamples * made.layers.size());
    for (std::size_t at = 0; at < kSamples; ++at) {
        const double kX = left + (static_cast<double>(at % side) * cell);
        const double kZ = static_cast<double>(at / side) * cell;
        made.heights.push_back(
            static_cast<std::int32_t>(1000 * ((3 * std::sin(kX * 0.11)) + (2 * std::cos(kZ * 0.17)))));
        // Wheat to the south, turf to the north, stubble and rock between.
        const auto kWheat = static_cast<std::uint8_t>(std::clamp((kZ - 20) * 12, 0.0, 200.0));
        const auto kStubble = static_cast<std::uint8_t>(at % 7 == 0 ? 55 : 20);
        made.weights[(at * 5) + 4] = kWheat;
        made.weights[(at * 5) + 3] = kStubble;
        made.weights[(at * 5) + 1] = static_cast<std::uint8_t>(200 - kWheat);
        made.weights[at * 5] = static_cast<std::uint8_t>(55 - kStubble);
    }
    if (holes) {
        made.holes.assign(std::size_t{side - 1} * (side - 1), 0);
        for (std::uint32_t row = 5; row < 9; ++row) {
            for (std::uint32_t column = 3; column < 6; ++column) {
                made.holes[(std::size_t{row} * (side - 1)) + column] = 1;
            }
        }
    }
    return made;
}

inline cover::Cover field() {
    auto made = cover::parseCover("cover 1\nseed 7\nring 0.32 13 17.5\nring 0.64 43 52\nclear line 3.55\n"
                                  "kind wheat\non wheat 1 0.76 0.92\non stubble 0.6 0.14 0.2\nbare 0.3 0.6\n"
                                  "draw 0 0000000000000001 00000000000000a1\n"
                                  "draw 0 0000000000000002 00000000000000a2\n"
                                  "draw 1 0000000000000003 00000000000000a1\n"
                                  "kind grass\non turf 0.7 0.2 0.5\ndrift 9 0.4 0.6\nwide 0.9 1.4\n"
                                  "draw 0 0000000000000004 00000000000000a2\n"
                                  "kind moss\non rock 0.5 0.1 0.2\ndraw 1 0000000000000005 00000000000000a2\n");
    RAWFRAME_EXPECT(made.has_value());
    return made.has_value() ? *std::move(made) : cover::Cover{};
}

/// Terrains as the ground `cover::clumpsAround` asks, answering what the
/// pass reads of them: the plain code the pass is held to.
class TerrainGround final : public cover::Ground {
public:
    /// `layers` are `cover::layersOf` the cover asked with.
    TerrainGround(std::span<const cover_gpu::GroundAt> grounds, std::vector<std::string_view> layers)
        : grounds_(grounds), layers_(std::move(layers)) {
    }

    [[nodiscard]] std::optional<Point> at(double x, double z, std::span<float> shares) const override {
        const std::optional<Spot> kSpot = spotAt(x, z, shares);
        return kSpot.has_value()
                   ? std::optional{Point{.height = static_cast<float>(kSpot->height),
                                         .steepness = static_cast<float>(std::hypot(kSpot->slope[0], kSpot->slope[1]))}}
                   : std::nullopt;
    }

    /// Rise over run along X and Z.
    [[nodiscard]] std::array<double, 2> slopeAt(double x, double z) const {
        std::vector<float> shares(layers_.size());
        const std::optional<Spot> kSpot = spotAt(x, z, shares);
        return kSpot.has_value() ? kSpot->slope : std::array<double, 2>{};
    }

private:
    struct Spot {
        double height = 0;
        std::array<double, 2> slope{};
    };

    [[nodiscard]] std::optional<Spot> spotAt(double x, double z, std::span<float> shares) const {
        for (const cover_gpu::GroundAt& ground : grounds_) {
            const terrain::Terrain& terrain = *ground.terrain;
            const double kX = (x - ground.position[0]) / terrain.cell;
            const double kZ = (z - ground.position[2]) / terrain.cell;
            // From the first sample up to the last, which is the next one's.
            if (!(kX >= 0 && kZ >= 0 && kX < terrain.columns - 1 && kZ < terrain.rows - 1)) {
                continue;
            }
            const auto kColumn = static_cast<std::uint32_t>(kX);
            const auto kRow = static_cast<std::uint32_t>(kZ);
            if (terrain::holeAt(terrain, kColumn, kRow)) {
                return std::nullopt;
            }
            const double kAcross = kX - kColumn;
            const double kDown = kZ - kRow;
            const bool kWay = terrain::splitsAcross(kColumn, kRow);
            const bool kFirst = kWay ? kAcross >= kDown : kAcross + kDown <= 1;
            // How much of each corner is there: the cell's first sample, the one
            // after it, the one below it, and the one across.
            const std::array<double, 4> kCorners =
                kWay ? (kFirst ? std::array{1 - kAcross, kAcross - kDown, 0.0, kDown}
                               : std::array{1 - kDown, 0.0, kDown - kAcross, kAcross})
                     : (kFirst ? std::array{1 - kAcross - kDown, kAcross, kDown, 0.0}
                               : std::array{0.0, 1 - kDown, 1 - kAcross, kAcross + kDown - 1});
            const std::size_t kAt = (std::size_t{kRow} * terrain.columns) + kColumn;
            const std::array<std::size_t, 4> kSamples = {
                kAt, kAt + 1, kAt + terrain.columns, kAt + terrain.columns + 1};
            std::array<double, 4> high{};
            double height = 0;
            for (std::size_t corner = 0; corner < 4; ++corner) {
                high[corner] = terrain.heights[kSamples[corner]] / 1000.0;
                height += high[corner] * kCorners[corner];
            }
            const bool kTop = kFirst;
            const double kSlopeX = (kTop ? high[1] - high[0] : high[3] - high[2]) / terrain.cell;
            const double kSlopeZ = (kWay ? (kTop ? high[3] - high[1] : high[2] - high[0])
                                         : (kTop ? high[2] - high[0] : high[3] - high[1])) /
                                   terrain.cell;
            for (std::size_t layer = 0; layer < layers_.size(); ++layer) {
                shares[layer] = 0;
                const auto kChannel = static_cast<std::size_t>(
                    std::ranges::find(terrain.layers, layers_[layer], &terrain::Layer::name) - terrain.layers.begin());
                if (kChannel == terrain.layers.size() || terrain.weights.empty()) {
                    continue;
                }
                double share = 0;
                for (std::size_t corner = 0; corner < 4; ++corner) {
                    share += terrain.weights[(kSamples[corner] * terrain.layers.size()) + kChannel] / 255.0 *
                             kCorners[corner];
                }
                shares[layer] = static_cast<float>(share);
            }
            return Spot{.height = ground.position[1] + height, .slope = {kSlopeX, kSlopeZ}};
        }
        return std::nullopt;
    }

    std::span<const cover_gpu::GroundAt> grounds_;
    std::vector<std::string_view> layers_;
};

} // namespace rawframe::cover_fixture
