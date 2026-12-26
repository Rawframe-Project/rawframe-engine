#pragma once

#include "blocks.h"
#include "models.h"
#include "pipelines.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/result/result.h"
#include "tables.h"
#include "timing.h"

#include <array>
#include <cstdint>
#include <maul-rhi/frame.h>
#include <vector>

namespace rawframe::render_scene_gpu {

/// What the lamps' shades read (std140): the jittered view, from the eye-relative
/// World to clip space, and its inverse; the
/// clusters' grid and depths and the way ahead, as the frame's block has them;
/// and the frame's place in the noise with how much of it is new, one for all, and
/// one where the whole picture before is there to see by.
struct ShadeBlock {
    Matrix4 toClip{};
    Matrix4 toPoint{};
    std::array<float, 4> clusterGrid{};
    std::array<float, 4> clusterDepth{};
    std::array<float, 4> forward{};
    std::array<float, 4> state{};
};
static_assert(sizeof(ShadeBlock) == 192, "the shades' shader reads its block as 192 bytes");

/// The soft shadows of the lamps that have a size: what of all their light gets
/// past what stands before them, for each channel, at half the target's side. A
/// pixel asks two of its lamps, by lot and by what they give there, through
/// their squares of the shadow atlas, and for what is too small for those a few
/// texels' way along the depth picture; what it finds is smoothed over its like
/// neighbors and joined with the frames before, read where each place stood
/// then. How a place moves is told only as the models are drawn, after this, so
/// it is taken to go on as it went in the frame before. The picture joined
/// lasts from frame to frame, follows the target's size and is forgotten with
/// it.
class LampShades {
public:
    explicit LampShades(mrhiDevice* native) noexcept;
    LampShades(const LampShades&) = delete;
    LampShades& operator=(const LampShades&) = delete;
    ~LampShades();

    /// Whether `frame` has a lamp to shade softly: one with a size that casts, in
    /// a view that has soft shadows. Any other draws hard ones for it.
    [[nodiscard]] static bool wanted(const render_scene::SceneFrame& frame) noexcept;

    /// Joins the open frame if it is wanted and `made`, its pipelines and the
    /// prepass's surfaces are there, at `width` by `height`, seen through
    /// `block`'s view: its targets and block declared, and what the upload pass
    /// writes added to `writes`.
    result::Status declare(const render_scene::SceneFrame& frame,
                           bool made,
                           const FrameBlock& block,
                           std::uint32_t width,
                           std::uint32_t height,
                           std::vector<mrhiAccess>& writes);

    [[nodiscard]] bool enabled() const noexcept;
    /// What of the lamps' light is left at each point.
    [[nodiscard]] mrhiResourceId left() const noexcept;

    /// Its passes before the models, after the prepass that wrote `depth` and
    /// `surfaces`, with `lamps`, what reading the lamps, their squares and the
    /// exposure takes. `seen` is the whole picture before, none where there is
    /// none: lamps too faint beside it are not asked.
    result::Status
    addPasses(const std::vector<mrhiAccess>& lamps, mrhiResourceId depth, mrhiResourceId surfaces, mrhiResourceId seen);
    /// Its pass after them: `motion` kept for the next frame.
    result::Status addKeeping(mrhiResourceId motion);

    /// Its write, in the upload pass.
    result::Status write(mrhiPassId upload);

    /// Its passes recorded, with the scene's `table`; `none` stands in for a
    /// picture there is not.
    result::Status
    record(const Pipelines& pipelines, const std::array<mrhiBinding, kTableSlots>& table, mrhiResourceId none);
    result::Status recordKeeping(const Pipelines& pipelines, const std::array<mrhiBinding, kTableSlots>& table);

    /// The frame ended: what it joined is the next one's picture before only
    /// when it was submitted and had one.
    void ended(bool submitted) noexcept;

    /// What times its passes on the GPU.
    void timeBy(const PassTimer& timer) noexcept {
        timer_ = &timer;
    }

private:
    void drop() noexcept;
    result::Status sized(std::uint32_t width, std::uint32_t height);
    [[nodiscard]] bool joins() const noexcept;
    result::Status add(mrhiResourceId into, std::vector<mrhiAccess> reads, const char* name, mrhiPassId& pass);
    /// One of its passes drawn, reading `pictures` beside what all read.
    result::Status draw(mrhiPassId pass,
                        const Asked& pipeline,
                        const std::array<mrhiBinding, kTableSlots>& table,
                        const std::array<mrhiResourceId, 3>& pictures);

    const PassTimer* timer_ = nullptr;
    mrhiDevice* native_ = nullptr;
    /// The shades joined, two that take turns, and how far each place went.
    std::array<mrhiTextureId, 2> kept_{};
    mrhiTextureId motions_{};
    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;
    std::size_t last_ = 0;
    bool ready_ = false;
    std::uint32_t frames_ = 0;
    /// The open frame's.
    bool enabled_ = false;
    std::size_t writing_ = 0;
    ShadeBlock block_;
    std::vector<mrhiAccess> lamps_;
    mrhiResourceId blockResource_{};
    mrhiResourceId depth_{};
    mrhiResourceId surfaces_{};
    mrhiResourceId none_{};
    mrhiResourceId seen_{};
    mrhiResourceId found_{};
    mrhiResourceId even_{};
    mrhiResourceId joined_{};
    mrhiResourceId before_{};
    mrhiResourceId went_{};
    mrhiResourceId motion_{};
    mrhiPassId finding_{};
    mrhiPassId evening_{};
    mrhiPassId joining_{};
    mrhiPassId keeping_{};
};

} // namespace rawframe::render_scene_gpu
