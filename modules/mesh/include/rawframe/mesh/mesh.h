#pragma once

// The cooked mesh: triangles in the engine's canonical space,
// meters with +Y up, in a form Rawframe owns. Import tooling
// writes it; the runtime reads it and decodes no source format. Each of its
// streams is laid out as a device takes it, so nothing is worked out when it
// is loaded. It holds geometry, and what each part is drawn with only by
// identity, so a server may read it for collision.
//
// What makes a mesh makes a Shape, in plain numbers, and `cooked` packs it
// (rawframe/mesh/shape.h).

#include "rawframe/base/bits128.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace rawframe::mesh {

/// The resource type of every cooked mesh: the identity content catalogs and
/// cooks name it by.
inline constexpr base::Bits128 kMeshType = base::parseBits128Hex("e59501ffdc15650524921ed22ad3a712").value;
inline constexpr std::string_view kMeshRepresentation = "rawframe.mesh";

using Vector2 = std::array<float, 2>;
using Vector3 = std::array<float, 3>;

/// What holds a run of vertices: a sphere, and the box along the axes.
struct Bounds {
    Vector3 center{};
    float radius = 0;
    Vector3 low{};
    Vector3 high{};

    friend bool operator==(const Bounds&, const Bounds&) noexcept = default;
};

/// A run of whole triangles, one per source primitive, so what is drawn or
/// collided with differently later keeps its own range.
struct Part {
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
    /// The game's material it is drawn with, by the identity a Model would
    /// name it by; nought for the Model's own.
    std::uint64_t material = 0;
    /// What its triangles lie in, in the mesh's space.
    Bounds bounds;
    /// How much of a texture's side a meter of it covers, over its whole
    /// area: what says which of a texture's levels it needs. Nought where it
    /// covers none.
    float uvPerMeter = 0;
    /// How many of the mesh's pieces are its: those of the parts lie one after
    /// another. None where the mesh is not cut.
    std::uint32_t pieces = 0;

    friend bool operator==(const Part&, const Part&) noexcept = default;
};

/// What a vertex is lit and textured by, as the device takes it: sixteen
/// bytes. The normal and the tangent are each a direction mapped onto an
/// octahedron and unfolded to a square, two 16-bit signed fractions with x
/// in the low half; the tangent's lowest bit of y is set where the bitangent
/// turns the other way (`normalOf`, `tangentOf`).
struct Shading {
    std::uint32_t normal = 0;
    std::uint32_t tangent = 0;
    /// Origin top-left.
    Vector2 uv{};

    friend bool operator==(const Shading&, const Shading&) noexcept = default;
};
static_assert(sizeof(Shading) == 16);

/// Four numbers of a vertex that mean what the material reading them says,
/// each an IEEE half.
using Values = std::array<std::uint16_t, 4>;

/// How many sets of values a mesh may have.
inline constexpr std::size_t kValueSets = 2;

/// The bones a skinned vertex follows, by joint, and how much each, in
/// 65535ths that sum to one whole.
struct Influence {
    std::array<std::uint16_t, 4> joints{};
    std::array<std::uint16_t, 4> weights{};

    friend bool operator==(const Influence&, const Influence&) noexcept = default;
};
static_assert(sizeof(Influence) == 16);

/// A box of what a bone moves, in the bone's space.
struct Moved {
    Vector3 low{};
    Vector3 high{};

    friend bool operator==(const Moved&, const Moved&) noexcept = default;
};

/// A bone a skinned mesh's vertices follow: the skeleton's bone by
/// its target identity, and the matrix taking the mesh's space
/// into the bone's at its bind, column-major.
struct Joint {
    base::Bits128 bone{};
    std::array<float, 16> inverseBind{};
    /// The vertices it has a weight on, as they lie at its bind: a pose's
    /// bounds are those of every joint's box moved with its bone. None for
    /// one that moves nothing.
    std::optional<Moved> moved;

    friend bool operator==(const Joint&, const Joint&) noexcept = default;
};

/// What of a part lies together, so that it can be left out where nobody sees
/// it, and be drawn by as many triangles as its own distance shows. The pieces
/// of a part are a tree, each before those it stands for: a finest one is a run
/// of the mesh's own triangles, one above others is what they cover once more
/// with fewer. The edge of a piece is the same in every piece that has it, so
/// whichever stand side by side, no gap opens between them.
struct Piece {
    /// Among the mesh's indices, and past them among its coarser ones.
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
    /// A sphere round the mesh's own triangles there.
    Vector3 center{};
    float radius = 0;
    /// How far its surface may lie from theirs, in meters: nought for a finest
    /// one, more than any beneath it for another.
    float error = 0;
    /// How many of the pieces after it lie beneath it: what is drawn in its
    /// place where it is seen to be off.
    std::uint32_t beneath = 0;

    friend bool operator==(const Piece&, const Piece&) noexcept = default;
};
static_assert(sizeof(Piece) == 32);

