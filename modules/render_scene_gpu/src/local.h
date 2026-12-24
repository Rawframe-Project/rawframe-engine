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

/// What its steps read (std140): how far dark places are lifted and bright
/// ones lowered.
struct LocalBlock {
    std::array<float, 4> pressed{};
};
static_assert(sizeof(LocalBlock) == 16, "the local exposure's shader reads its block as 16 bytes");

/// The local exposure, when the view asks: how many stops each place of the
/// picture is lifted or lowered, at a quarter of its sides, which the picture's
/// pass asks before it adds the bloom (`local.slang`). A pyramid of the light in stops
/// and of fifteen pressed pictures of it, a level built up from the next, then
/// the stops told along the light's own edges. Its levels are the frame's own.
class LocalExposurePass {
public:
    explicit LocalExposurePass(mrhiDevice* native) noexcept;

    /// Joins the open frame if its view asks, for a target `width` by
    /// `height`.
    result::Status declare(const render_scene::SceneFrame& frame,
                           bool made,
                           std::uint32_t width,
                           std::uint32_t height,
                           std::vector<mrhiAccess>& writes);
    result::Status write(mrhiPassId upload);

    [[nodiscard]] bool enabled() const noexcept;
    /// The stops, as a line over the light; none where the view asks none.
    [[nodiscard]] mrhiResourceId lifts() const noexcept;

    /// Its passes, reading the light `scene`.
    result::Status addPasses(mrhiResourceId scene);
    result::Status record(const Pipelines& pipelines);

    /// What times its passes on the GPU.
    void timeBy(const PassTimer& timer) noexcept {
        timer_ = &timer;
    }

private:
    /// A level: its light in stops with the three brightest of its pictures
    /// beside it, the others, four each, and what is built up of it.
    struct Level {
        mrhiResourceId stops{};
        std::array<mrhiResourceId, 3> pictures{};
        mrhiResourceId built{};
    };
    /// A step: what it draws with, and the pictures it reads by their slots.
    struct Step {
        const Asked Pipelines::* pipeline = nullptr;
        mrhiPassId pass{};
        std::array<mrhiResourceId, 9> reads{};
    };
    result::Status add(const Asked Pipelines::* pipeline,
                       const std::vector<mrhiResourceId>& reads,
                       const std::vector<mrhiResourceId>& into);

    const PassTimer* timer_ = nullptr;
    mrhiDevice* native_ = nullptr;
    LocalBlock block_;
    mrhiResourceId blockResource_{};
    mrhiResourceId lifts_{};
    std::vector<Level> levels_;
    std::vector<Step> steps_;
};

} // namespace rawframe::render_scene_gpu
