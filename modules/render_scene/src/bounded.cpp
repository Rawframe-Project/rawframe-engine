#include "bounded.h"

#include "pieces.h"
#include "rawframe/terrain/pictures.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <utility>

namespace rawframe::render_scene {

const DrawnLevel&
levelSeen(std::span<const DrawnLevel> levels, const Vector& center, float radius, float scale, float most) noexcept {
    const float kMost = shownOff(center, radius, most);
    // Each level is at least as far off as the one before it.
    const auto kPast = std::ranges::find_if(levels.begin() + 1, levels.end(), [&](const auto& level) {
        return level.error * scale > kMost;
    });
    return *(kPast - 1);
}

namespace {

/// The chunks one of a ground's meshes holds.
constexpr std::size_t kPackedChunks = 16;

/// What bounds a ground's meshes is the ground's own sides; a part a layer,
/// a level and a skirt of each chunk can be more than a cooked file holds.
constexpr mesh::MeshLimits kPackLimits{.maximumParts = std::size_t{1} << 16U};

/// Parts, the next joined to one of the same material.
template <typename Part> std::vector<Run> joined(std::span<const Part> parts) {
    std::vector<Run> runs;
    for (const Part& kPart : parts) {
        if (!runs.empty() && runs.back().material == kPart.material) {
            runs.back().indexCount += kPart.indexCount;
        } else {
            runs.push_back({.firstIndex = kPart.firstIndex,
                            .indexCount = kPart.indexCount,
                            .material = kPart.material,
                            .pieces = {}});
        }
    }
    return runs;
}

/// What is round `positions`, one at least: a sphere, and their least and
/// greatest along each axis.
struct Round {
    Vector center{};
    float radius = 0;
    Vector low{};
    Vector high{};
};

Round roundOf(std::span<const mesh::Vector3> positions) {
    Vector low = positions.front();
    Vector high = low;
    for (const mesh::Vector3& kPosition : positions) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            low[axis] = std::min(low[axis], kPosition[axis]);
            high[axis] = std::max(high[axis], kPosition[axis]);
        }
    }
    const Vector kCenter = {(low[0] + high[0]) / 2, (low[1] + high[1]) / 2, (low[2] + high[2]) / 2};
    float radius = 0;
    for (const mesh::Vector3& kPosition : positions) {
        const Vector kAway = {kPosition[0] - kCenter[0], kPosition[1] - kCenter[1], kPosition[2] - kCenter[2]};
        radius = std::max(radius, std::sqrt((kAway[0] * kAway[0]) + (kAway[1] * kAway[1]) + (kAway[2] * kAway[2])));
    }
    return {.center = kCenter, .radius = radius, .low = low, .high = high};
}

/// `Bounded::fills` of `mesh`, within `round`: its triangles as they are seen
/// along the two level axes, over the box's sides.
float fillsOf(const mesh::Mesh& mesh, const Round& round) {
    double shown = 0;
    for (std::size_t at = 0; at + 2 < mesh.indices.size(); at += 3) {
        const mesh::Vector3& kA = mesh.positions[mesh.indices[at]];
        const mesh::Vector3& kB = mesh.positions[mesh.indices[at + 1]];
        const mesh::Vector3& kC = mesh.positions[mesh.indices[at + 2]];
        const auto kAcross = [&](std::size_t axis) {
            return std::abs(((kB[1] - kA[1]) * (kC[axis] - kA[axis])) - ((kC[1] - kA[1]) * (kB[axis] - kA[axis])));
        };
        shown += static_cast<double>(kAcross(0) + kAcross(2)) / 2;
    }
    const double kBox = static_cast<double>(round.high[1] - round.low[1]) *
                        static_cast<double>((round.high[0] - round.low[0]) + (round.high[2] - round.low[2]));
    return kBox > 0 ? static_cast<float>(std::min(shown / kBox, 1.0)) : 1.0F;
}

/// `GroundCut::whole` of `chunks`.
Bounded wholeOf(std::span<const terrain::Chunk> chunks) {
    Bounded made;
    bool any = false;
    for (const terrain::Chunk& kChunk : chunks) {
        const terrain::ChunkLevel& kGround = kChunk.levels.front();
        for (const mesh::ShapePart& kPart :
             std::span{kChunk.mesh.parts}.subspan(kGround.firstPart, kGround.groundCount)) {
            if (std::ranges::find(made.runs, kPart.material, &Run::material) == made.runs.end()) {
                made.runs.push_back({.material = kPart.material});
            }
            for (const std::uint32_t kIndex :
                 std::span{kChunk.mesh.indices}.subspan(kPart.firstIndex, kPart.indexCount)) {
                const mesh::Vector3& kAt = kChunk.mesh.positions[kIndex];
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    made.low[axis] = any ? std::min(made.low[axis], kAt[axis]) : kAt[axis];
                    made.high[axis] = any ? std::max(made.high[axis], kAt[axis]) : kAt[axis];
                }
                any = true;
            }
        }
    }
    float across = 0;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        made.center[axis] = (made.low[axis] + made.high[axis]) / 2;
        across += (made.high[axis] - made.low[axis]) * (made.high[axis] - made.low[axis]);
    }
    made.radius = std::sqrt(across) / 2;
    return made;
}

} // namespace

