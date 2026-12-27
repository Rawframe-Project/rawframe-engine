#pragma once

// What a view's models are drawn with that is that view's own: its
// placements, its block, its sky's, its lights, their clusters, and its
// materials, as the shaders read them and as the open frame declared them.
// The view has one, and so has the mirror in it.

#include "blocks.h"
#include "meshes.h"
#include "models.h"
#include "panes.h"
#include "rawframe/cover_gpu/plan.h"
#include "rawframe/particles_gpu/particles.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/result/result.h"
#include "runs.h"

#include <array>
#include <cstdint>
#include <map>
#include <maul-rhi/frame.h>
#include <vector>

namespace rawframe::render_scene_gpu {

class ShadowPasses;

struct ViewBuffers {
    Placed placed;
    FrameBlock block;
    SkyBlock sky;
    std::vector<LightBlock> lights;
    /// Each cluster's first index and count, and the indices.
    std::vector<std::uint32_t> ranges;
    std::vector<std::uint32_t> indices;
    std::vector<render_scene::MaterialBlob> materials;
    /// The air the wind's sources move, behind the materials in their buffer.
    std::vector<render_scene::AirRow> moved;
    PaneSides sides;
    mrhiResourceId instances{};
    mrhiResourceId blockResource{};
    mrhiResourceId skyResource{};
    mrhiResourceId lightsResource{};
    mrhiResourceId rangesResource{};
    mrhiResourceId indicesResource{};
    mrhiResourceId materialsResource{};

    /// `frame`'s own, for a target of `width` by `height`: the draws whose
    /// mesh is `usable`, each other counted in `modelsLeftOut`; `anew` as
    /// `placeDraws` has it.
    void take(const render_scene::SceneFrame& frame,
              const std::map<std::uint64_t, const HeldMesh*>& usable,
              std::uint32_t width,
              std::uint32_t height,
              std::uint64_t& modelsLeftOut,
              std::span<const std::uint8_t> anew = {});

    /// The buffers declared for what was taken, what the upload pass writes
    /// added to `writes`. The blocks may still change until they are written.
    result::Status declare(mrhiDevice* native, std::vector<mrhiAccess>& writes);
    result::Status write(mrhiDevice* native, mrhiPassId upload) const;

    /// Tells its particles' sides of the panes (`paneSidesOf`); false where the
    /// panes' depth cannot be drawn yet, and until then all go over them. Where a
    /// pixel has more than one of `samples` none is told: those are the models'
    /// alone, and the panes are drawn among them.
    [[nodiscard]] bool part(const render_scene::SceneFrame& frame,
                            const std::map<std::uint64_t, const HeldMesh*>& usable,
                            const Pipelines& pipelines,
                            std::uint32_t samples,
                            bool decaled);

    /// The lamps as the particles take them, whose shadows `shadows` draws.
    [[nodiscard]] particles_gpu::Lamps particleLamps(const ShadowPasses& shadows) const noexcept;

    /// What any pass drawing these models reads of them, a shadow's too; and
    /// what the lit passes read besides.
    void drawnBy(std::vector<mrhiAccess>& reads) const;
    void litBy(std::vector<mrhiAccess>& reads) const;
    /// The World's wind, for the passes that place plants.
    [[nodiscard]] cover_gpu::Air air() const noexcept;

    [[nodiscard]] std::size_t materialsBytes() const noexcept {
        return (materials.size() * sizeof(render_scene::MaterialBlob)) + (moved.size() * sizeof(render_scene::AirRow));
    }

    /// Their slots of the scene's table.
    void bind(std::array<mrhiBinding, kTableSlots>& table) const noexcept;
};

} // namespace rawframe::render_scene_gpu
