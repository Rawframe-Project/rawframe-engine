#pragma once

// What a device's views share beside their pipelines: the meshes and textures
// held for all of them, and who loads ahead what none of them draws yet.

#include "meshes.h"
#include "rawframe/render/uploads.h"
#include "rawframe/texture/texture.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>

namespace rawframe::render_scene_gpu {

class Ahead;

/// The buffers of meshes that a frame reads at the most, whichever views do. A
/// frame takes 8,192 resources (`render::Device`), and one past them ends the
/// Host: these and 4,096 textures leave 512 for all that the views draw into.
inline constexpr std::size_t kMostBuffersJoined = 3584;

struct Together {
    std::shared_ptr<MeshStore> meshes;
    /// The first view's, while it is there.
    Ahead* ahead = nullptr;
    /// What every frame samples, one for all of them: the white texture a
    /// material sampling none samples, the black cube bound where there is no
    /// sky's picture, and the grading table that changes nothing.
    std::shared_ptr<const texture::Texture> white;
    std::shared_ptr<const texture::Texture> dark;
    std::shared_ptr<const texture::Texture> plain;
    /// What the views' next frame writes anew, as said before any share is
    /// given, and the frame that is; and their one share of what is left.
    std::uint64_t needed = 0;
    std::uint64_t plannedIn = 0;
    std::optional<render::UploadShare> share;
};

} // namespace rawframe::render_scene_gpu
