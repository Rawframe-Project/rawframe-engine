#pragma once

// A mesh as a graphics device takes it: its vertices one after another, each
// with all it has, and what a skinned one follows. Packing makes the tangents
// from the texture coordinates, which costs more than the upload does, so a
// mesh is packed once where it is read and not on the frame that draws it.

#include "rawframe/mesh/mesh.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace rawframe::mesh {

/// A packed vertex: its position, its normal, its texture coordinates, nought
/// for a mesh without them, then its tangent and the bitangent's sign, a
/// float each.
inline constexpr std::uint32_t kVertexBytes = 48;
/// A skinned vertex's influences: its four joints two to a word, low half
/// first, then its four weights' bits.
inline constexpr std::uint32_t kInfluenceWords = 6;

/// Plain values, naming no device and no place on one.
struct PackedMesh {
    /// `kVertexBytes` a vertex.
    std::vector<float> vertices;
    /// Into the vertices, from this mesh's first.
    std::vector<std::uint32_t> indices;
    /// `kInfluenceWords` a vertex; none unskinned.
    std::vector<std::uint32_t> influences;
    /// The joints the influences name; none unskinned.
    std::uint32_t joints = 0;

    [[nodiscard]] std::size_t vertexCount() const noexcept {
        return vertices.size() / (kVertexBytes / sizeof(float));
    }
    /// What it takes on a device.
    [[nodiscard]] std::uint64_t bytes() const noexcept {
        return (std::uint64_t{vertices.size()} + indices.size() + influences.size()) * 4;
    }

    friend bool operator==(const PackedMesh&, const PackedMesh&) noexcept = default;
};

/// `mesh`, which `validate` accepts, packed: its normals made from its faces
/// where it has none, and its tangents from its faces' texture coordinates.
[[nodiscard]] PackedMesh pack(const Mesh& mesh);

/// Each vertex's tangent, the direction its texture coordinates' u rises
/// across its normal, and the sign that makes the bitangent the normal
/// crossed with it point up the image (glTF's convention): Lengyel's
/// per-face accumulation, not MikkTSpace. Any direction across the
/// normal, and a sign of one, where the mesh has no coordinates.
[[nodiscard]] std::vector<std::array<float, 4>> tangentsOf(const Mesh& mesh, std::span<const Vector3> normals);

} // namespace rawframe::mesh
