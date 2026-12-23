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
};

/// A frame's models' passes: the prepass's depth, and each
/// point's surface beside it when a screen-space effect reads them;
/// the lit pass's light and motion over that depth, the sky where
/// none lies; and, multisampled, each target's many-sample twin, resolved
/// as its pass ends, the depth by a pass of its own.
class ModelPasses {
public:
    explicit ModelPasses(mrhiDevice* native) noexcept;

    /// The targets declared for a frame of `width` by `height`, taking
    /// `samples` a pixel, with surfaces when `surfaced` and the normals the
    /// materials bent when it also `bends`, and the copy of
    /// what the opaque models made when one of its models `transmits`,
    /// halved into its levels when `blurred`.
    result::Status declare(std::uint32_t width,
                           std::uint32_t height,
                           std::uint32_t samples,
                           bool surfaced,
                           bool bends,
                           bool transmits,
                           bool blurred);

    /// The prepass and the depth's resolve, the prepass reading `reads`.
    result::Status addPrepass(const std::vector<mrhiAccess>& reads);
    /// The lit pass, reading `reads`; where a model transmits, split in two
    /// about the copy of what the opaque models made, which the second,
    /// the translucent models', reads.
    result::Status addLitPass(const std::vector<mrhiAccess>& reads);

    /// The prepass recorded, the masked runs cut, and the depth
    /// resolved unless nothing reads it.
    result::Status recordPrepass(const Drawing& with);
    /// The lit pass recorded: the opaque runs, the masked, the sky with
    /// `sky`'s table, then the translucent over them, those that
    /// transmit reading the copy made between and its levels, each
    /// halved from the one before by the bloom's halving; by the
    /// twins that lay decals when `decaled`.
    result::Status recordLit(const Drawing& with, bool decaled, std::span<const mrhiBinding> sky);

    [[nodiscard]] mrhiResourceId scene() const noexcept;
    [[nodiscard]] mrhiResourceId motion() const noexcept;
    [[nodiscard]] mrhiResourceId depth() const noexcept;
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
    };

    /// Runs of models drawn in `pass` by `single`'s pipeline, or by
    /// `many`'s when multisampled, with `table`; `shaded`, a run whose
    /// material has its own program by that program's twin, once it is
    /// made.
    result::Status drawRuns(const Drawing& with,
                            std::span<mrhiBinding> table,
                            mrhiPassId pass,
                            const Asked& single,
                            const Asked& many,
                            const Runs& runs,
                            std::optional<Shaded> shaded = std::nullopt);
    [[nodiscard]] mrhiDepthTarget depthTarget() const noexcept;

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
    /// Where a model transmits: the copy of what the opaque models
    /// made, the pass copying it, and the translucent models' pass after.
    bool transmits_ = false;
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
