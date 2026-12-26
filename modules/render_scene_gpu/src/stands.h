#pragma once

// The stands a frame shows, as the shared pass chooses their plants
// (cover_gpu): the views it chooses for, the camera's, the sun's cascades'
// and the mirror's, the meshes it draws, and each of its draws as a run of
// the models' passes, of the shadow map's, or of the mirror's.

#include "blocks.h"
#include "meshes.h"
#include "rawframe/cover_gpu/asked.h"
#include "rawframe/cover_gpu/stands.h"
#include "rawframe/render/device.h"
#include "rawframe/render/frame.h"
#include "rawframe/render/uploads.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/result/result.h"
#include "runs.h"

#include <cstdint>
#include <map>
#include <maul-rhi/frame.h>
#include <memory>
#include <vector>

namespace rawframe::render_scene_gpu {

class Stood {
public:
    [[nodiscard]] static result::Result<Stood> create(render::Device& device);

    /// What `frame` draws of the stands the device holds, in at most
    /// `mostPlants` in all its views.
    void plan(const render_scene::SceneFrame& frame, std::uint32_t mostPlants);
    /// The bytes the frame uploads for it, but for the plants.
    [[nodiscard]] std::uint64_t uploads() const noexcept {
        return cover_gpu::uploadedBy(plan_) + askedBytes();
    }
    /// The plants of `frame`'s stands brought to the device within `share`.
    result::Status hold(const render_scene::SceneFrame& frame, render::UploadShare& share);
    /// The meshes its draws need, each once.
    [[nodiscard]] std::vector<std::uint64_t> meshes() const;
    /// Its buffers declared, and its draws' runs, those whose mesh is
    /// `usable`, after `placed`'s own, the masked materials' among the
    /// masked, and each cascade's among its casters. Seen through `block`, at
    /// `width` by `height`.
    result::Status declare(const render_scene::SceneFrame& frame,
                           const std::map<std::uint64_t, const HeldMesh*>& usable,
                           const FrameBlock& block,
                           std::uint32_t width,
                           std::uint32_t height,
                           Placed& placed);
    /// Whether the cascades' plants are those a visible place asks for: they are
    /// chosen after the depth, and the sun's map is drawn after that.
    [[nodiscard]] bool asks() const noexcept {
        return asked_->enabled() && stands_->enabled();
    }
    /// The picture of `frame`'s mirror asks the view's maps too, where it has none
    /// of its own: it is seen through `block`, which has the maps' places about its
    /// eye.
    result::Status declareMirror(const render_scene::SceneFrame& frame,
                                 const FrameBlock& block,
                                 std::uint32_t width,
                                 std::uint32_t height);
    /// The asking of the view's `depth`, and of the mirror's where it asks, and what
    /// is chosen by it, added where the frame asks, and recorded.
    result::Status addAsked(render::Frame& open, mrhiResourceId depth, mrhiResourceId mirror);
    result::Status recordAsked();
    /// The draws' runs that the frame's mirror shows, and those that cast into
    /// its own shadow maps.
    [[nodiscard]] const MirroredPlants& mirrored() const noexcept {
        return mirrored_;
    }
    /// Its passes added, after the one writing `air`'s rows; what the models'
    /// passes read of it into `reads`.
    result::Status addPasses(render::Frame& open, const cover_gpu::Air& air, std::vector<mrhiAccess>& reads);
    result::Status record();
    /// The frame ended: what it uploaded counts only if it was submitted.
    void ended(bool submitted) noexcept;

    /// Whether plants of a stand it shows are yet to come to the device, or
    /// what chooses among them is yet to be made.
    [[nodiscard]] bool waits() const noexcept {
        return waits_ || stands_->waiting() || asked_->waiting();
    }
    /// Of the open frame: its draws, and the plants there was no room for.
    [[nodiscard]] std::uint64_t drawn() const noexcept {
        return drawn_;
    }
    [[nodiscard]] std::uint64_t leftOut() const noexcept {
        return plan_.leftOut;
    }

private:
    /// What a frame uploads for the asking.
    [[nodiscard]] std::uint64_t askedBytes() const noexcept;

    std::unique_ptr<cover_gpu::Stands> stands_;
    std::unique_ptr<cover_gpu::Asked> asked_;
    /// Whether the planned frame's depth, and its mirror's, hold all that reads its
    /// cascades, but for what the frame names beside it, and any plant may cast into
    /// them; and whether the mirror reads them, and in the open frame asks.
    bool askable_ = false;
    bool lent_ = false;
    bool mirrorAsks_ = false;
    cover_gpu::StandPlan plan_;
    /// What stands for a stand not yet all there.
    stand::Packed nothing_;
    /// The mirror's place among the plan's views, past them for none.
    std::uint32_t mirror_ = 0;
    MirroredPlants mirrored_;
    std::uint64_t drawn_ = 0;
    bool waits_ = false;
};

} // namespace rawframe::render_scene_gpu
