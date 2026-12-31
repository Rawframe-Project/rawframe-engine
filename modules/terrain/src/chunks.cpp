#include "rawframe/terrain/chunks.h"

#include "samples.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <optional>
#include <span>
#include <utility>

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

/// How far a level's triangles are at most from the ground's: both are flat
/// between where an edge of one meets an edge of the other, so farthest
/// apart there. The level's cells have their sides on the ground's, and
/// meet it at its samples; a diagonal meets it wherever it crosses a row, a
/// column, or a diagonal of the ground's own.
double errorOf(const Terrain& terrain,
               const Square& square,
               std::span<const std::uint32_t> columns,
               std::span<const std::uint32_t> rows) {
    const auto kAt = [&](std::uint32_t column, std::uint32_t row) {
        return heightOf(terrain, square.column + column, square.row + row);
    };
    double most = 0;
    std::vector<double> crossings;
    for (std::size_t z = 0; z + 1 < rows.size(); ++z) {
        for (std::size_t x = 0; x + 1 < columns.size(); ++x) {
            const std::uint32_t kLeft = columns[x];
            const std::uint32_t kNear = rows[z];
            const std::uint32_t kWide = columns[x + 1] - kLeft;
            const std::uint32_t kLong = rows[z + 1] - kNear;
            const std::array<double, 4> kCorners = {kAt(kLeft, kNear),
                                                    kAt(kLeft + kWide, kNear),
                                                    kAt(kLeft, kNear + kLong),
                                                    kAt(kLeft + kWide, kNear + kLong)};
            const bool kAcross = splitsAcross(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(z));
            for (std::uint32_t row = 0; row <= kLong; ++row) {
                for (std::uint32_t column = 0; column <= kWide; ++column) {
                    const double kU = static_cast<double>(column) / kWide;
                    const double kV = static_cast<double>(row) / kLong;
                    most = std::max(most,
                                    std::abs(kAt(kLeft + column, kNear + row) - heightIn(kCorners, kAcross, kU, kV)));
                }
            }
            // Where the diagonal crosses the ground's columns and rows, in
            // order: between two it lies in one of its cells.
            crossings.clear();
            for (std::uint32_t column = 0; column <= kWide; ++column) {
                crossings.push_back(static_cast<double>(column) / kWide);
            }
            for (std::uint32_t row = 1; row < kLong; ++row) {
                crossings.push_back(static_cast<double>(row) / kLong);
            }
            std::ranges::sort(crossings);
            for (std::size_t at = 0; at + 1 < crossings.size(); ++at) {
                const double kFrom = crossings[at];
                const double kTo = crossings[at + 1];
                const auto kOn = [&](double way) {
                    return std::array<double, 2>{way * kWide, (kAcross ? way : 1 - way) * kLong};
                };
                const std::array<double, 2> kMiddle = kOn((kFrom + kTo) / 2);
                const auto kColumn = static_cast<std::uint32_t>(kMiddle[0]);
                const auto kRow = static_cast<std::uint32_t>(kMiddle[1]);
                const std::array<double, 4> kCell = {kAt(kLeft + kColumn, kNear + kRow),
                                                     kAt(kLeft + kColumn + 1, kNear + kRow),
                                                     kAt(kLeft + kColumn, kNear + kRow + 1),
                                                     kAt(kLeft + kColumn + 1, kNear + kRow + 1)};
                const bool kCellAcross = splitsAcross(square.column + kLeft + kColumn, square.row + kNear + kRow);
                const auto kApart = [&](double way) {
                    const auto [kX, kZ] = kOn(way);
                    return std::abs(heightIn(kCell, kCellAcross, kX - kColumn, kZ - kRow) -
                                    heightIn(kCorners, kAcross, way, kAcross ? way : 1 - way));
                };
                // Which side of the cell's own diagonal it is on.
                const auto kSide = [&](double way) {
                    const auto [kX, kZ] = kOn(way);
                    return kCellAcross ? (kX - kColumn) - (kZ - kRow) : (kX - kColumn) + (kZ - kRow) - 1;
                };
                most = std::max({most, kApart(kFrom), kApart(kTo)});
                const double kBefore = kSide(kFrom);
                const double kAfter = kSide(kTo);
                if ((kBefore < 0) != (kAfter < 0)) {
                    most = std::max(most, kApart(std::lerp(kFrom, kTo, kBefore / (kBefore - kAfter))));
                }
            }
        }
    }
    return most;
}

/// The layer a level's cell is drawn with, and whether it is all of the
/// ground's cells that are under it.
struct Painted {
    std::size_t layer = 0;
    bool whole = true;
};

