#pragma once

// The meshes a scene is given.

#include "rawframe/execution/share.h"
#include "rawframe/mesh/mesh.h"
#include "rawframe/result/result.h"
#include "rawframe/terrain/ground.h"

#include <cstdint>
#include <memory>

namespace rawframe::render_scene {

/// A ground as the scenes that show it draw it: its chunks and its pictures.
struct GroundCut;
struct Bounded;

/// `ground` cut for drawing, once for every scene that shows it: a large one
/// takes some tenths of a second and tens of megabytes, so `helpers` share it.
[[nodiscard]] result::Result<std::shared_ptr<const GroundCut>> cutOf(const terrain::Ground& ground,
                                                                     const execution::Helpers& helpers = {});

/// A mesh models may name; the ground in its place where it is a terrain,
/// which is then drawn in chunks, each culled alone and in the
/// coarsest of its levels that is within a pixel of the ground. `cut` is
/// that ground's; without one the scene cuts its own.
struct SceneMesh {
    std::uint64_t id = 0;
    std::shared_ptr<const mesh::Mesh> mesh;
    /// What scenes keep of `mesh`, in its place, for those of a game to share.
    std::shared_ptr<const Bounded> bounded;
    std::shared_ptr<const terrain::Ground> ground;
    std::shared_ptr<const GroundCut> cut;
};

} // namespace rawframe::render_scene
