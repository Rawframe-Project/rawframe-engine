#pragma once

// Meshes as Maul3D takes them: private to the module, as Maul3D is.

#include "rawframe/mesh/mesh.h"
#include "rawframe/physics3d/physics.h"
#include "rawframe/terrain/ground.h"

#include <cstddef>
#include <cstdint>
#include <maul3d/maul3d.h>
#include <optional>
#include <span>
#include <vector>

namespace rawframe::physics3d {

/// The most vertices and triangles Maul3D takes in one mesh shape.
inline constexpr std::size_t kPieceMost = 65'535;

/// The most cells a side of a ground's height field: what Maul3D takes in
/// one, so a terrain's document is one field, and even, so its cells split
/// where the ground's do (terrain::splitsAcross).
inline constexpr std::uint32_t kFieldCells = 254;

/// A mesh as Maul3D takes it: pieces of at most kPieceMost vertices and
/// triangles, a ground's height fields, a stand's trunks, and how far from its origin any of
/// it reaches.
struct PreparedMesh {
    /// What each triangle or cell of a shape is of: its place among the
    /// game's materials the shape has, by the identities a Model would name
    /// them by, or M3_HEIGHTFIELD_HOLE. No places where all are of one and
    /// none is a hole.
    struct Paint {
        std::vector<std::uint64_t> materials;
        std::vector<std::uint8_t> places;
    };
    struct Piece {
        std::vector<m3Vec3> vertices;
        std::vector<std::uint16_t> indices;
        Paint paint;
    };
    /// A square of a ground's cells, its first sample at `at`: heights row
    /// by row, X fastest.
    struct Field {
        std::vector<float> heights;
        Paint paint;
        std::int32_t columns = 0;
        std::int32_t rows = 0;
        float cell = 0;
        m3Vec3 at{};
    };
    /// An upright capsule from `low` to `top`, or a sphere where they are one.
    struct Post {
        m3Vec3 low{};
        m3Vec3 top{};
        float radius = 0;
    };
    std::vector<Piece> pieces;
    std::vector<Field> fields;
    std::vector<Post> posts;
    double reach = 0;

    [[nodiscard]] bool empty() const noexcept {
        return pieces.empty() && fields.empty() && posts.empty();
    }
    /// What the shape made `shape`th of it is painted with, or null for a
    /// post: a body's shapes are its fields, then its pieces, then its posts.
    [[nodiscard]] const Paint* paintOf(std::size_t shape) const noexcept {
        if (shape < fields.size()) {
            return &fields[shape].paint;
        }
        shape -= fields.size();
        return shape < pieces.size() ? &pieces[shape].paint : nullptr;
    }
};

/// Triangles in order, a piece closed when the next might not fit, or is of
/// one material more than Maul3D tells apart in a shape. A
/// triangle of no area touches nothing and is left out, since Maul3D's
/// contacts need a face's normal.
[[nodiscard]] PreparedMesh prepare(const mesh::Mesh& source);

/// A ground as height fields of kFieldCells a side, or of fewer where one
/// would have more materials than Maul3D tells apart in a shape. A cell is of
/// its strongest layer's.
[[nodiscard]] PreparedMesh prepare(const terrain::Ground& source);

/// A stand as a post a trunk, in the trunks' order; nothing where one is not
/// finite, has no size, or is out of reach of its body.
[[nodiscard]] std::optional<PreparedMesh> prepare(std::span<const Trunk> source);

} // namespace rawframe::physics3d
