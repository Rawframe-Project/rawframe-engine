#pragma once

#include "blocks.h"
#include "land.h"
#include "pipelines.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/result/result.h"
#include "timing.h"

#include <array>
#include <maul-rhi/frame.h>
#include <vector>

namespace rawframe::render_scene_gpu {

/// What the mist's pass reads (std140, `mist.slang`): the jittered view's inverse;
/// the sun's cascades, their far ends, how they are laid out and the eye's forward;
/// where the eye is on the land's map, and the sun's width with the meters between the
/// map's texels; the frame before's view and projection of this frame's places; where in
/// its cell each is asked, with one where that frame's volume holds; and the air.
struct MistBlock {
    Matrix4 toPoint{};
    std::array<Matrix4, 4> cascades{};
    std::array<float, 4> cascadeFar{};
    std::array<float, 4> shadow{};
    std::array<float, 4> forward{};
    std::array<float, 4> eye{};
    std::array<float, 4> land{};
    Matrix4 before{};
    std::array<float, 4> asked{};
    render::AirBlock air{};
};
static_assert(sizeof(MistBlock) == 3136, "the mist's shader reads its block as 3136 bytes");

/// The shade in the air: how much of what the air adds to the picture comes from where
/// the sun does not reach it, in a volume along the view, evened from frame to frame where
/// the view is antialiased over time. The passes that lay the air on take the sun's part of
/// that off again.
class MistPass {
public:
    explicit MistPass(mrhiDevice* native) noexcept;
    MistPass(const MistPass&) = delete;
    MistPass& operator=(const MistPass&) = delete;
    ~MistPass();

    /// Whether `frame` has air that a shadow may fall into.
    [[nodiscard]] static bool wanted(const render_scene::SceneFrame& frame) noexcept;

    /// Joins the open frame if it is wanted and `made`, its pipeline is made, seen
    /// through `block`'s view, whose air is told what light its shade has: its volumes
    /// imported, and its block declared and added to `writes`. The volume before is reused
    /// where `reused`, as the temporal pass does.
    result::Status declare(const render_scene::SceneFrame& frame,
                           bool made,
                           const LandShadow& land,
                           FrameBlock& block,
                           bool reused,
                           std::vector<mrhiAccess>& writes);

    [[nodiscard]] bool enabled() const noexcept;
    /// The volume gathered.
    [[nodiscard]] mrhiResourceId gathered() const noexcept;

    /// Its pass, after the sun's shadow maps. `none` stands in for a map of the land the
    /// frame has not.
    result::Status addPass(mrhiResourceId sunMap, const LandShadow& land, mrhiResourceId none);
    result::Status write(mrhiPassId upload);
    result::Status record(const Pipelines& pipelines);

    /// The frame ended: what it gathered is the next one's volume before only when it was
    /// submitted.
    void ended(bool submitted) noexcept;

    /// What times its pass on the GPU.
    void timeBy(const PassTimer& timer) noexcept {
        timer_ = &timer;
    }

private:
    const PassTimer* timer_ = nullptr;
    mrhiDevice* native_ = nullptr;
    bool enabled_ = false;
    MistBlock block_;
    mrhiResourceId blockResource_{};
    mrhiResourceId sunMap_{};
    mrhiResourceId reaches_{};
    /// The two volumes, which one was gathered into last, and whether it holds.
    std::array<mrhiTextureId, 2> volumes_{};
    std::size_t last_ = 0;
    bool ready_ = false;
    std::size_t writing_ = 0;
    mrhiResourceId gathered_{};
    mrhiResourceId before_{};
    mrhiPassId pass_{};
};

} // namespace rawframe::render_scene_gpu
