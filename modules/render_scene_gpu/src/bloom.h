#pragma once

#include "pipelines.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/result/result.h"
#include "timing.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <maul-rhi/frame.h>
#include <vector>

namespace rawframe::render_scene_gpu {

/// What the chain's first level reads (std140): how bright light must be to
/// spread, as the exposure scales it, nought for all.
struct GatherBlock {
    std::array<float, 4> threshold{};
};
static_assert(sizeof(GatherBlock) == 16, "the bloom's first shader reads its block as 16 bytes");

/// The bloom, when the view asks: the scene's light, after
/// the temporal slot, halved level by level into a chain (at most six, the
/// first at a quarter of the target's sides) by Jimenez's thirteen taps,
/// the first level through Karis's average; then each level doubled by a
/// tent and added to the one above, so the first holds every level's
/// light. The picture's pass mixes it with the scene's light before the
/// grade, or adds it where only light over a threshold is spread. Its levels
/// are the frame's own.
class BloomPass {
public:
    explicit BloomPass(mrhiDevice* native) noexcept;

    /// Joins the open frame if its view asks, for a target `width` by
    /// `height`: its levels declared.
    result::Status declare(const render_scene::SceneFrame& frame,
                           bool made,
                           std::uint32_t width,
                           std::uint32_t height,
                           std::vector<mrhiAccess>& writes);

    /// Its block, into the frame's `upload`.
    result::Status write(mrhiPassId upload);

    [[nodiscard]] bool enabled() const noexcept;
    /// The first level, holding every level's light, and how many there
    /// are.
    [[nodiscard]] mrhiResourceId spread() const noexcept;
    [[nodiscard]] std::size_t levels() const noexcept;

    /// Its passes, reading `scene`.
    result::Status addPasses(mrhiResourceId scene);

    /// Its passes recorded.
    result::Status record(const Pipelines& pipelines, mrhiResourceId scene);

    /// What times its passes on the GPU.
    void timeBy(const PassTimer& timer) noexcept {
        timer_ = &timer;
    }

private:
    const PassTimer* timer_ = nullptr;
    mrhiDevice* native_ = nullptr;
    bool enabled_ = false;
    GatherBlock block_;
    mrhiResourceId blockResource_{};
    std::vector<mrhiResourceId> levels_;
    /// Each halving, then each doubling, from the smallest level up.
    std::vector<mrhiPassId> down_;
    std::vector<mrhiPassId> up_;
};

} // namespace rawframe::render_scene_gpu
