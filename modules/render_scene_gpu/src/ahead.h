#pragma once

// What is loaded ahead: the meshes and the textures that the Worlds' models draw
// out of every view, so that a cut finds them on the device. It records after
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
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace rawframe::render_scene_gpu {

class Ahead final : public render::FrameRecorder {
public:
    /// Uploads `most` bytes a frame at the most into what `store` and
    /// `textures` hold, and counts in `statistics`, which outlives this.
    Ahead(mrhiDevice* native,
          std::shared_ptr<MeshStore> store,
          const render::DeviceTextures& textures,
          RendererStatistics& statistics,
          std::uint64_t most)
        : native_(native), held_(native, std::move(store), 0), textures_(textures.sharing()), statistics_(&statistics),
          most_(most) {
    }

    /// A view declared `frame` in the open frame: what its World's models draw
    /// out of it is loaded ahead. All it names outlives the frame.
    void loads(const render_scene::SceneFrame& frame, const MeshSource& meshes, const TextureSource& textures) {
        views_.push_back({.frame = &frame, .meshes = &meshes, .sampled = &textures});
    }

    void plan(render::UploadBudget& /*uploads*/, std::uint32_t /*height*/) override {
        views_.clear();
        // What the views to come were to draw a frame ago goes last.
        held_.keep(comingMeshes_);
        textures_->keep(comingTextures_);
    }
    result::Status declare(render::Frame& open) override;
    result::Status record(render::Frame& open) override;
    void ended(bool submitted) noexcept override;

private:
    struct View {
        const render_scene::SceneFrame* frame = nullptr;
        const MeshSource* meshes = nullptr;
        const TextureSource* sampled = nullptr;
    };
    /// What a view's World names, and is not there; or the picture of a room that a
    /// view to come would show, for which nothing is `named`.
    struct Lacking {
        const View* view = nullptr;
        const render_scene::SceneNamed* named = nullptr;
        std::uint64_t room = 0;
    };

    /// Calls `each` with every texture `named`'s material samples.
    template <typename Each>
    static void forTextures(const View& view, const render_scene::SceneNamed& named, Each&& each) {
        if (named.material < view.frame->textures.size()) {
            view.frame->textures[named.material].forEach([&each](const render_scene::SceneTexture& texture) {
                each(texture.id);
            });
        }
    }
    /// What the views lack, the largest first, and room made for it.
    [[nodiscard]] std::vector<Lacking> lacking();
    struct Places {
        std::size_t meshes = 0;
        std::size_t textures = 0;
    };
    /// Makes room for `all` that is lacking, where no model of any World names
    /// those that had it any more; and for what the views to come lack and
    /// could be held, also where others are held that no view draws, or drew
    /// before it rests, or is to draw.
    void makeRoom(const Places& all, const Places& coming);

    mrhiDevice* native_ = nullptr;
    DeviceMeshes held_;
    std::unique_ptr<render::DeviceTextures> textures_;
    RendererStatistics* statistics_ = nullptr;
    std::uint64_t most_ = 0;
    std::vector<View> views_;
    /// All that the views to come are to draw, held or not.
    std::vector<std::uint64_t> comingMeshes_;
    std::vector<std::uint64_t> comingTextures_;
    /// The last frame in which the device had no memory for one of them, though
    /// there was a place; none once one of them was loaded after it. Others
    /// are let go for none again for some seconds.
    std::optional<std::uint64_t> refusedIn_;
    std::optional<render::UploadShare> share_;
    std::optional<mrhiPassId> pass_;
    bool written_ = false;
    bool noRoom_ = false;
    /// How many writes the frame before had room for still, once every other
    /// recorder had recorded: this one begins no more than those.
    std::uint64_t writesLeft_ = 0;
};

} // namespace rawframe::render_scene_gpu