/// The layer most of the ground's cells there are drawn with, the first of
/// equals, so a level shows none the ground does not.
Painted paintedIn(const Terrain& terrain,
                  std::uint32_t column,
                  std::uint32_t row,
                  std::uint32_t columns,
                  std::uint32_t rows,
                  std::vector<std::uint32_t>& counts) {
    if (columns == 1 && rows == 1) {
        return {.layer = strongestLayer(terrain, column, row)};
    }
    counts.assign(std::max<std::size_t>(terrain.layers.size(), 1), 0);
    for (std::uint32_t down = 0; down < rows; ++down) {
        for (std::uint32_t across = 0; across < columns; ++across) {
            ++counts[strongestLayer(terrain, column + across, row + down)];
        }
    }
    const auto kMost = std::ranges::max_element(counts);
    return {.layer = static_cast<std::size_t>(kMost - counts.begin()), .whole = *kMost == columns * rows};
}

/// A square's sides, in the order its border runs round it from above.
enum class Edge : std::uint8_t {
    North,
    East,
    South,
    West
};

/// A chunk's side: how far its edge at one level can be from its edge, or
/// from the neighbor's there, at another; and the cells past it that are
/// holes, by their place along it.
struct Border {
    double apart = 0;
    std::vector<bool> open;
};

/// How far the levels of a ground beside this one, of cells `ratio` times as
/// large, are at most from the edge the two share, from its cell `from` on for
/// `count`. `at` is the edge's height so many of this ground's cells along it,
/// `whole` cells in all; `ratio` times a sample of the other's is one of those
/// or lies straight between two.
template <typename At>
double offBeside(double ratio, std::uint32_t from, std::uint32_t count, std::uint32_t whole, const At& at) {
    double off = 0;
    const double kChunk = kChunkCells * ratio;
    for (std::uint32_t along = from; along <= from + count; ++along) {
        // On the border of two of its chunks, both end there.
        const double kChunkFrom = std::floor(along / kChunk) * kChunk;
        const double kChunkTo = std::min(kChunkFrom + kChunk, static_cast<double>(whole));
        for (std::uint32_t level = 0; level < kChunkLevels; ++level) {
            const double kStep = (1U << level) * ratio;
            const double kBefore = kChunkFrom + (std::floor((along - kChunkFrom) / kStep) * kStep);
            const double kAfter = std::min(kBefore + kStep, kChunkTo);
            if (kAfter > kBefore) {
                const double kWay = (along - kBefore) / (kAfter - kBefore);
                off = std::max(off, std::abs(at(along) - std::lerp(at(kBefore), at(kAfter), kWay)));
            }
        }
    }
    return off;
}

