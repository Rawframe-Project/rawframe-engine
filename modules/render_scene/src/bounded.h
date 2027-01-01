#pragma once

// A scene's meshes as it culls and draws them: each with the sphere around
// it and its parts joined into runs of one material.

#include "rawframe/mesh/mesh.h"
#include "rawframe/mesh/shape.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/terrain/chunks.h"
#include "rawframe/texture/texture.h"
#include "space.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace rawframe::render_scene {

/// A run of a mesh's parts that draw with one material: its indices and
/// the material's identity, nought for the Model's.
struct Run {
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
    std::uint64_t material = 0;
    /// Those that stand for it, of a mesh that is cut.
    std::span<const mesh::Piece> pieces{};
};

/// Runs of a model that come to one material, as its place in the frame's materials:
/// all that is asked of most models, which are neither seen nor near.
struct JoinedRun {
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
    std::uint32_t material = 0;
};

/// A chunk of a ground as it is drawn from some distance on, and how far that
/// is from the whole of it in meters.
struct DrawnLevel {
    std::vector<Run> runs;
    /// Those of them that cast, where not all do: a ground without its skirt.
    std::vector<Run> casts;
    float error = 0;
};

/// A chunk of a ground: the mesh it is in among the scene's, the sphere round
/// it in the ground's space, and its levels, the ground's own triangles
/// first.
struct Chunked {
    std::uint64_t mesh = 0;
    Vector center{};
    float radius = 0;
    std::vector<DrawnLevel> levels;
};

/// The one of `levels`, of which there is one at least, the finest first, to
/// draw what lies in a sphere at `center`, relative to the eye, and `radius`
/// wide, its model `scale` large, in a view that shows what is off by more than
/// `most` meters a meter ahead: the coarsest that is not seen to be off at the
/// sphere's nearest point. It asks nothing else of the frame, so it can be
/// chosen elsewhere alike.
[[nodiscard]] const DrawnLevel&
levelSeen(std::span<const DrawnLevel> levels, const Vector& center, float radius, float scale, float most) noexcept;

/// A mesh as every scene that shows it shares it: its vertices and indices only
/// until a device has them, and what is asked of it after that.
struct SharedMesh {
    std::shared_ptr<const mesh::Mesh> mesh;
    mesh::Extent extent;
    std::vector<mesh::Joint> joints;
    std::vector<mesh::Piece> pieces;
    /// Whether it can be read again, so that it may go once a device has it.
    bool readable = false;
};

/// A mesh with the sphere around it, in its own space.
struct Bounded {
    /// None for a ground, which is drawn by its chunks alone.
    std::shared_ptr<SharedMesh> shared;
    Vector center{};
    float radius = 0;
    /// Its least and its greatest along each axis.
    Vector low{};
    Vector high{};
    /// How much of that box hides what is behind it, seen from its sides, at the
    /// most: next to nothing of a bundle of wires, all of it of a house.
    float fills = 1;
    /// Its parts, the next joined to one of the same material.
    std::vector<Run> runs;
    /// What it is drawn as instead where it is a ground.
    std::vector<Chunked> chunks;
    /// And what a frame lists it as, its entity and place left to that.
    std::optional<SceneGround> ground;
};

/// A ground's chunks and pictures, shared by the scenes that show it.
/// Each chunk names its mesh by its place among `packs`: a device
/// holds a mesh whole and holds so many of them, so a ground is neither a
/// mesh a chunk nor, however large, a single one. The pictures are what
/// reads the ground by place (`SceneGround`).
struct GroundCut {
    std::vector<Chunked> chunks;
    std::vector<Bounded> packs;
    /// All of the ground, without the skirts the chunks hang round themselves,
    /// and with no mesh: a run for each of its materials, which draws nothing.
    Bounded whole;
    std::uint32_t columns = 0;
    std::uint32_t rows = 0;
    float cell = 1;
    std::shared_ptr<const texture::Texture> height;
    std::vector<std::shared_ptr<const texture::Texture>> weights;
    /// None for a ground without a hole.
    std::shared_ptr<const texture::Texture> holes;
};

/// `parts`, the next joined to one of the same material, with those of `pieces`
/// that stand for each.
[[nodiscard]] std::vector<Run> runsOf(std::span<const mesh::Part> parts, std::span<const mesh::Piece> pieces);

/// `made` bounded, its runs joined.
[[nodiscard]] Bounded bounded(std::shared_ptr<const mesh::Mesh> made);

/// How far a model of `mesh` may reach from the middle of its bounds, `largest`
/// its greatest scale: what every question of what is in view takes. A posed one
/// may reach past its bind's: twice as far holds a limb swung about its middle.
[[nodiscard]] float reachOf(const Bounded& mesh, bool posed, float largest) noexcept;

/// `chunk` added to the end of `pack`, the scene's mesh `mesh`, and what
/// draws it from there.
[[nodiscard]] Chunked packed(const terrain::Chunk& chunk, mesh::Shape& pack, std::uint64_t mesh);

} // namespace rawframe::render_scene
