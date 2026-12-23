#pragma once

// What a view loads ahead: the meshes and the textures that the World's models
// draw out of it, so that a cut finds them on the device. It records after
// every other recorder and asks the device what the frame has room for still,
// so no frame waits for it and none is lost for it.

#include "meshes.h"
#include "rawframe/render/frame.h"
#include "rawframe/render/textures.h"
#include "rawframe/render_scene_gpu/renderer.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <maul-rhi/encoder.h>
#include <maul-rhi/frame.h>
#include <optional>
#include <vector>

namespace rawframe::render_scene_gpu {

/// What of `scene`'s models in view, or out of it, the device `lacks`: the
/// largest first.
template <typename Lacks>
[[nodiscard]] std::vector<const render_scene::SceneNamed*>
lackingOf(const render_scene::SceneFrame& scene, bool seen, Lacks&& lacks) {
    std::vector<const render_scene::SceneNamed*> lacking;
    for (const render_scene::SceneNamed& kNamed : scene.named) {
        if (kNamed.seen == seen && lacks(kNamed)) {
            lacking.push_back(&kNamed);
        }
    }
    std::ranges::stable_sort(lacking, std::ranges::greater{}, [](const render_scene::SceneNamed* named) {
        return named->size;
    });
    return lacking;
}

/// Calls `each` with every texture `named`'s material samples that is not held
/// whole; whether there is one.
template <typename Each>
bool lackedTextures(const render_scene::SceneFrame& scene,
                    const render_scene::SceneNamed& named,
                    const render::DeviceTextures& textures,
                    Each&& each) {
    bool any = false;
    if (named.material < scene.textures.size()) {
        scene.textures[named.material].forEach([&](const render_scene::SceneTexture& texture) {
            if (!textures.holds(texture.id)) {
                any = true;
                each(texture.id);
            }
        });
    }
    return any;
}

class Ahead final : public render::FrameRecorder {
public:
    /// Uploads `most` bytes a frame at the most into `held` and `textures`,
    /// and counts in `statistics`; all of them outlive this.
    Ahead(mrhiDevice* native,
          DeviceMeshes& held,
          render::DeviceTextures& textures,
          RendererStatistics& statistics,
          std::uint64_t most) noexcept
        : native_(native), held_(&held), textures_(&textures), statistics_(&statistics), most_(most) {
    }

    /// The view declared `frame` in the open frame, and loads ahead for it.
    void loads(const render_scene::SceneFrame& frame, const MeshSource& meshes, const TextureSource& textures) {
        frame_ = &frame;
        meshes_ = &meshes;
        sampled_ = &textures;
    }

    void plan(render::UploadBudget& /*uploads*/) override {
        frame_ = nullptr;
    }
    result::Status declare(render::Frame& open) override;
    result::Status record(render::Frame& open) override;
    void ended(bool submitted) noexcept override;

private:
    /// Makes room for as many meshes and textures, where no model of the World
    /// names those that had it any more.
    void makeRoom(std::size_t meshes, std::size_t textures);

    mrhiDevice* native_ = nullptr;
    DeviceMeshes* held_ = nullptr;
    render::DeviceTextures* textures_ = nullptr;
    RendererStatistics* statistics_ = nullptr;
    std::uint64_t most_ = 0;
    const render_scene::SceneFrame* frame_ = nullptr;
    const MeshSource* meshes_ = nullptr;
    const TextureSource* sampled_ = nullptr;
    std::optional<mrhiPassId> pass_;
    bool written_ = false;
    bool noRoom_ = false;
    /// How many writes the frame before had room for still, once every other
    /// recorder had recorded: this one begins no more than those.
    std::uint64_t writesLeft_ = 0;
};

} // namespace rawframe::render_scene_gpu