/// Measured at every step a level has, whatever levels this chunk or the one
/// beside it has: within a ground both have the same samples there. Past a
/// side where no other ground goes on nothing is open.
Border borderOf(const Ground& ground, const Square& square, Edge edge) {
    const Terrain& terrain = ground.terrain;
    const bool kAlongX = edge == Edge::North || edge == Edge::South;
    const std::uint32_t kCells = kAlongX ? square.columns : square.rows;
    const auto kAt = [&](std::uint32_t along) {
        return kAlongX
                   ? heightOf(terrain, square.column + along, square.row + (edge == Edge::South ? square.rows : 0))
                   : heightOf(terrain, square.column + (edge == Edge::East ? square.columns : 0), square.row + along);
    };
    double off = 0;
    for (std::uint32_t level = 1; level < kChunkLevels; ++level) {
        const std::vector<std::uint32_t> kStops = stopsOf(kCells, 1U << level);
        for (std::size_t at = 0; at + 1 < kStops.size(); ++at) {
            for (std::uint32_t along = kStops[at] + 1; along < kStops[at + 1]; ++along) {
                const double kWay = static_cast<double>(along - kStops[at]) / (kStops[at + 1] - kStops[at]);
                off = std::max(off, std::abs(kAt(along) - std::lerp(kAt(kStops[at]), kAt(kStops[at + 1]), kWay)));
            }
        }
    }
    double beside = off;
    std::vector<bool> open(kCells, false);
    const bool kPast = edge == Edge::North   ? square.row > 0
                       : edge == Edge::West  ? square.column > 0
                       : edge == Edge::South ? square.row + square.rows + 1 < terrain.rows
                                             : square.column + square.columns + 1 < terrain.columns;
    for (std::uint32_t along = 0; along < kCells && kPast; ++along) {
        open[along] = edge == Edge::North   ? holeAt(terrain, square.column + along, square.row - 1)
                      : edge == Edge::South ? holeAt(terrain, square.column + along, square.row + square.rows)
                      : edge == Edge::West  ? holeAt(terrain, square.column - 1, square.row + along)
                                            : holeAt(terrain, square.column + square.columns, square.row + along);
    }
    constexpr std::array<Side, 4> kSideOf = {Side::North, Side::East, Side::South, Side::West};
    const std::optional<Seam>& kSeam = ground.seams[static_cast<std::size_t>(kSideOf[static_cast<std::size_t>(edge)])];
    if (!kPast && kSeam.has_value()) {
        const std::uint32_t kFrom = kAlongX ? square.column : square.row;
        for (std::uint32_t along = 0; along < kCells; ++along) {
            open[along] = kSeam->open[kFrom + along] != 0;
        }
        if (kSeam->cell != terrain.cell) {
            const std::uint32_t kWhole = (kAlongX ? terrain.columns : terrain.rows) - 1;
            const std::uint32_t kLine = edge == Edge::South  ? terrain.rows - 1
                                        : edge == Edge::East ? terrain.columns - 1
                                                             : 0;
            beside = offBeside(kSeam->cell / terrain.cell, kFrom, kCells, kWhole, [&](double along) {
                const std::uint32_t kBefore = std::min(static_cast<std::uint32_t>(along), kWhole - 1);
                const auto kSample = [&](std::uint32_t sample) {
                    return kAlongX ? heightOf(terrain, sample, kLine) : heightOf(terrain, kLine, sample);
                };
                return std::lerp(kSample(kBefore), kSample(kBefore + 1), along - kBefore);
            });
        }
    }
    return {.apart = off + beside, .open = std::move(open)};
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
    mesh::Shape& mesh = made.mesh;
    for (std::uint32_t row = 0; row <= square.rows; ++row) {
        for (std::uint32_t column = 0; column <= square.columns; ++column) {
            addSample(mesh, ground, square.column + column, square.row + row);
        }
    }
    const std::uint32_t kAcross = square.columns + 1;
    std::array<Border, 4> borders;
    bool besideHole = false;
    for (const Edge kEdge : {Edge::North, Edge::East, Edge::South, Edge::West}) {
        Border& border = borders[static_cast<std::size_t>(kEdge)];
        border = borderOf(ground, square, kEdge);
        besideHole = besideHole || std::ranges::contains(border.open, true);
    }
    // The levels a square has: while a level still halves its longer side.
    // One with a hole, or with one right past its border, has the first
    // alone, so the hole keeps its shape.
    std::uint32_t levels = 1;
    while (holes == 0 && !besideHole && levels < kChunkLevels &&
           (1U << levels) < std::max(square.columns, square.rows)) {
        ++levels;
    }
    // How far the levels so far are off at most.
    double off = 0;
    std::array<std::vector<std::uint32_t>, kChunkLevels> columns;
    std::array<std::vector<std::uint32_t>, kChunkLevels> rows;
    // Each level's cells' layers, row by row.
    std::array<std::vector<std::size_t>, kChunkLevels> painted;
    std::vector<std::uint32_t> counts;
    for (std::uint32_t level = 0; level < levels; ++level) {
        columns[level] = stopsOf(square.columns, 1U << level);
        rows[level] = stopsOf(square.rows, 1U << level);
        // Never less than a finer level's, so the choice only coarsens.
        off = std::max(off, level == 0 ? 0 : errorOf(kTerrain, square, columns[level], rows[level]));
        for (std::size_t z = 0; z + 1 < rows[level].size(); ++z) {
            for (std::size_t x = 0; x + 1 < columns[level].size(); ++x) {
                const std::uint32_t kWide = columns[level][x + 1] - columns[level][x];
                const std::uint32_t kLong = rows[level][z + 1] - rows[level][z];
                const Painted kPaint = paintedIn(
                    kTerrain, square.column + columns[level][x], square.row + rows[level][z], kWide, kLong, counts);
                painted[level].push_back(kPaint.layer);
                // Where it paints over another layer, no farther than its own
                // side: that far is it off along the ground.
                off = kPaint.whole ? off : std::max(off, kTerrain.cell * std::max(kWide, kLong));
            }
        }
        made.levels.push_back(ChunkLevel{.error = static_cast<float>(off)});
    }
    // Its samples in order round the square, clockwise from above.
    // And how deep each is hung: as far as the edges of the two chunks that
    // meet there can be apart, a corner's as its deeper side's.
    const auto kDepth = [&borders, &kTerrain](Edge one, Edge other) {
        return static_cast<float>(
            std::max(borders[static_cast<std::size_t>(one)].apart, borders[static_cast<std::size_t>(other)].apart) +
            (kTerrain.cell / 16));
    };
    std::vector<std::uint32_t> border;
    std::vector<float> depths;
    for (std::uint32_t column = 0; column < square.columns; ++column) {
        border.push_back(column);
        depths.push_back(kDepth(Edge::North, column == 0 ? Edge::West : Edge::North));
    }
    for (std::uint32_t row = 0; row < square.rows; ++row) {
        border.push_back((row * kAcross) + square.columns);
        depths.push_back(kDepth(Edge::East, row == 0 ? Edge::North : Edge::East));
    }
    for (std::uint32_t column = square.columns; column > 0; --column) {
        border.push_back((square.rows * kAcross) + column);
        depths.push_back(kDepth(Edge::South, column == square.columns ? Edge::East : Edge::South));
    }
    for (std::uint32_t row = square.rows; row > 0; --row) {
        border.push_back(row * kAcross);
        depths.push_back(kDepth(Edge::West, row == square.rows ? Edge::South : Edge::West));
    }
    const auto kHung = static_cast<std::uint32_t>(mesh.positions.size());
    for (std::size_t at = 0; at < border.size(); ++at) {
        const std::uint32_t kAbove = border[at];
        mesh::Vector3 place = mesh.positions[kAbove];
        place[1] -= depths[at];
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
                const std::size_t kLayer = painted[level][(z * (kColumns.size() - 1)) + x];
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
                // seen from outside; not over a hole, whose mouth they would
                // stand across. A chunk beside one has the first level alone,
                // whose cells are the ground's.
                const auto kHangFrom = [&](Edge edge, std::uint32_t along, std::uint32_t first, std::uint32_t second) {
                    if (borders[static_cast<std::size_t>(edge)].open[along]) {
                        return;
                    }
                    const std::uint32_t kFirst = kHung + kPlaceIn(first);
                    const std::uint32_t kSecond = kHung + kPlaceIn(second);
                    skirt.insert(skirt.end(), {first, second, kSecond, first, kSecond, kFirst});
                };
                if (z == 0) {
                    kHangFrom(Edge::North, kLeft, kA, kB);
                }
                if (x + 2 == kColumns.size()) {
                    kHangFrom(Edge::East, kNear, kB, kD);
                }
                if (z + 2 == kRows.size()) {
                    kHangFrom(Edge::South, kLeft, kD, kC);
                }
                if (x == 0) {
                    kHangFrom(Edge::West, kNear, kC, kA);
                }
            }
        }
        made.levels[level].firstPart = mesh.parts.size();
        for (std::size_t layer = 0; layer < layers.size(); ++layer) {
            if (layers[layer].empty()) {
                continue;
            }
            mesh.parts.push_back(
                mesh::ShapePart{.firstIndex = static_cast<std::uint32_t>(mesh.indices.size()),
                                .indexCount = static_cast<std::uint32_t>(layers[layer].size()),
                                .material = kTerrain.layers.empty() ? 0 : kTerrain.layers[layer % kLayers].material});
            made.levels[level].groundCount += layer < kLayers ? 1 : 0;
            mesh.indices.insert(mesh.indices.end(), layers[layer].begin(), layers[layer].end());
            layers[layer].clear();
        }
        made.levels[level].partCount = mesh.parts.size() - made.levels[level].firstPart;
    }
    return std::optional{std::move(made)};
}

} // namespace

