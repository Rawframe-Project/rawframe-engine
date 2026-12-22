#pragma once

// A ground in the squares it is drawn by: each a mesh of its own that is
// culled alone, holding the same square in coarser and coarser triangles
// over one set of vertices, so a far square costs few of them.

#include "rawframe/mesh/mesh.h"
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
/// strongest anywhere in it for the ground, `groundCount` of them, and then
/// one a layer along its border for the skirt; and how far, in meters, it is at most from the
/// ground: its triangles in height, and where the chunk has more layers than
/// one, their edges along it, a cell of the level's. The first level is the
/// ground.
struct ChunkLevel {
    std::size_t firstPart = 0;
    std::size_t partCount = 0;
    std::size_t groundCount = 0;
    float error = 0;
};

/// A square of the ground, its vertices in the ground's own space. Round its
/// border hangs a skirt, as deep as its coarsest level is wrong, so where a
/// neighbor is drawn at another level no gap shows between the two. The
/// skirt is for the eye alone: it stands upright under the ground, so cast
/// with it, a shadow map that sets sloping ground back from a low sun has it
/// before the ground, and a dark line runs along every border.
struct Chunk {
    mesh::Mesh mesh;
    std::vector<ChunkLevel> levels;
};

/// The ground's chunks, row by row, X fastest; a square that is all hole has
/// none. A chunk with a hole has its first level alone, so the hole keeps
/// its shape however far it is.
[[nodiscard]] result::Result<std::vector<Chunk>> chunksOf(const Ground& ground);

} // namespace rawframe::terrain
