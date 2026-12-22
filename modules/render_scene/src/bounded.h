#pragma once

// A scene's meshes as it culls and draws them: each with the sphere around
// it and its parts joined into runs of one material.

#include "rawframe/mesh/packed.h"
#include "rawframe/render_scene/scene.h"
#include "space.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace rawframe::render_scene {

/// A run of a mesh's parts that draw with one material: its indices and
/// the material's identity, nought for the Model's.
struct Run {
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
    std::uint64_t material = 0;
};

/// A mesh as it is drawn, with the sphere around it in its own space.
struct Bounded {
    std::shared_ptr<const mesh::PackedMesh> packed;
    /// The joints its vertices follow, by which it is posed; none unskinned.
    std::vector<mesh::Joint> joints;
    Vector center{};
    float radius = 0;
    /// Its parts, the next joined to one of the same material.
    std::vector<Run> runs;
    /// What a frame lists it as where it is a ground, its entity and place
    /// left to that.
    std::optional<SceneGround> ground;
};

/// `made` packed and bounded, its runs joined.
[[nodiscard]] Bounded bounded(const mesh::Mesh& made);

} // namespace rawframe::render_scene
