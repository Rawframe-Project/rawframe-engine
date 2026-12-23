#pragma once

// The scene's light captured for a tool: a frame drawn in place of
// the one the scene queued, and its light read back before the tonemapper.

#include "rawframe/composition/participant.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/result/result.h"

#include <optional>

namespace rawframe::render_scene_gpu {

/// How long a capture waits for a frame that lacks nothing: a device may
/// make its pipelines for a minute, with nothing kept from a run before.
inline constexpr execution::MonotonicDuration kMostCaptureWait = execution::MonotonicDuration::fromSeconds(120);

class SceneCaptures {
public:
    SceneCaptures() = default;
    SceneCaptures(const SceneCaptures&) = delete;
    SceneCaptures& operator=(const SceneCaptures&) = delete;
    virtual ~SceneCaptures() = default;

    /// Draws `frame` in place of the one the scene queues, from the next
    /// frame made until its light is captured, and reads its light back
    /// once a frame of it lacked nothing (`SceneRenderer::settled`).
    /// False while nothing is drawn, and while another is being captured.
    [[nodiscard]] virtual bool capture(render_scene::SceneFrame frame) = 0;
    /// The light captured, once the device finished its frame; given once.
    /// Never waits. Once, an error for a frame that still lacked something
    /// after `kMostCaptureWait`, or whose light could not be read: it is no
    /// longer captured.
    [[nodiscard]] virtual result::Result<std::optional<LightCapture>> captured() = 0;
};

inline constexpr composition::Capability<SceneCaptures> kSceneCaptures{"rawframe.render_scene_gpu.captures"};

} // namespace rawframe::render_scene_gpu
