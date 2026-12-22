#pragma once

// A mesh as something makes it, an importer, a blockout, a terrain or the
// engine's own box: plain numbers, some of them left out. `cooked` works out
// the rest and packs it into the form that is stored and drawn.

#include "rawframe/mesh/mesh.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstdint>
#include <vector>

namespace rawframe::mesh {

/// A run of whole triangles and the material they are drawn with.
struct ShapePart {
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
    std::uint64_t material = 0;

    friend bool operator==(const ShapePart&, const ShapePart&) noexcept = default;
};

/// The bones a shape's vertices follow: for each vertex up to four, by index,
/// and their weights, which sum to one. No joints, no skin.
struct ShapeSkin {
    /// Without their boxes, which `cooked` works out.
    std::vector<Joint> joints;
    std::vector<std::array<std::uint16_t, 4>> influences;
    std::vector<std::array<float, 4>> weights;

    friend bool operator==(const ShapeSkin&, const ShapeSkin&) noexcept = default;
};

/// Triangles as indices into the vertices, counter-clockwise from the front.
/// Every attribute but the positions is none or one per vertex.
struct Shape {
    std::vector<Vector3> positions;
    /// Of any length; without them each vertex takes its faces', the larger
    /// face counting for more.
    std::vector<Vector3> normals;
    /// Origin top-left; without them every vertex is at the corner.
    std::vector<Vector2> uvs;
    /// Linear, nought to one: past them, the nearest.
    std::vector<std::array<float, 4>> colors;
    std::array<std::vector<std::array<float, 4>>, kValueSets> values;
    std::vector<std::uint32_t> indices;
    /// In order, together covering every index exactly once.
    std::vector<ShapePart> parts;
    ShapeSkin skin;

    friend bool operator==(const Shape&, const Shape&) noexcept = default;
};

/// The shape as it is stored and drawn. A tangent lies across the normal,
/// along the rising u of the faces around it, or, where they have none, any
/// way across. The same bits on every platform.
///
/// Refuses (`BadMesh`) what `validate` would refuse of the mesh, attributes
/// not one per vertex, a value past what a half holds, and a skin whose
/// weights are negative or do not sum to one within a thousandth.
[[nodiscard]] result::Result<Mesh> cooked(const Shape& shape, const MeshLimits& limits = {});

} // namespace rawframe::mesh
