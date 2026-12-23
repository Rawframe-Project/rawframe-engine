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
};

/// The lines of the picture a chunk's level is judged by, whatever the
/// picture has: the same view draws the same chunks at any size.
inline constexpr float kChunkLines = 1080;

/// A chunk of a ground: the mesh it is in among the scene's, the sphere round
/// it in the ground's space, and its levels, the ground's own triangles
/// first, each with how far it is from them in meters.
struct Chunked {
    struct Level {
        std::vector<Run> runs;
        /// Those of them that cast: the ground without its skirt.
        std::vector<Run> casts;
        float error = 0;
    };
    std::uint64_t mesh = 0;
    Vector center{};
    float radius = 0;
    std::vector<Level> levels;
};

/// The level to draw a chunk at whose sphere is at `center`, relative to the
/// eye, and `radius` wide, its model `scale` large, in a view `half` its
/// height's angle each way: the coarsest whose error is no higher, at the
/// sphere's nearest point, than one of the picture's kChunkLines lines. It
/// asks nothing else of the frame, so it can be chosen elsewhere alike.
[[nodiscard]] const Chunked::Level&
levelSeen(const Chunked& chunk, const Vector& center, float radius, float scale, float half) noexcept;

/// A mesh with the sphere around it, in its own space.
struct Bounded {
    std::shared_ptr<const mesh::Mesh> mesh;
    Vector center{};
    float radius = 0;
    /// Its least and its greatest along each axis.
    Vector low{};
    Vector high{};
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
    std::uint32_t columns = 0;
    std::uint32_t rows = 0;
    float cell = 1;
    std::shared_ptr<const texture::Texture> height;
    std::vector<std::shared_ptr<const texture::Texture>> weights;
};

/// A mesh's parts, the next joined to one of the same material.
[[nodiscard]] std::vector<Run> runsOf(std::span<const mesh::Part> parts);

/// `made` bounded, its runs joined.
[[nodiscard]] Bounded bounded(std::shared_ptr<const mesh::Mesh> made);

/// `chunk` added to the end of `pack`, the scene's mesh `mesh`, and what
/// draws it from there.
[[nodiscard]] Chunked packed(const terrain::Chunk& chunk, mesh::Shape& pack, std::uint64_t mesh);

} // namespace rawframe::render_scene
