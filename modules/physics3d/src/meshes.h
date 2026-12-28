#pragma once

// Meshes as Maul3D takes them: private to the module, as Maul3D is.

#include "rawframe/mesh/mesh.h"
#include "rawframe/physics3d/physics.h"
#include "rawframe/terrain/ground.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <maul3d/maul3d.h>
#include <memory>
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
    /// What each triangle or cell of a shape is of, by the identities a Model
    /// would name the materials by.
    class Materials {
    public:
        /// The next one's.
        void add(std::uint64_t material);
        /// Nought past the last, and below nought.
        [[nodiscard]] std::uint64_t at(std::int32_t element) const noexcept;
        /// No more come.
        void close();

    private:
        std::vector<std::uint64_t> named_;
        /// Each one's place in `named_`, from the first that is not of the
        /// first's: most shapes are all of one.
        std::vector<std::uint16_t> places_;
        std::size_t alike_ = 0;
    };
    struct Piece {
        std::vector<m3Vec3> vertices;
        std::vector<std::uint16_t> indices;
        Materials materials;
    };
    /// A square of a ground's cells, its first sample at `at`: heights row
    /// by row, X fastest, and what each cell is of where one is a hole.
    struct Field {
        std::vector<float> heights;
        std::vector<std::uint8_t> cells;
        Materials materials;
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
    /// What a body's shape is of, made as the `shape`th of its shapes: they are
    /// its fields, then its pieces, then its posts, which are of nothing.
    [[nodiscard]] std::uint64_t materialOf(std::size_t shape, std::int32_t element) const noexcept;
};

/// Triangles in order, a piece closed when the next might not fit. A
/// triangle of no area touches nothing and is left out, since Maul3D's
/// contacts need a face's normal.
[[nodiscard]] PreparedMesh prepare(const mesh::Mesh& source);

/// A ground as height fields of kFieldCells a side.
[[nodiscard]] PreparedMesh prepare(const terrain::Ground& source);

/// A stand as a post a trunk, in the trunks' order; nothing where one is not
/// finite, has no size, or is out of reach of its body.
[[nodiscard]] std::optional<PreparedMesh> prepare(std::span<const Trunk> source);

/// Those bodies may be made of, by the identities a Mesh3D names them by.
using PreparedMeshes = std::map<std::uint64_t, std::shared_ptr<const PreparedMesh>>;

} // namespace rawframe::physics3d
