#pragma once

#include "meshes.h"
#include "pipelines.h"
#include "rawframe/render/textures.h"
#include "rawframe/result/result.h"
#include "runs.h"
#include "skinning.h"
#include "timing.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <maul-rhi/encoder.h>
#include <maul-rhi/frame.h>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace rawframe::render_scene_gpu {

/// The slots of the scene's table, as the lit shaders read it.
inline constexpr std::size_t kTableSlots = 30;

/// What a frame's models' passes draw with: the pipelines, the meshes and
/// textures held, the frame's placements and their runs, and the scene's
/// table, every slot of it set but each run's textures.
struct Drawing {
    const Pipelines* pipelines = nullptr;
    const DeviceMeshes* held = nullptr;
    /// The posed models' vertices, which their runs read.
    const DeviceSkinning* skinning = nullptr;
    const render::DeviceTextures* textures = nullptr;
    mrhiResourceId instances{};
    const Placed* placed = nullptr;
    std::array<mrhiBinding, kTableSlots> table{};
    /// What a pane mirrors, for the translucent models; none for none.
    mrhiResourceId pane{};
};

/// A frame's models' passes: the prepass's depth, and each
/// point's surface beside it when a screen-space effect reads them;
/// the lit pass's light and motion over that depth, the sky where
/// none lies; and, multisampled, each target's many-sample twin, resolved
/// as its pass ends, the depth by a pass of its own.
class ModelPasses {
public:
    explicit ModelPasses(mrhiDevice* native) noexcept;

    /// What of a frame's models one sees through: whether any reaches what
    /// lies behind it, as water does, whether any other transmits, with the
    /// copy it reads halved into its levels when `blurred`, and whether any
    /// is translucent but those that reach behind.
    struct Seeing {
        bool waters = false;
        bool transmits = false;
        bool blurred = false;
        bool translucent = false;
        /// Whether something is drawn between the opaque models and the
        /// translucent, which then have a depth of their own for it and a pass
        /// that is added after it (`addPartedGlass`).
        bool parted = false;
    };

    /// The targets declared for a frame of `width` by `height`, taking
    /// `samples` a pixel, with surfaces when `surfaced` and the normals the
    /// materials bent when it also `bends`, and a copy of what lies behind
    /// the models one sees through.
    result::Status declare(std::uint32_t width,
                           std::uint32_t height,
                           std::uint32_t samples,
                           bool surfaced,
                           bool bends,
                           const Seeing& seeing);

    /// The prepass and the depth's resolve, the prepass reading `reads`.
    result::Status addPrepass(const std::vector<mrhiAccess>& reads);
    /// Where a model reaches what lies behind it: the opaque models' depth
    /// copied, then the depth and surfaces of those that reach, over it, for
    /// all that reads `depth`; what reads `solidDepth` alone stands before.
    result::Status addWaterPrepass(const std::vector<mrhiAccess>& reads);
    /// The lit pass, reading `reads`; where one sees through a model, split:
    /// the opaque models and the sky, a copy of their light, the models that
    /// reach behind them, reading it, another copy where one transmits, and
    /// the translucent models, reading that. Its picture holds nothing at first
    /// where it is `open`, no light and no cover.
    result::Status addLitPass(const std::vector<mrhiAccess>& reads, bool open = false);
    /// Where they are parted, else nothing: the nearest depth of the translucent
    /// models, before what reads it (`panes`); and, after the lit pass and what is
    /// drawn over it, the copy and the translucent models, reading `reads` as that
    /// pass does.
    result::Status addPanePrepass(const std::vector<mrhiAccess>& reads);
    result::Status addPartedGlass(const std::vector<mrhiAccess>& reads);

    /// The prepass recorded, the masked runs cut, and the depth
    /// resolved unless nothing reads it.
    result::Status recordPrepass(const Drawing& with);
    result::Status recordWaterPrepass(const Drawing& with);
    /// Each run of `placed` drawn from one side in all its passes: its own once
    /// the pipelines of every one are made, till then the engine's own fronts.
    /// Depth left by a back that no pass colors yet would stand black.
    void settleSides(Placed& placed, const Pipelines& pipelines, bool decaled) const;
    /// How many models of `placed` their own programs draw, told in
    /// `statistics`: those whose every pass that runs a material's code has its
    /// program's pipeline. The others wait, drawn by the engine's own.
    void countPrograms(const Placed& placed,
                       const Pipelines& pipelines,
                       bool decaled,
                       bool shadowed,
                       RendererStatistics& statistics) const;
    /// The lit pass recorded: the opaque runs, the masked, the sky with
    /// `sky`'s table, then the translucent over them, those that
    /// transmit reading the copy made between and its levels, each
    /// halved from the one before by the bloom's halving; by the
    /// twins that lay decals when `decaled`.
    result::Status recordLit(const Drawing& with, bool decaled, std::span<const mrhiBinding> sky);
    /// Those of parted ones.
    result::Status recordPanePrepass(const Drawing& with);
    result::Status recordPartedGlass(const Drawing& with, bool decaled);

