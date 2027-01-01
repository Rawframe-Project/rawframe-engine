#pragma once

#include "blocks.h"
#include "pipelines.h"
#include "rawframe/result/result.h"
#include "timing.h"

#include <cstdint>
#include <maul-rhi/frame.h>
#include <maul-rhi/resources.h>
#include <optional>
#include <vector>

namespace rawframe::render_scene_gpu {

/// What a camera shows of any graded light, by its grading table and its
/// tonemapper, as a volume of colors the picture's pass reads (`curve.slang`):
/// worked out on the GPU again only when the camera asks another or has a
/// table, so a picture costs the same by any curve. Kept over frames.
class Colors {
public:
    /// Texels a side, and those of a workgroup.
    static constexpr std::uint32_t kSide = 48;
    static constexpr std::uint32_t kGroup = 4;

    explicit Colors(mrhiDevice* native) noexcept;
    Colors(const Colors&) = delete;
    Colors& operator=(const Colors&) = delete;
    ~Colors();

    /// Joins the open frame, holding what `block` asks with the grading `table`.
    /// `blockResource` is where the frame writes `block` for the shaders.
    result::Status declare(const PictureBlock& block, mrhiResourceId blockResource, mrhiResourceId table);
    /// The volume joined to the open frame.
    [[nodiscard]] mrhiResourceId volume() const noexcept;

    /// Its pass, when it is worked out again.
    result::Status addPass();
    result::Status record(const Pipelines& pipelines);

    /// What times its pass on the GPU.
    void timeBy(const PassTimer& timer) noexcept {
        timer_ = &timer;
    }

    /// The frame ended: what it worked out is held only when it was submitted.
    void ended(bool submitted) noexcept;

private:
    const PassTimer* timer_ = nullptr;
    mrhiDevice* native_ = nullptr;
    mrhiTextureId texture_{};
    /// What the volume holds, nothing before it is worked out.
    std::optional<PictureBlock> held_;
    mrhiResourceId volume_{};
    mrhiResourceId block_{};
    mrhiResourceId table_{};
    std::optional<mrhiPassId> pass_;
    bool fills_ = false;
};

} // namespace rawframe::render_scene_gpu
