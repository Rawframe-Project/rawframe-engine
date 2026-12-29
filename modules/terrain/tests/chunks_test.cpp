// A ground in chunks: the first level the ground's own triangles, each
// coarser one fewer, within the error it tells; borders that hang a skirt as
// deep as any gap; holes that stay open; and squares the levels do not
// divide, every point of which is held against the ground.

#include "rawframe/terrain/chunks.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::terrain;

namespace {

Ground hills(std::uint32_t columns, std::uint32_t rows) {
    Ground made;
    made.terrain.columns = columns;
    made.terrain.rows = rows;
    for (std::uint32_t row = 0; row < rows; ++row) {
        for (std::uint32_t column = 0; column < columns; ++column) {
            made.terrain.heights.push_back(static_cast<std::int32_t>(
                std::lround((4000 * std::sin(column * 0.11)) + (3000 * std::cos(row * 0.07)) + (column % 3 * 40))));
        }
    }
    return made;
}

/// The indices of a chunk's level, and whether each of its triangles faces
/// up or stands (a skirt's).
struct Triangles {
    std::size_t up = 0;
    std::size_t standing = 0;
    std::size_t down = 0;
};

Triangles trianglesOf(const Chunk& chunk, std::size_t firstPart, std::size_t partCount) {
    Triangles made;
    for (std::size_t part = firstPart; part < firstPart + partCount; ++part) {
        const mesh::ShapePart& kPart = chunk.mesh.parts[part];
        for (std::size_t at = kPart.firstIndex; at < kPart.firstIndex + kPart.indexCount; at += 3) {
            const auto& kA = chunk.mesh.positions[chunk.mesh.indices[at]];
            const auto& kB = chunk.mesh.positions[chunk.mesh.indices[at + 1]];
            const auto& kC = chunk.mesh.positions[chunk.mesh.indices[at + 2]];
            const float kUp = ((kB[2] - kA[2]) * (kC[0] - kA[0])) - ((kB[0] - kA[0]) * (kC[2] - kA[2]));
            ++(kUp > 0 ? made.up : kUp < 0 ? made.down : made.standing);
        }
    }
    return made;
}

Triangles trianglesOf(const Chunk& chunk, const ChunkLevel& level) {
    return trianglesOf(chunk, level.firstPart, level.partCount);
}

/// What a level's triangles are from the ground at most, looked for at many
/// points of each: in height, and the longest side of one that is of another
/// layer than the ground has anywhere under it.
struct Apart {
    double height = 0;
    double paint = 0;
};

Apart apart(const Ground& ground, const Chunk& chunk, const ChunkLevel& level) {
    Apart most;
    for (std::size_t part = level.firstPart; part < level.firstPart + level.groundCount; ++part) {
        const mesh::ShapePart& kPart = chunk.mesh.parts[part];
        for (std::size_t at = kPart.firstIndex; at < kPart.firstIndex + kPart.indexCount; at += 3) {
            const auto& kA = chunk.mesh.positions[chunk.mesh.indices[at]];
            const auto& kB = chunk.mesh.positions[chunk.mesh.indices[at + 1]];
            const auto& kC = chunk.mesh.positions[chunk.mesh.indices[at + 2]];
            const auto kSide = [](float a, float b, float c) {
                return static_cast<double>(std::max({a, b, c}) - std::min({a, b, c}));
            };
            const double kLongest = std::max(kSide(kA[0], kB[0], kC[0]), kSide(kA[2], kB[2], kC[2]));
            // Each cell of the ground's crossed in fours at the least.
            const int kPoints = static_cast<int>(kLongest / ground.terrain.cell) * 4;
            for (int one = 0; one <= kPoints; ++one) {
                for (int other = 0; one + other <= kPoints; ++other) {
                    const double kU = static_cast<double>(one) / kPoints;
                    const double kV = static_cast<double>(other) / kPoints;
                    const auto kOn = [&](std::size_t axis) {
                        return kA[axis] + (kU * (kB[axis] - kA[axis])) + (kV * (kC[axis] - kA[axis]));
                    };
                    const auto kGround = heightAt(ground.terrain, kOn(0), kOn(2));
                    RAWFRAME_EXPECT(kGround.has_value());
                    most.height = std::max(most.height, std::abs(kOn(1) - kGround.value_or(1e9)));
                    // Within a cell, not on the line between two.
                    if (!ground.terrain.layers.empty() && one > 0 && other > 0 && one + other < kPoints) {
                        const auto kColumn = static_cast<std::uint32_t>(kOn(0) / ground.terrain.cell);
                        const auto kRow = static_cast<std::uint32_t>(kOn(2) / ground.terrain.cell);
                        const std::uint8_t kLayer = strongestLayer(ground.terrain, kColumn, kRow);
                        if (ground.terrain.layers[kLayer].material != kPart.material) {
                            most.paint = std::max(most.paint, kLongest);
                        }
                    }
                }
            }
        }
    }
    return most;
}

/// How high a level's edge along `x` is at `z`; none where it has none.
std::optional<double> edgeAt(const Chunk& chunk, const ChunkLevel& level, float x, float z) {
    for (std::size_t part = level.firstPart; part < level.firstPart + level.groundCount; ++part) {
        const mesh::ShapePart& kPart = chunk.mesh.parts[part];
        for (std::size_t at = kPart.firstIndex; at < kPart.firstIndex + kPart.indexCount; ++at) {
            const std::size_t kNext = at % 3 == 2 ? at - 2 : at + 1;
            const auto& kA = chunk.mesh.positions[chunk.mesh.indices[at]];
            const auto& kB = chunk.mesh.positions[chunk.mesh.indices[kNext]];
            if (kA[0] == x && kB[0] == x && std::min(kA[2], kB[2]) <= z && z <= std::max(kA[2], kB[2])) {
                return std::lerp(static_cast<double>(kA[1]), static_cast<double>(kB[1]), (z - kA[2]) / (kB[2] - kA[2]));
            }
        }
    }
    return std::nullopt;
}

/// How deep a level's skirt hangs along `x` over the cell at `z`; nought
/// where none does.
double hungAt(const Chunk& chunk, const ChunkLevel& level, float x, float z) {
    double deep = 0;
    for (std::size_t part = level.firstPart + level.groundCount; part < level.firstPart + level.partCount; ++part) {
        const mesh::ShapePart& kPart = chunk.mesh.parts[part];
        for (std::size_t at = kPart.firstIndex; at < kPart.firstIndex + kPart.indexCount; at += 6) {
            const auto& kA = chunk.mesh.positions[chunk.mesh.indices[at]];
            const auto& kB = chunk.mesh.positions[chunk.mesh.indices[at + 1]];
            const auto& kUnderB = chunk.mesh.positions[chunk.mesh.indices[at + 2]];
            const auto& kUnderA = chunk.mesh.positions[chunk.mesh.indices[at + 5]];
            if (kA[0] == x && kB[0] == x && std::min(kA[2], kB[2]) < z && z < std::max(kA[2], kB[2])) {
                deep = std::min(static_cast<double>(kA[1]) - kUnderA[1], static_cast<double>(kB[1]) - kUnderB[1]);
            }
        }
    }
    return deep;
}

} // namespace

