#include "meshes.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace rawframe::physics3d {

namespace {

struct Vector {
    double x = 0;
    double y = 0;
    double z = 0;
};

double lengthOf(const mesh::Vector3& point) {
    const double kX = point[0];
    const double kY = point[1];
    const double kZ = point[2];
    return std::sqrt((kX * kX) + (kY * kY) + (kZ * kZ));
}

double reachOf(const mesh::Mesh& source) {
    double reach = 0;
    for (const mesh::Vector3& kPoint : source.positions) {
        reach = std::max(reach, lengthOf(kPoint));
    }
    return reach;
}

/// The material's place in `paint`, given one where it has none; nothing
/// where that is one more than a shape may have.
std::optional<std::uint8_t> placeOf(PreparedMesh::Paint& paint, std::uint64_t material) {
    const auto kFound = std::ranges::find(paint.materials, material);
    if (kFound == paint.materials.end()) {
        if (paint.materials.size() == M3_MAX_MESH_MATERIALS) {
            return std::nullopt;
        }
        paint.materials.push_back(material);
        return static_cast<std::uint8_t>(paint.materials.size() - 1);
    }
    return static_cast<std::uint8_t>(kFound - paint.materials.begin());
}

/// A shape all of one material, without a hole, needs nothing painted.
void settle(PreparedMesh::Paint& paint, bool holed) {
    if (!holed && paint.materials.size() < 2) {
        paint.places = {};
    }
}

/// The square of at most `cells` a side whose first cell is at `column` and
/// `row`, a field of no heights where every cell is a hole; nothing where it
/// has more materials than a shape may have.
std::optional<PreparedMesh::Field>
fieldOf(const terrain::Terrain& terrain, std::uint32_t column, std::uint32_t row, std::uint32_t cells) {
    const std::uint32_t kColumns = std::min(cells, terrain.columns - 1 - column);
    const std::uint32_t kRows = std::min(cells, terrain.rows - 1 - row);
    PreparedMesh::Field field{
        .heights = {},
        .paint = {.materials = {}, .places = std::vector<std::uint8_t>(std::size_t{kColumns} * kRows)},
        .columns = static_cast<std::int32_t>(kColumns + 1),
        .rows = static_cast<std::int32_t>(kRows + 1),
        .cell = static_cast<float>(terrain.cell),
        .at = {static_cast<float>(column * terrain.cell), 0, static_cast<float>(row * terrain.cell)}};
    std::size_t holes = 0;
    for (std::uint32_t z = 0; z < kRows; ++z) {
        for (std::uint32_t x = 0; x < kColumns; ++x) {
            std::uint8_t& place = field.paint.places[(std::size_t{z} * kColumns) + x];
            if (terrain::holeAt(terrain, column + x, row + z)) {
                place = M3_HEIGHTFIELD_HOLE;
                ++holes;
                continue;
            }
            const auto kPlace =
                placeOf(field.paint,
                        terrain.layers.empty()
                            ? 0
                            : terrain.layers[terrain::strongestLayer(terrain, column + x, row + z)].material);
            if (!kPlace.has_value()) {
                return std::nullopt;
            }
            place = *kPlace;
        }
    }
    if (holes == field.paint.places.size()) {
        return field;
    }
    settle(field.paint, holes != 0);
    field.heights.reserve(std::size_t{kColumns + 1} * (kRows + 1));
    for (std::uint32_t z = 0; z <= kRows; ++z) {
        for (std::uint32_t x = 0; x <= kColumns; ++x) {
            const std::size_t kSample = (std::size_t{row + z} * terrain.columns) + column + x;
            field.heights.push_back(static_cast<float>(terrain.heights[kSample] / 1000.0));
        }
    }
    return field;
}

/// The ground as fields of `cells` a side; nothing where one has more
/// materials than a shape may have.
std::optional<std::vector<PreparedMesh::Field>> fieldsOf(const terrain::Terrain& terrain, std::uint32_t cells) {
    std::vector<PreparedMesh::Field> fields;
    for (std::uint32_t row = 0; row + 1 < terrain.rows; row += cells) {
        for (std::uint32_t column = 0; column + 1 < terrain.columns; column += cells) {
            std::optional<PreparedMesh::Field> field = fieldOf(terrain, column, row, cells);
            if (!field.has_value()) {
                return std::nullopt;
            }
            if (!field->heights.empty()) {
                fields.push_back(*std::move(field));
            }
        }
    }
    return fields;
}

} // namespace

