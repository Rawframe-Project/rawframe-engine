#pragma once

#include "blocks.h"
#include "kept.h"
#include "meshes.h"
#include "pipelines.h"
#include "rawframe/render/textures.h"
#include "rawframe/result/result.h"
#include "runs.h"
#include "skinning.h"
#include "timing.h"

#include <array>
#include <cstdint>
#include <map>
#include <maul-rhi/encoder.h>
#include <maul-rhi/frame.h>
#include <span>
#include <string_view>
#include <vector>

namespace rawframe::render_scene_gpu {

/// A square of a shadow map: its view, where it lies, and its casters; and what
/// of a map that is not cleared lies under them.
struct Square {
    enum class Under : std::uint8_t {
        /// What the pass began with.
        Map,
        Nothing,
        Kept
    };

    mrhiResourceId view{};
    mrhiViewport viewport{};
    const Casters* casters = nullptr;
    Under under = Under::Map;
};

/// What a frame's shadow passes draw with: the device, its pipelines, the
/// meshes and textures held, and the frame's placements and materials.
struct Casting {
    mrhiDevice* native = nullptr;
    const Pipelines* pipelines = nullptr;
    const DeviceMeshes* held = nullptr;
    const DeviceSkinning* skinning = nullptr;
    const render::DeviceTextures* textures = nullptr;
    mrhiResourceId instances{};
    mrhiResourceId materials{};
    std::uint64_t materialsBytes = 0;
};

/// A shadow pass recorded: each square drawn from its view, its solid
/// casters in their runs, then its masked ones cut by their material's
/// texture; `kept` the map a square may begin with, or any depth the pass reads
/// where they only begin with nothing.
result::Status cast(const Casting& with, mrhiPassId pass, std::span<const Square> squares, mrhiResourceId kept = {});

/// A frame's shadow maps: the sun's, its cascades' squares
/// two by two, and the punctual lights' atlas, with the view each square
/// is drawn from, the squares as the lit shaders read them, and the two
/// passes drawing their casters.
class ShadowPasses {
public:
    /// The sun's map alone where not `lights`.
    explicit ShadowPasses(mrhiDevice* native, bool lights = true) noexcept;

    /// Whether the next frame's lamps' squares are kept from the one before, and
    /// if so what of them is drawn, by `looks` (`KeptSquares::plan`).
    void plan(const render_scene::SceneFrame& frame,
              const std::map<std::uint64_t, const HeldMesh*>& usable,
              std::span<const std::uint64_t> looks,
              bool keeps);
    /// Of each of them whether what stands still in it is drawn anew; none
    /// where nothing is kept.
    [[nodiscard]] std::span<const std::uint8_t> anew() const noexcept;

    /// The maps, views, and squares declared for `frame`, its cascades'
    /// views those `block` holds, with its eye and time; what the upload
    /// pass writes added to `writes`.
    result::Status
    declare(const render_scene::SceneFrame& frame, const FrameBlock& block, std::vector<mrhiAccess>& writes);

    /// The two passes, each reading `reads` (what drawing a model reads)
    /// and its own views; the sun's is `late` where its casters are chosen by
    /// what the view's depth holds: `addLate` adds it then.
    result::Status addPasses(const std::vector<mrhiAccess>& reads, bool late = false);
    /// The late sun's pass, whose map those read who come after it: added to
    /// `after`. Nothing where it was not late.
    result::Status addLate(const std::vector<mrhiAccess>& reads, std::vector<mrhiAccess>& after);

    /// Its writes, in the upload pass.
    result::Status write(mrhiPassId upload);

    /// Its passes recorded, the casters those `placed` holds.
    result::Status record(const Casting& with, const Placed& placed);
    result::Status recordLate(const Casting& with, const Placed& placed);

    /// The frame ended, submitted or not.
    void ended(bool submitted) noexcept;

    /// What the lit passes read of it, added to `reads`: the maps' depths,
    /// but for a late sun's, and the squares.
    void readBy(std::vector<mrhiAccess>& reads) const;

    [[nodiscard]] mrhiResourceId sunMap() const noexcept;
    [[nodiscard]] mrhiResourceId lightMap() const noexcept;
    [[nodiscard]] mrhiResourceId squares() const noexcept;
    [[nodiscard]] std::uint64_t squareBytes() const noexcept;

    /// What times its passes on the GPU, the sun's as `sun`.
    void timeBy(const PassTimer& timer, std::string_view sun = "sun shadows") noexcept {
        timer_ = &timer;
        sunName_ = sun;
    }

private:
    result::Status addSun(const std::vector<mrhiAccess>& reads);
    result::Status recordSun(const Casting& with, const Placed& placed);

    const PassTimer* timer_ = nullptr;
    std::string_view sunName_;
    mrhiDevice* native_ = nullptr;
    bool lights_ = true;
    /// The sun's map, its cascades' views and their blocks, a square's
    /// side, and its pass.
    mrhiResourceId sunMap_{};
    std::array<mrhiResourceId, 4> cascades_{};
    std::array<CasterBlock, 4> cascadeBlocks_{};
    std::size_t cascadeCount_ = 0;
    std::uint32_t side_ = 0;
    mrhiPassId sunPass_{};
    bool late_ = false;
    /// The punctual lights' atlas, its squares as the shaders read them,
    /// each square's view and where it lies, and its pass.
    mrhiResourceId lightMap_{};
    std::vector<SlotBlock> slots_;
    mrhiResourceId slotsResource_{};
    std::vector<CasterBlock> slotBlocks_;
    std::vector<mrhiResourceId> slotViews_;
    std::vector<mrhiViewport> slotViewports_;
    mrhiPassId lightPass_{};
    /// What is kept of them, and the pass that draws it, where it does.
    KeptSquares kept_;
    bool keeps_ = false;
    bool drawsStill_ = false;
    bool drawsShown_ = false;
    mrhiPassId stillPass_{};
};

} // namespace rawframe::render_scene_gpu