RAWFRAME_TEST(AGroundsChunksCoarsenWithinTheirError) {
    // 150 by 70 cells: three chunks by two, the far ones 22 and 6 cells wide.
    const Ground kGround = hills(151, 71);
    const auto kChunks = chunksOf(kGround);
    RAWFRAME_EXPECT(kChunks.has_value() && kChunks->size() == 6);
    if (!kChunks.has_value() || kChunks->size() != 6) {
        return;
    }
    std::size_t cells = 0;
    for (const Chunk& kChunk : *kChunks) {
        const Triangles kGroundsOwn = trianglesOf(kChunk, kChunk.levels[0]);
        cells += kGroundsOwn.up / 2;
        RAWFRAME_EXPECT(kChunk.levels[0].error == 0);
        std::size_t before = kGroundsOwn.up + 1;
        float error = 0;
        for (const ChunkLevel& kLevel : kChunk.levels) {
            const Triangles kMade = trianglesOf(kChunk, kLevel);
            RAWFRAME_EXPECT(kMade.down == 0 && kMade.up < before && kMade.standing > 0 && kLevel.error >= error);
            before = kMade.up;
            error = kLevel.error;
            RAWFRAME_EXPECT(apart(kGround, kChunk, kLevel).height <= error + 1e-3);
            // The ground's parts, which cast, hold none of the skirt.
            const Triangles kCast = trianglesOf(kChunk, kLevel.firstPart, kLevel.groundCount);
            RAWFRAME_EXPECT(kCast.up == kMade.up && kCast.standing == 0);
        }
        RAWFRAME_EXPECT(error > 0 && error < 3);
    }
    RAWFRAME_EXPECT(cells == std::size_t{150} * 70);
    // A chunk a cell wide, one side of it rising a meter over eight cells and
    // the other falling: a coarse cell meets it at every sample, and is half
    // a meter under it half way, where its diagonal crosses the ground's rows.
    Ground strip = hills(66, 65);
    std::ranges::fill(strip.terrain.heights, 0);
    for (std::uint32_t row = 0; row < 65; ++row) {
        const auto kUp = static_cast<std::int32_t>(std::min(row, 8U) * 125);
        strip.terrain.heights[(std::size_t{row} * 66) + 64] = kUp;
        strip.terrain.heights[(std::size_t{row} * 66) + 65] = 1000 - kUp;
    }
    const auto kStrip = chunksOf(strip);
    RAWFRAME_EXPECT(kStrip.has_value() && kStrip->size() == 2);
    for (const ChunkLevel& kLevel : kStrip->back().levels) {
        RAWFRAME_EXPECT(apart(strip, kStrip->back(), kLevel).height <= kLevel.error + 1e-3);
    }
    // A whole chunk has its four levels, a quarter of the triangles each:
    // 64, 32, 16 and 8 cells a side, two hung on each cell of the border.
    const Chunk& kWhole = kChunks->front();
    RAWFRAME_EXPECT(kWhole.levels.size() == 4);
    for (std::size_t level = 0; level < kWhole.levels.size(); ++level) {
        const std::size_t kSide = std::size_t{64} >> level;
        const Triangles kMade = trianglesOf(kWhole, kWhole.levels[level]);
        RAWFRAME_EXPECT(kMade.up == 2 * kSide * kSide && kMade.standing == 2 * 4 * kSide);
    }
    // Each vertex lit as the whole ground's mesh lights it, so two chunks
    // meet without a line: the last column of the first, the first of the
    // second.
    const Chunk& kNext = (*kChunks)[1];
    for (std::size_t row = 0; row <= 64; ++row) {
        RAWFRAME_EXPECT(kWhole.mesh.positions[(row * 65) + 64] == kNext.mesh.positions[row * 65] &&
                        kWhole.mesh.normals[(row * 65) + 64] == kNext.mesh.normals[row * 65]);
    }
}

