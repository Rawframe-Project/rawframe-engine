#pragma once

// The stands a frame shows, as the shared pass chooses their plants
// (cover_gpu): the views it chooses for, the camera's, the sun's cascades'
// and the mirror's, the meshes it draws, and each of its draws as a run of
// the models' passes, of the shadow map's, or of the mirror's.

#include "meshes.h"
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
        return cover_gpu::uploadedBy(plan_);
    }
    /// The plants of `frame`'s stands brought to the device within `share`.
    result::Status hold(const render_scene::SceneFrame& frame, render::UploadShare& share);
    /// The meshes its draws need, each once.
    [[nodiscard]] std::vector<std::uint64_t> meshes() const;
    /// Its buffers declared, and its draws' runs, those whose mesh is
    /// `usable`, after `placed`'s own, the masked materials' among the
    /// masked, and each cascade's among its casters.
    result::Status declare(const render_scene::SceneFrame& frame,
                           const std::map<std::uint64_t, const HeldMesh*>& usable,
                           Placed& placed);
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
        return waits_ || stands_->waiting();
    }
    /// Of the open frame: its draws, and the plants there was no room for.
    [[nodiscard]] std::uint64_t drawn() const noexcept {
        return drawn_;
    }
    [[nodiscard]] std::uint64_t leftOut() const noexcept {
        return plan_.leftOut;
    }

private:
    std::unique_ptr<cover_gpu::Stands> stands_;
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