PreparedMesh prepare(const mesh::Mesh& source) {
    PreparedMesh out;
    std::vector<std::int32_t> local(source.positions.size(), -1);
    std::vector<std::uint32_t> used;
    PreparedMesh::Piece piece;
    const auto kClose = [&] {
        if (!piece.indices.empty()) {
            settle(piece.paint, false);
            out.pieces.push_back(std::move(piece));
        }
        piece = {};
        for (const std::uint32_t kGlobal : used) {
            local[kGlobal] = -1;
        }
        used.clear();
    };
    // Each triangle is of the part it lies in, as it is drawn.
    std::vector<std::uint64_t> materials(source.indices.size() / 3, 0);
    for (const mesh::Part& kPart : source.parts) {
        std::fill_n(materials.begin() + (kPart.firstIndex / 3), kPart.indexCount / 3, kPart.material);
    }
    for (std::size_t first = 0; first < source.indices.size(); first += 3) {
        const std::array<std::uint32_t, 3> kCorners = {
            source.indices[first], source.indices[first + 1], source.indices[first + 2]};
        const mesh::Vector3& kA = source.positions[kCorners[0]];
        const mesh::Vector3& kB = source.positions[kCorners[1]];
        const mesh::Vector3& kC = source.positions[kCorners[2]];
        const Vector kAb{double{kB[0]} - kA[0], double{kB[1]} - kA[1], double{kB[2]} - kA[2]};
        const Vector kAc{double{kC[0]} - kA[0], double{kC[1]} - kA[1], double{kC[2]} - kA[2]};
        const Vector kCross{
            (kAb.y * kAc.z) - (kAb.z * kAc.y), (kAb.z * kAc.x) - (kAb.x * kAc.z), (kAb.x * kAc.y) - (kAb.y * kAc.x)};
        if (kCross.x == 0 && kCross.y == 0 && kCross.z == 0) {
            continue;
        }
        // Three new vertices at most: closing a little early is harmless.
        if (piece.vertices.size() + 3 > kPieceMost || piece.indices.size() / 3 == kPieceMost) {
            kClose();
        }
        std::optional<std::uint8_t> place = placeOf(piece.paint, materials[first / 3]);
        if (!place.has_value()) {
            kClose();
            place = placeOf(piece.paint, materials[first / 3]);
        }
        piece.paint.places.push_back(*place);
        for (const std::uint32_t kGlobal : kCorners) {
            if (local[kGlobal] < 0) {
                local[kGlobal] = static_cast<std::int32_t>(piece.vertices.size());
                used.push_back(kGlobal);
                const mesh::Vector3& kPoint = source.positions[kGlobal];
                piece.vertices.push_back(m3Vec3{kPoint[0], kPoint[1], kPoint[2]});
            }
            piece.indices.push_back(static_cast<std::uint16_t>(local[kGlobal]));
        }
    }
    kClose();
    out.reach = reachOf(source);
    return out;
}

PreparedMesh prepare(const terrain::Ground& source) {
    const terrain::Terrain& kTerrain = source.terrain;
    // Even, so a field's cells split where the ground's do; one of four cells
    // has no more than four materials.
    std::uint32_t cells = kFieldCells;
    std::optional<std::vector<PreparedMesh::Field>> fields = fieldsOf(kTerrain, cells);
    while (!fields.has_value()) {
        cells = cells / 4 * 2;
        fields = fieldsOf(kTerrain, cells);
    }
    PreparedMesh out;
    out.fields = *std::move(fields);
    for (std::uint32_t row = 0; row < kTerrain.rows; ++row) {
        for (std::uint32_t column = 0; column < kTerrain.columns; ++column) {
            const std::int32_t kHeight = kTerrain.heights[(std::size_t{row} * kTerrain.columns) + column];
            out.reach = std::max(out.reach,
                                 lengthOf({static_cast<float>(column * kTerrain.cell),
                                           static_cast<float>(kHeight / 1000.0),
                                           static_cast<float>(row * kTerrain.cell)}));
        }
    }
    return out;
}

std::optional<PreparedMesh> prepare(std::span<const Trunk> source) {
    const auto kWithin = [](float value, float least) {
        return value >= least && value <= M3_LOCAL_LIMIT;
    };
    PreparedMesh out;
    out.posts.reserve(source.size());
    for (const Trunk& kTrunk : source) {
        const auto& [x, y, z] = kTrunk.at;
        if (!kWithin(x, -M3_LOCAL_LIMIT) || !kWithin(y, -M3_LOCAL_LIMIT) || !kWithin(z, -M3_LOCAL_LIMIT) ||
            !kWithin(kTrunk.radius, 0) || !kWithin(kTrunk.height, 0) || kTrunk.radius == 0 || kTrunk.height == 0) {
            return std::nullopt;
        }
        // Its round foot is under the ground, so it is as wide at its foot as
        // above; a dome's middle is under it too.
        const float kTop = kTrunk.height - kTrunk.radius;
        // Maul3D takes a capsule of next to no length for a sphere's mistake.
        const float kLow = kTop > 0.01F ? 0 : kTop;
        out.posts.push_back({.low = {x, y + kLow, z}, .top = {x, y + kTop, z}, .radius = kTrunk.radius});
        out.reach = std::max(out.reach, lengthOf({x, y, z}) + std::max(kTrunk.height, kTrunk.radius));
    }
    return out;
}

} // namespace rawframe::physics3d