std::uint32_t chunkRows(const Ground& ground) noexcept {
    return (std::max(ground.terrain.rows, 1U) - 1 + kChunkCells - 1) / kChunkCells;
}

result::Result<std::vector<Chunk>> chunksOf(const Ground& ground, std::uint32_t row) {
    const Terrain& kTerrain = ground.terrain;
    const std::uint32_t kRow = row * kChunkCells;
    std::vector<Chunk> made;
    for (std::uint32_t column = 0; column + 1 < kTerrain.columns; column += kChunkCells) {
        RAWFRAME_TRY_ASSIGN(std::optional<Chunk> chunk,
                            chunkOf(ground,
                                    Square{.column = column,
                                           .row = kRow,
                                           .columns = std::min(kChunkCells, kTerrain.columns - 1 - column),
                                           .rows = std::min(kChunkCells, kTerrain.rows - 1 - kRow)}));
        if (chunk.has_value()) {
            made.push_back(std::move(*chunk));
        }
    }
    return made;
}

result::Result<std::vector<Chunk>> chunksOf(const Ground& ground) {
    std::vector<Chunk> made;
    for (std::uint32_t row = 0; row < chunkRows(ground); ++row) {
        RAWFRAME_TRY_ASSIGN(std::vector<Chunk> chunks, chunksOf(ground, row));
        std::ranges::move(chunks, std::back_inserter(made));
    }
    return made;
}

} // namespace rawframe::terrain