RAWFRAME_TEST(AChunkKeepsItsHolesOpen) {
    // Four squares: one with a hole, one whole, one that ends at the last,
    // which is all hole.
    Ground ground = hills(257, 65);
    ground.terrain.holes.assign(std::size_t{256} * 64, 0);
    ground.terrain.holes[(std::size_t{10} * 256) + 20] = 1;
    for (std::size_t row = 0; row < 64; ++row) {
        std::fill_n(ground.terrain.holes.begin() + static_cast<std::ptrdiff_t>((row * 256) + 192), 64, 1);
    }
    const auto kChunks = chunksOf(ground);
    RAWFRAME_EXPECT(kChunks.has_value() && kChunks->size() == 3);
    if (!kChunks.has_value() || kChunks->size() != 3) {
        return;
    }
    const Chunk& kHoled = (*kChunks)[0];
    const Chunk& kWhole = (*kChunks)[1];
    const Chunk& kEnding = (*kChunks)[2];
    RAWFRAME_EXPECT(kHoled.levels.size() == 1 && kWhole.levels.size() == 4 && kEnding.levels.size() == 1);
    RAWFRAME_EXPECT(trianglesOf(kHoled, kHoled.levels[0]).up == 2 * ((64 * 64) - 1));
    for (int cell = 0; cell < 64; ++cell) {
        const float kZ = static_cast<float>(cell) + 0.5F;
        // Between the first two, at whatever level the whole one is drawn,
        // each side hangs past the other; and nothing hangs across a hole.
        for (const ChunkLevel& kLevel : kWhole.levels) {
            const double kGap =
                edgeAt(kHoled, kHoled.levels[0], 64, kZ).value_or(1e9) - edgeAt(kWhole, kLevel, 64, kZ).value_or(0);
            RAWFRAME_EXPECT(hungAt(kHoled, kHoled.levels[0], 64, kZ) > kGap && hungAt(kWhole, kLevel, 64, kZ) > -kGap);
        }
        RAWFRAME_EXPECT(hungAt(kEnding, kEnding.levels[0], 192, kZ) == 0);
    }
}