std::vector<Run> runsOf(std::span<const mesh::Part> parts, std::span<const mesh::Piece> pieces) {
    std::vector<Run> runs = joined(parts);
    std::size_t first = 0;
    auto part = parts.begin();
    for (Run& run : runs) {
        const std::size_t kFirst = first;
        for (; part != parts.end() && part->firstIndex < run.firstIndex + run.indexCount; ++part) {
            first += part->pieces;
        }
        run.pieces = pieces.subspan(kFirst, first - kFirst);
    }
    return runs;
}

Bounded bounded(std::shared_ptr<const mesh::Mesh> made) {
    const Round kRound = roundOf(made->positions);
    const float kFills = fillsOf(*made, kRound);
    auto shared = std::make_shared<SharedMesh>(
        SharedMesh{.mesh = made, .extent = mesh::extentOf(*made), .joints = made->joints, .pieces = made->pieces});
    std::vector<Run> runs = runsOf(made->parts, shared->pieces);
    return Bounded{.shared = std::move(shared),
                   .center = kRound.center,
                   .radius = kRound.radius,
                   .low = kRound.low,
                   .high = kRound.high,
                   .fills = kFills,
                   .runs = std::move(runs)};
}

float reachOf(const Bounded& mesh, bool posed, float largest) noexcept {
    return mesh.radius * (posed ? 2.0F : 1.0F) * largest;
}

Chunked packed(const terrain::Chunk& chunk, mesh::Shape& pack, std::uint64_t mesh) {
    const Round kRound = roundOf(chunk.mesh.positions);
    const auto kFirstVertex = static_cast<std::uint32_t>(pack.positions.size());
    const auto kFirstIndex = static_cast<std::uint32_t>(pack.indices.size());
    pack.positions.insert(pack.positions.end(), chunk.mesh.positions.begin(), chunk.mesh.positions.end());
    pack.normals.insert(pack.normals.end(), chunk.mesh.normals.begin(), chunk.mesh.normals.end());
    pack.uvs.insert(pack.uvs.end(), chunk.mesh.uvs.begin(), chunk.mesh.uvs.end());
    pack.indices.reserve(pack.indices.size() + chunk.mesh.indices.size());
    for (const std::uint32_t kIndex : chunk.mesh.indices) {
        pack.indices.push_back(kFirstVertex + kIndex);
    }
    for (mesh::ShapePart part : chunk.mesh.parts) {
        part.firstIndex += kFirstIndex;
        pack.parts.push_back(part);
    }
    Chunked made{.mesh = mesh, .center = kRound.center, .radius = kRound.radius, .levels = {}};
    for (const terrain::ChunkLevel& kLevel : chunk.levels) {
        const auto kRuns = [&](std::size_t count) {
            std::vector<Run> runs = joined(std::span{chunk.mesh.parts}.subspan(kLevel.firstPart, count));
            for (Run& run : runs) {
                run.firstIndex += kFirstIndex;
            }
            return runs;
        };
        made.levels.push_back(
            {.runs = kRuns(kLevel.partCount), .casts = kRuns(kLevel.groundCount), .error = kLevel.error});
    }
    return made;
}

result::Result<std::shared_ptr<const GroundCut>> cutOf(const terrain::Ground& ground,
                                                       const execution::Helpers& helpers) {
    std::vector<std::vector<terrain::Chunk>> rows(terrain::chunkRows(ground));
    RAWFRAME_TRY(execution::share(helpers, rows.size(), [&](std::size_t row) {
        return terrain::chunksOf(ground, static_cast<std::uint32_t>(row))
            .transform([&rows, row](std::vector<terrain::Chunk> chunks) {
                rows[row] = std::move(chunks);
            });
    }));
    std::vector<terrain::Chunk> made;
    for (std::vector<terrain::Chunk>& row : rows) {
        std::ranges::move(row, std::back_inserter(made));
    }
    auto cut = std::make_shared<GroundCut>();
    cut->chunks.resize(made.size());
    cut->packs.resize((made.size() + kPackedChunks - 1) / kPackedChunks);
    // The pictures beside the packs, as the last of them.
    terrain::Pictures pictures;
    RAWFRAME_TRY(execution::share(helpers, cut->packs.size() + 1, [&](std::size_t at) -> result::Status {
        if (at == cut->packs.size()) {
            pictures = terrain::picturesOf(ground);
            return {};
        }
        mesh::Shape pack;
        const std::size_t kFirst = at * kPackedChunks;
        for (std::size_t chunk = kFirst; chunk < std::min(kFirst + kPackedChunks, made.size()); ++chunk) {
            cut->chunks[chunk] = packed(made[chunk], pack, at);
        }
        RAWFRAME_TRY_ASSIGN(mesh::Mesh cooked, mesh::cooked(pack, kPackLimits));
        cut->packs[at] = bounded(std::make_shared<const mesh::Mesh>(std::move(cooked)));
        return {};
    }));
    cut->whole = wholeOf(made);
    cut->columns = pictures.columns;
    cut->rows = pictures.rows;
    cut->cell = pictures.cell;
    cut->height = std::make_shared<const texture::Texture>(std::move(pictures.height));
    for (texture::Texture& four : pictures.weights) {
        cut->weights.push_back(std::make_shared<const texture::Texture>(std::move(four)));
    }
    if (!pictures.holes.levels.empty()) {
        cut->holes = std::make_shared<const texture::Texture>(std::move(pictures.holes));
    }
    return cut;
}

} // namespace rawframe::render_scene
