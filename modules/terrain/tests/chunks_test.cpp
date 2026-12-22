// A ground in chunks: the first level the ground's own triangles, each
// coarser one fewer, within the error it tells; borders that hang a skirt as
// deep as any gap; holes that stay open; and squares the levels do not
// divide.

#include "rawframe/terrain/chunks.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <cmath>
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
        const mesh::Part& kPart = chunk.mesh.parts[part];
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
            // The ground's parts, which cast, hold none of the skirt.
            const Triangles kCast = trianglesOf(kChunk, kLevel.firstPart, kLevel.groundCount);
            RAWFRAME_EXPECT(kCast.up == kMade.up && kCast.standing == 0);
        }
        RAWFRAME_EXPECT(error > 0 && error < 3);
    }
    RAWFRAME_EXPECT(cells == std::size_t{150} * 70);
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
    // The skirt reaches below what either side of a seam may be off by.
    const float kLowest = kWhole.mesh.positions[0][1] - (2 * kWhole.levels.back().error);
    RAWFRAME_EXPECT(kWhole.mesh.positions[std::size_t{65} * 65][1] < kLowest);
}

RAWFRAME_TEST(AChunkKeepsItsHolesOpen) {
    // One hole in the first of two chunks, and a third square all hole.
    Ground ground = hills(193, 65);
    ground.terrain.holes.assign(std::size_t{192} * 64, 0);
    ground.terrain.holes[(std::size_t{10} * 192) + 20] = 1;
    for (std::size_t row = 0; row < 64; ++row) {
        std::fill_n(ground.terrain.holes.begin() + static_cast<std::ptrdiff_t>((row * 192) + 128), 64, 1);
    }
    const auto kChunks = chunksOf(ground);
    RAWFRAME_EXPECT(kChunks.has_value() && kChunks->size() == 2);
    if (kChunks.has_value() && kChunks->size() == 2) {
        RAWFRAME_EXPECT((*kChunks)[0].levels.size() == 1 && (*kChunks)[1].levels.size() == 4);
        RAWFRAME_EXPECT(trianglesOf((*kChunks)[0], (*kChunks)[0].levels[0]).up == 2 * ((64 * 64) - 1));
    }
}

RAWFRAME_TEST(AChunksCellsAreTheirStrongestLayers) {
    Ground ground = hills(9, 9);
    ground.terrain.layers = {{.name = "grass", .material = 0xa1}, {.name = "rock", .material = 0xb2}};
    for (std::size_t sample = 0; sample < 81; ++sample) {
        const bool kRock = sample % 9 >= 4;
        ground.terrain.weights.push_back(kRock ? 0 : 255);
        ground.terrain.weights.push_back(kRock ? 255 : 0);
    }
    const auto kChunks = chunksOf(ground);
    RAWFRAME_EXPECT(kChunks.has_value() && kChunks->size() == 1);
    if (!kChunks.has_value() || kChunks->size() != 1) {
        return;
    }
    // Eight cells a side: levels of eight, four and two. The rock has the
    // half from the fifth column, and the first layer a cell half of each.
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
}