RAWFRAME_TEST(AChunkKnowsTheGroundPastItsSeam) {
    // Cells of one meter west of the seam and of four east of it, two chunks
    // and one along it.
    const auto kMade = [](std::uint32_t columns, std::uint32_t rows, double cell, const auto& height) {
        Terrain made{.columns = columns, .rows = rows, .cell = cell};
        for (std::uint32_t at = 0; at < columns * rows; ++at) {
            made.heights.push_back(static_cast<std::int32_t>(std::lround(height(at / columns * cell / 4))));
        }
        return made;
    };
    const auto kRise = [](double along) {
        const auto kAt = [](double sample) {
            return std::round(5000 * std::sin(sample * 0.9));
        };
        return std::lerp(kAt(std::floor(along)), kAt(std::floor(along) + 1), along - std::floor(along));
    };
    Terrain west = kMade(65, 129, 1, kRise);
    Terrain east = kMade(17, 33, 4, kRise);
    const auto kChunksOf = [&](const Terrain& of) {
        const auto kGround = join(of, [&](const Terrain& each, Side side) -> result::Result<const Terrain*> {
            return side == Side::East && each == west ? &east : side == Side::West && each == east ? &west : nullptr;
        });
        RAWFRAME_EXPECT(kGround.has_value());
        auto chunks = chunksOf(kGround.value_or(Ground{}));
        RAWFRAME_EXPECT(chunks.has_value());
        return chunks.has_value() ? std::move(*chunks) : std::vector<Chunk>{};
    };
    const auto kHeld = [&](std::size_t chunks) {
        const std::vector<Chunk> kWest = kChunksOf(west);
        const std::vector<Chunk> kEast = kChunksOf(east);
        RAWFRAME_EXPECT(kWest.size() == 2 && kEast.size() == 1);
        for (std::size_t cell = 0; cell < 64 * chunks && kWest.size() == 2 && kEast.size() == 1; ++cell) {
            const Chunk& kFine = kWest[cell / 64];
            const float kIn = static_cast<float>(cell) + 0.5F;
            for (const ChunkLevel& kLevel : kFine.levels) {
                for (const ChunkLevel& kOther : kEast[0].levels) {
                    const double kGap =
                        edgeAt(kFine, kLevel, 64, kIn).value_or(1e9) - edgeAt(kEast[0], kOther, 0, kIn).value_or(0);
                    RAWFRAME_EXPECT(hungAt(kFine, kLevel, 64, kIn) > kGap && hungAt(kEast[0], kOther, 0, kIn) > -kGap);
                }
            }
        }
        return kWest;
    };
    static_cast<void>(kHeld(2));
    // A hole of the east's right at the seam, from 80 m on to 84.
    east.holes.assign(std::size_t{16} * 32, 0);
    east.holes[std::size_t{20} * 16] = 1;
    const std::vector<Chunk> kWest = kHeld(1);
    RAWFRAME_EXPECT(kWest.size() == 2 && kWest[0].levels.size() == 4 && kWest[1].levels.size() == 1);
    for (std::size_t cell = 64; cell < 128 && kWest.size() == 2; ++cell) {
        const bool kOpen = cell >= 80 && cell < 84;
        RAWFRAME_EXPECT((hungAt(kWest[1], kWest[1].levels[0], 64, static_cast<float>(cell) + 0.5F) == 0) == kOpen);
    }
}

