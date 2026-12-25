#pragma once

#include "rawframe/render/device.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstdint>
#include <maul-rhi/frame.h>
#include <optional>

namespace rawframe::render_scene_gpu {

/// A frame's light read back from its scene target, when asked: a
/// pass after the models' copies the target out, and once the device has
/// finished the frame its half floats are taken, divided by the exposure
/// the frame was drawn at; and the solid depth beside it. A frame not submitted keeps the ask for the
/// next.
class LightCapturing {
public:
    explicit LightCapturing(render::Device& device) noexcept;

    void ask() noexcept;

    /// Joins the open frame if asked, reading `targets`, the scene and its
    /// depth, `width` by `height`, that show `frame`; targets past what the
    /// device reads back at once are not read, and the ask is refused.
    result::Status declare(const std::array<mrhiResourceId, 2>& targets,
                           std::uint32_t width,
                           std::uint32_t height,
                           const render_scene::SceneFrame& frame);

    /// Its pass recorded, if it joined.
    result::Status record();

    void ended(bool submitted) noexcept;

    /// The light read, once the device finished the frame; given once. An
    /// error, once too, for a light that will not come.
    [[nodiscard]] result::Result<std::optional<LightCapture>> taken();

private:
    render::Device* device_ = nullptr;
    bool asked_ = false;
    /// Why the last ask is not answered, until it is told.
    std::optional<result::Error> refused_;
    std::optional<mrhiPassId> pass_;
    /// The light's and the depth's.
    std::optional<std::array<mrhiRequestId, 2>> reading_;
    std::array<bool, 2> answered_{};
    /// A frame's targets and how they are read.
    struct Reading {
        std::array<mrhiResourceId, 2> targets{};
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        float exposure = 1;
        float near = 0;
    };
    /// The one being read, and the open frame's, which it becomes as that is
    /// submitted.
    Reading now_;
    Reading frame_;
};

} // namespace rawframe::render_scene_gpu