    [[nodiscard]] mrhiResourceId scene() const noexcept;
    [[nodiscard]] mrhiResourceId motion() const noexcept;
    [[nodiscard]] mrhiResourceId depth() const noexcept;
    /// The opaque models' alone; `depth` where none reaches behind.
    [[nodiscard]] mrhiResourceId solidDepth() const noexcept;
    /// The translucent models' own, nought where none is; none unless parted.
    [[nodiscard]] mrhiResourceId panes() const noexcept;
    [[nodiscard]] mrhiResourceId surfaces() const noexcept;
    /// Beside the surfaces, the normals their materials bent.
    [[nodiscard]] mrhiResourceId bent() const noexcept;
    [[nodiscard]] std::uint32_t samples() const noexcept;
    [[nodiscard]] bool surfaced() const noexcept;

    /// What times its passes on the GPU, and the names of two of them.
    void timeBy(const PassTimer& timer, std::string_view depth = "depth", std::string_view lit = "lit") noexcept {
        timer_ = &timer;
        depthNamed_ = depth;
        litNamed_ = lit;
    }

private:
    /// What runs a material's program may draw are drawn as: their shade,
    /// and, lit, whether under decals.
    struct Shaded {
        Shade shade = Shade::Lit;
        bool decaled = false;
        /// Whether at one sample a pixel in a multisampled frame too.
        bool single = false;
    };

    /// Runs of models drawn in `pass` by `single`'s pipeline, or by
    /// `many`'s when multisampled, with `table`; a run whose material has its
    /// own program by that program's twin, and one of another side than its
    /// fronts by its side's, once they are made.
    result::Status drawRuns(const Drawing& with,
                            std::span<mrhiBinding> table,
                            mrhiPassId pass,
                            const Asked& single,
                            const Asked& many,
                            const Runs& runs,
                            Shaded shaded);
    [[nodiscard]] mrhiDepthTarget depthTarget() const noexcept;
    /// The light made so far copied into `behind_`, in `pass`.
    result::Status addBehindCopy(mrhiPassId& pass);
    result::Status recordBehindCopy(mrhiPassId pass);
    result::Status addGlass(const std::vector<mrhiAccess>& reads);
    result::Status recordGlass(const Drawing& with, bool decaled);
    /// The translucent models drawn over `behind_` or, where none of them reads
    /// it, in `pass`, which has begun.
    result::Status drawGlass(const Drawing& with, bool decaled, mrhiPassId pass);

    const PassTimer* timer_ = nullptr;
    std::string_view depthNamed_;
    std::string_view litNamed_;
    mrhiDevice* native_ = nullptr;
    std::uint32_t samples_ = 1;
    bool surfaced_ = false;
    bool bends_ = false;
    mrhiResourceId scene_{};
    mrhiResourceId motion_{};
    mrhiResourceId depth_{};
    mrhiResourceId solidDepth_{};
    mrhiResourceId panes_{};
    mrhiResourceId surfaces_{};
    mrhiResourceId bent_{};
    mrhiResourceId sampledScene_{};
    mrhiResourceId sampledMotion_{};
    mrhiResourceId sampledDepth_{};
    mrhiResourceId sampledSurfaces_{};
    mrhiResourceId sampledBent_{};
    mrhiPassId prepass_{};
    mrhiPassId resolve_{};
    mrhiPassId lit_{};
    Seeing seeing_;
    /// Where a model reaches behind it: the copies of the opaque models'
    /// depth and light, and its passes.
    mrhiPassId depthCopying_{};
    mrhiPassId waterPrepass_{};
    mrhiPassId panePrepass_{};
    mrhiPassId belowCopying_{};
    mrhiPassId water_{};
    /// The copy of what lies behind, the pass copying it for the models that
    /// transmit, and the translucent models' pass after.
    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;
    mrhiResourceId behind_{};
    mrhiPassId copying_{};
    mrhiPassId glass_{};
    /// The copy's levels, the first its own size, and the passes halving
    /// each into the next, which a rough model reads blurred.
    std::uint32_t behindLevels_ = 1;
    std::vector<mrhiPassId> halving_;
};

} // namespace rawframe::render_scene_gpu