RAWFRAME_TEST(AChunksCellsAreTheirStrongestLayers) {
    Ground ground = hills(9, 9);
    ground.terrain.layers = {{.name = "grass", .material = 0xa1}, {.name = "rock", .material = 0xb2}};
    for (std::size_t sample = 0; sample < 81; ++sample) {
        const bool kRock = sample % 9 >= 3;
        ground.terrain.weights.push_back(kRock ? 0 : 255);
        ground.terrain.weights.push_back(kRock ? 255 : 0);
    }
    const auto kChunks = chunksOf(ground);
    RAWFRAME_EXPECT(kChunks.has_value() && kChunks->size() == 1);
    if (!kChunks.has_value() || kChunks->size() != 1) {
        return;
    }
    // Eight cells a side: levels of eight, four and two. The rock has all
    // from the fourth column, and the first layer a cell half of each.
    const Chunk& kChunk = kChunks->front();
    RAWFRAME_EXPECT(kChunk.levels.size() == 3);
    for (const ChunkLevel& kLevel : kChunk.levels) {
        // And the skirt below each in its layer.
        RAWFRAME_EXPECT(kLevel.partCount == 4 && kLevel.groundCount == 2);
        for (std::size_t part = 0; part < kLevel.partCount; ++part) {
            RAWFRAME_EXPECT(kChunk.mesh.parts[kLevel.firstPart + part].material == (part % 2 == 0 ? 0xa1U : 0xb2U));
        }
    }
    // The line between the two may move by a level's cell, which counts as
    // an error, so near the eye the paint keeps its shape on level ground;
    // painted all one, only the ground's shape counts.
    std::ranges::fill(ground.terrain.heights, 0);
    const auto kLevel = chunksOf(ground);
    RAWFRAME_EXPECT(kLevel.has_value() && kLevel->front().levels[1].error == 2 && kLevel->front().levels[2].error == 4);
    for (std::size_t at = 0; at < ground.terrain.weights.size(); at += 2) {
        ground.terrain.weights[at] = 255;
        ground.terrain.weights[at + 1] = 0;
    }
    const auto kPlain = chunksOf(ground);
    RAWFRAME_EXPECT(kPlain.has_value() && kPlain->front().levels[2].error == 0);
    // Rock at every second sample of every second row: each cell of the
    // ground has one corner of it and is grass, and so is every coarser one,
    // though all four of its corners are rock.
    for (std::size_t sample = 0; sample < 81; ++sample) {
        const bool kRock = sample % 9 % 2 == 0 && sample / 9 % 2 == 0;
        ground.terrain.weights[sample * 2] = kRock ? 0 : 255;
        ground.terrain.weights[(sample * 2) + 1] = kRock ? 255 : 0;
    }
    const auto kDotted = chunksOf(ground);
    RAWFRAME_EXPECT(kDotted.has_value() && kDotted->front().levels[2].error == 0 &&
                    apart(ground, kDotted->front(), kDotted->front().levels[2]).paint == 0);
}
