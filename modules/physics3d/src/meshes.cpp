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

} // namespace

void PreparedMesh::Materials::add(std::uint64_t material) {
    const auto kFound = std::ranges::find(named_, material);
    const auto kPlace = static_cast<std::uint16_t>(kFound - named_.begin());
    if (kFound == named_.end()) {
        named_.push_back(material);
    }
    if (kPlace == 0 && places_.empty()) {
        ++alike_;
    } else {
        places_.push_back(kPlace);
    }
}

void PreparedMesh::Materials::close() {
    named_.shrink_to_fit();
    places_.shrink_to_fit();
}

std::uint64_t PreparedMesh::Materials::at(std::int32_t element) const noexcept {
    const auto kAt = static_cast<std::size_t>(element);
    if (element < 0 || kAt >= alike_ + places_.size()) {
        return 0;
    }
    return named_[kAt < alike_ ? 0 : places_[kAt - alike_]];
}

std::uint64_t PreparedMesh::materialOf(std::size_t shape, std::int32_t element) const noexcept {
    if (shape < fields.size()) {
        return fields[shape].materials.at(element);
    }
    shape -= fields.size();
    return shape < pieces.size() ? pieces[shape].materials.at(element) : 0;
}

PreparedMesh prepare(const mesh::Mesh& source) {
    PreparedMesh out;
    std::vector<std::int32_t> local(source.positions.size(), -1);
    std::vector<std::uint32_t> used;
    PreparedMesh::Piece piece;
    const auto kClose = [&] {
        // Held as long as the game is: no room that nothing goes into.
        if (!piece.indices.empty()) {
            piece.vertices.shrink_to_fit();
            piece.indices.shrink_to_fit();
            piece.materials.close();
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
        // Most meshes are one piece, which is then made in its own room.
        if (piece.indices.empty()) {
            piece.vertices.reserve(std::min(source.positions.size(), kPieceMost));
            piece.indices.reserve(std::min(source.indices.size() - first, kPieceMost * 3));
        }
        piece.materials.add(materials[first / 3]);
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
    out.pieces.shrink_to_fit();
    out.reach = reachOf(source);
    return out;
}

std::shared_ptr<const PreparedMesh> solidOf(const BodyMesh& mesh) {
    if (mesh.mesh != nullptr && !mesh::validate(*mesh.mesh).has_value()) {
        return nullptr;
    }
    if (mesh.ground != nullptr) {
        return std::make_shared<const PreparedMesh>(prepare(*mesh.ground));
    }
    return mesh.mesh != nullptr ? std::make_shared<const PreparedMesh>(prepare(*mesh.mesh)) : nullptr;
}

PreparedMesh prepare(const terrain::Ground& source) {
    const terrain::Terrain& kTerrain = source.terrain;
    PreparedMesh out;
    const auto kPoint = [&kTerrain](std::uint32_t column, std::uint32_t row) {
        return mesh::Vector3{
            static_cast<float>(column * kTerrain.cell),
            static_cast<float>(kTerrain.heights[(std::size_t{row} * kTerrain.columns) + column] / 1000.0),
            static_cast<float>(row * kTerrain.cell)};
    };
    for (std::uint32_t row = 0; row + 1 < kTerrain.rows; row += kFieldCells) {
        for (std::uint32_t column = 0; column + 1 < kTerrain.columns; column += kFieldCells) {
            const std::uint32_t kColumns = std::min(kFieldCells, kTerrain.columns - 1 - column);
            const std::uint32_t kRows = std::min(kFieldCells, kTerrain.rows - 1 - row);
            PreparedMesh::Field field{.heights = {},
                                      .cells = std::vector<std::uint8_t>(std::size_t{kColumns} * kRows, 0),
                                      .materials = {},
                                      .columns = static_cast<std::int32_t>(kColumns + 1),
                                      .rows = static_cast<std::int32_t>(kRows + 1),
                                      .cell = static_cast<float>(kTerrain.cell),
                                      .at = {kPoint(column, row)[0], 0, kPoint(column, row)[2]}};
            field.heights.reserve(std::size_t{kColumns + 1} * (kRows + 1));
            for (std::uint32_t z = 0; z <= kRows; ++z) {
                for (std::uint32_t x = 0; x <= kColumns; ++x) {
                    const mesh::Vector3 kSample = kPoint(column + x, row + z);
                    field.heights.push_back(kSample[1]);
                    out.reach = std::max(out.reach, lengthOf(kSample));
                }
            }
            std::size_t holes = 0;
            for (std::uint32_t z = 0; z < kRows; ++z) {
                for (std::uint32_t x = 0; x < kColumns; ++x) {
                    field.materials.add(
                        kTerrain.layers.empty()
                            ? 0
                            : kTerrain.layers[terrain::strongestLayer(kTerrain, column + x, row + z)].material);
                    if (terrain::holeAt(kTerrain, column + x, row + z)) {
                        field.cells[(std::size_t{z} * kColumns) + x] = M3_HEIGHTFIELD_HOLE;
                        ++holes;
                    }
                }
            }
            if (holes == field.cells.size()) {
                continue;
            }
            if (holes == 0) {
                field.cells.clear();
            }
            field.materials.close();
            out.fields.push_back(std::move(field));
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
