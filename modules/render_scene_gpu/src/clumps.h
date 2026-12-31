#pragma once

// The covers a frame shows, as the shared pass grows them (cover_gpu): the
// grounds and the view it reads, what it samples and the meshes it draws,
// and each of its draws as a run of the models' passes.

#include "meshes.h"
#include "rawframe/cover_gpu/covers.h"
#include "rawframe/render/device.h"
#include "rawframe/render/frame.h"
#include "rawframe/render/textures.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/result/result.h"
#include "runs.h"

#include <cstdint>
#include <map>
#include <maul-rhi/frame.h>
#include <memory>
#include <vector>

namespace rawframe::render_scene_gpu {

/// What `matrix`, from the eye (its columns one after another), has within
/// its sides and past the plane of its row `behind`, from `eye`.
[[nodiscard]] cover_gpu::View
viewThrough(const std::array<float, 16>& matrix, const std::array<double, 3>& eye, std::size_t behind) noexcept;

/// The view as `frame` sees it: the sides of it, and what is behind the eye.
[[nodiscard]] cover_gpu::View coverViewOf(const render_scene::SceneFrame& frame) noexcept;

class Clumps {
public:
    [[nodiscard]] static result::Result<Clumps> create(render::Device& device);

    /// What a frame grows, and on which of its grounds.
    struct Planned {
        cover_gpu::Plan plan;
        std::vector<const render_scene::SceneGround*> grounds;
        std::uint64_t groundsLeftOut = 0;
    };
    /// What `frame` grows, on at most `mostGrounds`, the nearest, and in at
    /// most `mostClumps`. Nothing of the frame before is touched, which may
    /// still be on its way to the device.
    [[nodiscard]] Planned
    planned(const render_scene::SceneFrame& frame, std::uint32_t mostGrounds, std::uint32_t mostClumps);
    /// The next frame's from here on.
    void take(Planned planned);
    /// The bytes the frame uploads for it.
    [[nodiscard]] std::uint64_t uploads() const noexcept {
        return cover_gpu::uploadedBy(plan_);
    }
    /// The meshes its draws need, each once.
    [[nodiscard]] std::vector<std::uint64_t> meshes() const;
    /// The textures of the grounds it grows on, some twice.
    [[nodiscard]] std::vector<std::uint64_t> textures() const;
    /// Chooses the textures of the grounds it grows on, given by `given`.
    void choose(render::DeviceTextures& textures, const TextureSource& given);
    /// Its buffers declared, where it grows anything on a ground whose
    /// textures the device holds; and its draws' runs, those whose mesh is
    /// `usable`, after `placed`'s own, the masked materials' among the
    /// masked.
    result::Status declare(const render_scene::SceneFrame& frame,
                           const std::map<std::uint64_t, const HeldMesh*>& usable,
                           Placed& placed);
    /// Its passes added, after the one writing `textures` and `air`'s rows;
    /// what the models' passes read of it into `reads`.
    result::Status addPasses(render::Frame& open,
                             const render::DeviceTextures& textures,
                             const cover_gpu::Air& air,
                             std::vector<mrhiAccess>& reads);
    result::Status record();
    /// Whether the open frame goes without it only until its pipelines are
    /// made.
    [[nodiscard]] bool waiting() const noexcept {
        return covers_->waiting();
    }

    /// Of the open frame: its draws, the clumps there was no room for, and
    /// the grounds in reach past the limit.
    [[nodiscard]] std::uint64_t drawn() const noexcept {
        return drawn_;
    }
    [[nodiscard]] std::uint64_t leftOut() const noexcept {
        return plan_.leftOut;
    }
    [[nodiscard]] std::uint64_t groundsLeftOut() const noexcept {
        return groundsLeftOut_;
    }

private:
    std::unique_ptr<cover_gpu::Covers> covers_;
    cover_gpu::Plan plan_;
    /// What the last plans found of the grounds in reach, held so that none of
    /// them ends while it is known by its place in memory.
    cover_gpu::BlockGrounds kept_;
    std::vector<std::shared_ptr<const terrain::Ground>> held_;
    /// The frame's grounds, by place, and whether each is grown on this
    /// frame with its textures held.
    std::vector<const render_scene::SceneGround*> grounds_;
    std::vector<std::uint8_t> usable_;
    std::uint64_t drawn_ = 0;
    std::uint64_t groundsLeftOut_ = 0;
};

} // namespace rawframe::render_scene_gpu
