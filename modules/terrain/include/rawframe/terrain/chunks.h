#pragma once

// A ground in the squares it is drawn by: each a mesh of its own that is
// culled alone, holding the same square in coarser and coarser triangles
// over one set of vertices, so a far square costs few of them.

#include "rawframe/mesh/shape.h"
#include "rawframe/result/result.h"
#include "rawframe/terrain/ground.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace rawframe::terrain {

/// The cells a side of a chunk, and the levels it has at most: every
/// sample, every second, every fourth and every eighth.
inline constexpr std::uint32_t kChunkCells = 64;
inline constexpr std::uint32_t kChunkLevels = 4;

/// One level of a chunk: its parts among the chunk's mesh's, one a layer
/// drawn anywhere in it for the ground, `groundCount` of them, and then one a
/// layer along its border for the skirt; and how far, in meters, it is at
/// most from the ground: its triangles in height, wherever they lie, and
/// where one of its cells paints over another layer of the ground's, that
/// cell's side. A cell takes the layer most of the ground's cells under it
/// have. The first level is the ground.
struct ChunkLevel {
    std::size_t firstPart = 0;
    std::size_t partCount = 0;
    std::size_t groundCount = 0;
    float error = 0;
};

/// A square of the ground, its vertices in the ground's own space. Round its
/// border hangs a skirt, on each side as deep as the edges of the two chunks
/// that meet there can be apart, whatever level each is drawn at, so no gap
/// shows between them; where the cell past the border is a hole there is
/// none. The skirt is for the eye alone: it stands upright under the ground,
/// so cast with it, a shadow map that sets sloping ground back from a low sun
/// has it before the ground, and a dark line runs along every border.
///
/// Of the grounds beside this one a chunk knows nothing: along a seam it
/// takes them to have cells as large as its own and no hole at the edge.
struct Chunk {
    mesh::Shape mesh;
    std::vector<ChunkLevel> levels;
};

/// The ground's chunks, row by row, X fastest; a square that is all hole has
/// none. A chunk with a hole, or with one right past its border, has its first
/// level alone, so the hole keeps its shape however far it is.
[[nodiscard]] result::Result<std::vector<Chunk>> chunksOf(const Ground& ground);
/// How many rows of squares it has, and the chunks of one of them, each row by
/// itself, for one who shares them out.
[[nodiscard]] std::uint32_t chunkRows(const Ground& ground) noexcept;
[[nodiscard]] result::Result<std::vector<Chunk>> chunksOf(const Ground& ground, std::uint32_t row);

} // namespace rawframe::terrain