/// Triangles as indices into the vertices, counter-clockwise from the front.
/// Every stream but the indices has one entry a vertex, or, of the optional
/// ones, none; a skinned mesh's positions and directions are in the space its
/// joints' binds take from.
struct Mesh {
    std::vector<Vector3> positions;
    std::vector<Shading> shading;
    /// Optional: a color that multiplies what the mesh is drawn with, eight
    /// bits a channel with red lowest: red, green and blue sRGB-encoded, so
    /// that dark ones have steps enough, and alpha straight. It is decoded at
    /// the vertex, since the way from one vertex to the next is linear.
    std::vector<std::uint32_t> colors;
    /// Optional, each by itself.
    std::array<std::vector<Values>, kValueSets> values;
    std::vector<std::uint32_t> indices;
    /// In order, together covering every index exactly once.
    std::vector<Part> parts;
    /// The indices and the parts above are the whole mesh, which is what it
    /// collides with. It is drawn by these: every part has some, or none has,
    /// and then it is drawn whole.
    std::vector<Piece> pieces;
    /// The triangles of the pieces that stand for others.
    std::vector<std::uint32_t> coarser;
    /// None for a mesh that follows no skeleton.
    std::vector<Joint> joints;
    std::vector<Influence> influences;

    friend bool operator==(const Mesh&, const Mesh&) noexcept = default;
};

/// How much a mesh has of each of its streams, for who has let the mesh go.
struct Extent {
    std::uint64_t vertices = 0;
    /// Its own and the coarser ones together.
    std::uint64_t indices = 0;
    std::uint64_t influences = 0;
    /// Its sets of values, and its colors as one more.
    std::uint32_t painted = 0;

    friend bool operator==(const Extent&, const Extent&) = default;
};
[[nodiscard]] Extent extentOf(const Mesh& mesh) noexcept;

/// A vertex's normal, of unit length.
[[nodiscard]] Vector3 normalOf(const Shading& shading) noexcept;
/// A vertex's tangent, of unit length, along a texture's rising u, and in the
/// fourth number the side the bitangent lies on, one or minus one.
[[nodiscard]] std::array<float, 4> tangentOf(const Shading& shading) noexcept;

/// The explicit limit profile of one mesh.
struct MeshLimits {
    std::size_t maximumVertices = std::size_t{1} << 22U;
    /// The mesh's own and the coarser ones together.
    std::size_t maximumIndices = std::size_t{3} << 22U;
    std::size_t maximumParts = std::size_t{1} << 12U;
    std::size_t maximumPieces = std::size_t{1} << 16U;
    /// What one draw's bone palette holds.
    std::size_t maximumJoints = 256;
};

/// Refuses (`BadMesh`) a mesh with no triangles, an index past the vertices,
/// a value that is not finite, streams not one per vertex, or parts that
/// are empty, hold partial triangles, or do not tile the indices in order;
/// bounds turned inside out; influences without joints or joints without
/// influences, one that names a joint the mesh does not hold, or whose weights
/// are not one whole; pieces of a mesh with joints, or that are no tree over
/// their part's triangles in order, or one that has no fewer triangles and no
/// larger an error than those right beneath it; and (`OverLimit`) one past the
/// limits.
[[nodiscard]] result::Status validate(const Mesh& mesh, const MeshLimits& limits = {});

/// The cooked form, all little-endian and in steps of four bytes. First the
/// signature, the version, a byte of attributes (1 a color,
/// 2 and 4 the sets of values, 8 a skin) and two noughts; then 32 bits each:
/// the count of vertices, indices, coarser indices, parts, pieces, joints and
/// morph targets.
///
/// Then each part: its first index and count, its material as 64 bits, the
/// center and radius of its sphere, its box's low and high corner, its
/// texture's scale, and its count of pieces. Then each piece: its first index
/// and count, the center and radius of its sphere, its error, and how many lie
/// beneath it. Then each joint: its bone, high then low 64 bits, its inverse
/// bind's sixteen floats, one or nought for whether it moves anything, and its
/// box, noughts where it moves nothing.
///
/// Then the streams, each whole: the positions, the shading, the colors, the
/// sets of values, the influences, and the indices and the coarser ones as 32
/// bits each.
///
/// There are no morph targets: they have their place for when something draws
/// them, and a mesh with some is refused until then, as is a second stream of
/// influences (attribute 16).
inline constexpr std::array<char, 4> kCookedMeshSignature = {'R', 'F', 'M', 'S'};
inline constexpr std::uint8_t kCookedMeshVersion = 4;

/// Refuses what `validate` refuses.
[[nodiscard]] result::Result<std::vector<std::byte>> encode(const Mesh& mesh, const MeshLimits& limits = {});

/// Refuses (`BadMesh`) anything but a cooked mesh of this version, exactly
/// as long as its counts say, whose mesh `validate` accepts; and
/// (`OverLimit`) counts past the limits before anything is allocated.
[[nodiscard]] result::Result<Mesh> decode(std::span<const std::byte> bytes, const MeshLimits& limits = {});

} // namespace rawframe::mesh
