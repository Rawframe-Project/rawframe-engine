#pragma once

// Which of a frame's mirrors the view sees, or soon may: asked of the view's own
// depth, and told some frames later to whom the frame says
// (`SceneFrame::mirrorsSeen`), so that one that nobody sees is not drawn.

#include "blocks.h"
#include "pipelines.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstdint>
#include <maul-rhi/frame.h>
#include <memory>
#include <optional>
#include <vector>

namespace rawframe::render_scene_gpu {

/// `Looking` in shaders/sight.slang (std140).
struct LookingBlock {
    struct Surface {
        std::array<float, 4> plane{};
        std::array<float, 4> middle{};
        std::array<float, 4> across{};
        std::array<float, 4> along{};
    };
    std::array<float, 16> toPoint{};
    std::array<float, 4> size{};
    std::array<Surface, render_scene::kMostMirrorsAsked> surfaces{};
};
static_assert(sizeof(LookingBlock) == 592, "sight.slang reads its view as 592 bytes");

/// Nothing in the frame waits for the answer. A mirror that had to wait for it
/// would wait for the view's depth, and the lit pass for the mirror: ten passes
/// in a row that a tiling device runs beside others.
class MirrorSight {
public:
    explicit MirrorSight(mrhiDevice* native) noexcept : native_(native) {
    }

    /// Joins the open frame if `frame` asks and its pipeline is `made`. `view`
    /// is the view's block, for a target of `width` by `height`. What the
    /// upload pass writes is added to `writes`.
    result::Status declare(const render_scene::SceneFrame& frame,
                           bool made,
                           const FrameBlock& view,
                           std::uint32_t width,
                           std::uint32_t height,
                           std::vector<mrhiAccess>& writes);
    /// Its pass, after what makes `depth`, the waters' in it; `open` tells what
    /// it finds.
    result::Status addPass(render::Frame& open, mrhiResourceId depth);
    result::Status write(mrhiPassId upload) const;
    result::Status record(const Pipelines& pipelines) const;

private:
    mrhiDevice* native_ = nullptr;
    bool enabled_ = false;
    LookingBlock block_;
    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;
    std::shared_ptr<std::optional<std::uint32_t>> into_;
    mrhiResourceId depth_{};
    mrhiResourceId blockResource_{};
    mrhiResourceId seenResource_{};
    mrhiPassId look_{};
};

} // namespace rawframe::render_scene_gpu
