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
    /// is translucent but those that reach behind; and of those drawn after the
    /// particles, whether any is, and whether any transmits.
    struct Seeing {
        bool waters = false;
        bool transmits = false;
        bool blurred = false;
        bool translucent = false;
        bool overSmoke = false;
        bool overSmokeTransmits = false;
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
    /// After the particles, the panes over them, reading `reads` and, where one
    /// transmits, another copy of what lies behind, which has the particles in it.
    /// Only at one sample a pixel: the particles are in no other picture.
    result::Status addOverSmoke(const std::vector<mrhiAccess>& reads);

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
    result::Status recordOverSmoke(const Drawing& with, bool decaled);

    [[nodiscard]] mrhiResourceId scene() const noexcept;
    [[nodiscard]] mrhiResourceId motion() const noexcept;
    [[nodiscard]] mrhiResourceId depth() const noexcept;
    /// The opaque models' alone; `depth` where none reaches behind.
    [[nodiscard]] mrhiResourceId solidDepth() const noexcept;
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
    /// The passes of translucent models: the light made so far copied into `behind_`
    /// where one of them transmits, its levels halved each from the one before, which
    /// a rough model reads blurred, and the models over it.
    struct GlassPasses {
        mrhiPassId copying{};
        std::vector<mrhiPassId> halving;
        mrhiPassId drawing{};
    };
    /// A pass that draws over the lit picture, reading `reads`.
    [[nodiscard]] mrhiPassDef overLit(const std::vector<mrhiAccess>& reads) const noexcept;
    result::Status addGlass(const std::vector<mrhiAccess>& reads, bool transmits, const char* name, GlassPasses& into);
    /// Up to its models' pass, begun, whose `table` then reads the copy.
    result::Status
    beginGlass(const GlassPasses& passes, bool transmits, const Pipelines& pipelines, std::span<mrhiBinding> table);
    result::Status
    drawGlass(const Drawing& with, bool decaled, std::span<mrhiBinding> table, mrhiPassId pass, const Runs& runs);
    result::Status end(mrhiPassId pass);

    /// The light made so far copied into `behind_`, in `pass`.
    result::Status addBehindCopy(mrhiPassId& pass);
    result::Status recordBehindCopy(mrhiPassId pass);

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
    mrhiPassId belowCopying_{};
    mrhiPassId water_{};
    /// The copy of what lies behind, its levels, the first its own size, and the
    /// translucent models' passes, before the particles and after.
    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;
    mrhiResourceId behind_{};
    std::uint32_t behindLevels_ = 1;
    GlassPasses glass_;
    GlassPasses overSmoke_;
};

} // namespace rawframe::render_scene_gpu
