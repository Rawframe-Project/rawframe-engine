#include "rawframe/terrain/chunks.h"

#include "samples.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <span>

namespace rawframe::terrain {

namespace {

/// A chunk's samples among the ground's: its first, and its cells each way.
struct Square {
    std::uint32_t column = 0;
    std::uint32_t row = 0;
    std::uint32_t columns = 0;
    std::uint32_t rows = 0;
};

double heightOf(const Terrain& terrain, std::uint32_t column, std::uint32_t row) noexcept {
    return terrain.heights[(std::size_t{row} * terrain.columns) + column] / 1000.0;
}

/// The samples a level keeps along a side of `cells`: every `step`th, and
/// the last, so a side that `step` does not divide ends where it should.
std::vector<std::uint32_t> stopsOf(std::uint32_t cells, std::uint32_t step) {
    std::vector<std::uint32_t> stops;
    for (std::uint32_t at = 0; at < cells; at += step) {
        stops.push_back(at);
    }
    stops.push_back(cells);
    return stops;
}

/// The height of a level's triangles at `u` `v`, nought to one within its
/// cell of corners a b (along X) and c d (past them along Z).
double heightIn(const std::array<double, 4>& corners, bool across, double u, double v) noexcept {
    const auto& [kA, kB, kC, kD] = corners;
    if (across) {
        return u >= v ? kA + (u * (kB - kA)) + (v * (kD - kB)) : kA + (v * (kC - kA)) + (u * (kD - kC));
    }
    return u + v <= 1 ? kA + (u * (kB - kA)) + (v * (kC - kA)) : kD + ((1 - u) * (kC - kD)) + ((1 - v) * (kB - kD));
}

/// How far a level's triangles are at most from the ground's samples.
double errorOf(const Terrain& terrain,
               const Square& square,
               std::span<const std::uint32_t> columns,
               std::span<const std::uint32_t> rows) {
    double most = 0;
    for (std::size_t z = 0; z + 1 < rows.size(); ++z) {
        for (std::size_t x = 0; x + 1 < columns.size(); ++x) {
            const std::uint32_t kLeft = columns[x];
            const std::uint32_t kRight = columns[x + 1];
            const std::uint32_t kNear = rows[z];
            const std::uint32_t kFar = rows[z + 1];
            const auto kAt = [&](std::uint32_t column, std::uint32_t row) {
                return heightOf(terrain, square.column + column, square.row + row);
            };
            const std::array<double, 4> kCorners = {
                kAt(kLeft, kNear), kAt(kRight, kNear), kAt(kLeft, kFar), kAt(kRight, kFar)};
            for (std::uint32_t row = kNear; row <= kFar; ++row) {
                for (std::uint32_t column = kLeft; column <= kRight; ++column) {
                    const double kU = static_cast<double>(column - kLeft) / (kRight - kLeft);
                    const double kV = static_cast<double>(row - kNear) / (kFar - kNear);
                    most = std::max(most, std::abs(kAt(column, row) - heightIn(kCorners, (x + z) % 2 == 0, kU, kV)));
                }
            }
        }
    }
    return most;
}

/// The layer a level's cell is drawn with: the strongest over its corners,
/// the first of equals.
std::size_t layerOf(const Terrain& terrain, const std::array<std::size_t, 4>& samples) noexcept {
    const std::size_t kLayers = terrain.layers.size();
    std::size_t strongest = 0;
    unsigned most = 0;
    for (std::size_t layer = 0; layer < kLayers; ++layer) {
        unsigned sum = 0;
        for (const std::size_t kSample : samples) {
            sum += terrain.weights[(kSample * kLayers) + layer];
        }
        if (sum > most) {
            most = sum;
            strongest = layer;
        }
    }
    return strongest;
}

/// Whether the square's cells are drawn with more layers than one.
bool mixed(const Terrain& terrain, const Square& square) noexcept {
    const std::uint8_t kFirst = strongestLayer(terrain, square.column, square.row);
    for (std::uint32_t row = 0; row < square.rows; ++row) {
        for (std::uint32_t column = 0; column < square.columns; ++column) {
            if (strongestLayer(terrain, square.column + column, square.row + row) != kFirst) {
                return true;
            }
        }
    }
    return false;
}

/// The square's chunk; none where it is all hole.
result::Result<std::optional<Chunk>> chunkOf(const Ground& ground, const Square& square) {
    const Terrain& kTerrain = ground.terrain;
    std::size_t holes = 0;
    for (std::uint32_t row = 0; row < square.rows; ++row) {
        for (std::uint32_t column = 0; column < square.columns; ++column) {
            holes += holeAt(kTerrain, square.column + column, square.row + row) ? 1 : 0;
        }
    }
    if (holes == std::size_t{square.columns} * square.rows) {
        return std::optional<Chunk>{};
    }
    Chunk made;
    mesh::Mesh& mesh = made.mesh;
    for (std::uint32_t row = 0; row <= square.rows; ++row) {
        for (std::uint32_t column = 0; column <= square.columns; ++column) {
            addSample(mesh, ground, square.column + column, square.row + row);
        }
    }
    const std::uint32_t kAcross = square.columns + 1;
    // The levels a square has: while a level still halves its longer side.
    std::uint32_t levels = 1;
    while (holes == 0 && levels < kChunkLevels && (1U << levels) < std::max(square.columns, square.rows)) {
        ++levels;
    }
    // More layers than one drawn: a coarser cell moves the line between two.
    const bool kMixed = mixed(kTerrain, square);
    // How far in height the levels so far are off at most.
    double off = 0;
    std::array<std::vector<std::uint32_t>, kChunkLevels> columns;
    std::array<std::vector<std::uint32_t>, kChunkLevels> rows;
    for (std::uint32_t level = 0; level < levels; ++level) {
        columns[level] = stopsOf(square.columns, 1U << level);
        rows[level] = stopsOf(square.rows, 1U << level);
        const double kError = level == 0 ? 0 : errorOf(kTerrain, square, columns[level], rows[level]);
        off = std::max(off, kError);
        // Never less than a finer level's, so the choice only coarsens.
        made.levels.push_back(ChunkLevel{
            .error = static_cast<float>(level != 0 && kMixed ? std::max(off, kTerrain.cell * (1U << level)) : off)});
    }
    // The border again, hung down: the two sides of a seam are each within
    // their own error of the ground, and a neighbor's may be as large.
    const auto kHang = static_cast<float>((2 * off) + (kTerrain.cell / 16));
    // Its samples in order round the square, clockwise from above.
    std::vector<std::uint32_t> border;
    for (std::uint32_t column = 0; column < square.columns; ++column) {
        border.push_back(column);
    }
    for (std::uint32_t row = 0; row < square.rows; ++row) {
        border.push_back((row * kAcross) + square.columns);
    }
    for (std::uint32_t column = square.columns; column > 0; --column) {
        border.push_back((square.rows * kAcross) + column);
    }
    for (std::uint32_t row = square.rows; row > 0; --row) {
        border.push_back(row * kAcross);
    }
    const auto kHung = static_cast<std::uint32_t>(mesh.positions.size());
    for (const std::uint32_t kAbove : border) {
        mesh::Vector3 place = mesh.positions[kAbove];
        place[1] -= kHang;
        mesh.positions.push_back(place);
        mesh.normals.push_back(mesh.normals[kAbove]);
        mesh.uvs.push_back(mesh.uvs[kAbove]);
    }
    const auto kPlaceIn = [&](std::uint32_t vertex) {
        return static_cast<std::uint32_t>(std::ranges::find(border, vertex) - border.begin());
    };
    // Each layer's triangles of the ground, and then each's of the skirt.
    const std::size_t kLayers = std::max<std::size_t>(kTerrain.layers.size(), 1);
    std::vector<std::vector<std::uint32_t>> layers(2 * kLayers);
    for (std::uint32_t level = 0; level < levels; ++level) {
        const std::vector<std::uint32_t>& kColumns = columns[level];
        const std::vector<std::uint32_t>& kRows = rows[level];
        for (std::size_t z = 0; z + 1 < kRows.size(); ++z) {
            for (std::size_t x = 0; x + 1 < kColumns.size(); ++x) {
                const std::uint32_t kLeft = kColumns[x];
                const std::uint32_t kNear = kRows[z];
                if (level == 0 && holeAt(kTerrain, square.column + kLeft, square.row + kNear)) {
                    continue;
                }
                const std::uint32_t kA = (kNear * kAcross) + kLeft;
                const std::uint32_t kB = (kNear * kAcross) + kColumns[x + 1];
                const std::uint32_t kC = (kRows[z + 1] * kAcross) + kLeft;
                const std::uint32_t kD = (kRows[z + 1] * kAcross) + kColumns[x + 1];
                const auto kSampleOf = [&](std::uint32_t vertex) {
                    return (std::size_t{square.row + (vertex / kAcross)} * kTerrain.columns) + square.column +
                           (vertex % kAcross);
                };
                const std::size_t kLayer =
                    layerOf(kTerrain, {kSampleOf(kA), kSampleOf(kB), kSampleOf(kC), kSampleOf(kD)});
                std::vector<std::uint32_t>& into = layers[kLayer];
                std::vector<std::uint32_t>& skirt = layers[kLayers + kLayer];
                // A chunk begins on an even sample, so its first level's
                // cells split as the ground's.
                if (splitsAcross(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(z))) {
                    into.insert(into.end(), {kA, kD, kB, kA, kC, kD});
                } else {
                    into.insert(into.end(), {kB, kA, kC, kB, kC, kD});
                }
                // Its sides that are the chunk's, each hung with two more,
                // seen from outside.
                const auto kHangFrom = [&](std::uint32_t first, std::uint32_t second) {
                    const std::uint32_t kFirst = kHung + kPlaceIn(first);
                    const std::uint32_t kSecond = kHung + kPlaceIn(second);
                    skirt.insert(skirt.end(), {first, second, kSecond, first, kSecond, kFirst});
                };
                if (z == 0) {
                    kHangFrom(kA, kB);
                }
                if (x + 2 == kColumns.size()) {
                    kHangFrom(kB, kD);
                }
                if (z + 2 == kRows.size()) {
                    kHangFrom(kD, kC);
                }
                if (x == 0) {
                    kHangFrom(kC, kA);
                }
            }
        }
        made.levels[level].firstPart = mesh.parts.size();
        for (std::size_t layer = 0; layer < layers.size(); ++layer) {
            if (layers[layer].empty()) {
                continue;
            }
            mesh.parts.push_back(
                mesh::Part{.firstIndex = static_cast<std::uint32_t>(mesh.indices.size()),
                           .indexCount = static_cast<std::uint32_t>(layers[layer].size()),
                           .material = kTerrain.layers.empty() ? 0 : kTerrain.layers[layer % kLayers].material});
            made.levels[level].groundCount += layer < kLayers ? 1 : 0;
            mesh.indices.insert(mesh.indices.end(), layers[layer].begin(), layers[layer].end());
            layers[layer].clear();
        }
        made.levels[level].partCount = mesh.parts.size() - made.levels[level].firstPart;
    }
    RAWFRAME_TRY(mesh::validate(mesh));
    return std::optional{std::move(made)};
}

} // namespace

result::Result<std::vector<Chunk>> chunksOf(const Ground& ground) {
    const Terrain& kTerrain = ground.terrain;
    std::vector<Chunk> made;
    for (std::uint32_t row = 0; row + 1 < kTerrain.rows; row += kChunkCells) {
        for (std::uint32_t column = 0; column + 1 < kTerrain.columns; column += kChunkCells) {
            RAWFRAME_TRY_ASSIGN(std::optional<Chunk> chunk,
                                chunkOf(ground,
                                        Square{.column = column,
                                               .row = row,
                                               .columns = std::min(kChunkCells, kTerrain.columns - 1 - column),
                                               .rows = std::min(kChunkCells, kTerrain.rows - 1 - row)}));
            if (chunk.has_value()) {
                made.push_back(std::move(*chunk));
            }
        }
    }
    return made;
}

} // namespace rawframe::terrain
