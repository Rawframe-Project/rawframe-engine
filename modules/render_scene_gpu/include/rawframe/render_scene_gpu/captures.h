#pragma once

// The scene's light captured for a tool: a frame drawn in place of
// the one the scene queued, and its light read back before the tonemapper.

#include "rawframe/composition/participant.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/result/result.h"
#include "rawframe/texture/texture.h"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>

namespace rawframe::render_scene_gpu {

/// How long a capture waits for a frame that lacks nothing: a device may
/// make its pipelines for a minute, with nothing kept from a run before.
inline constexpr execution::MonotonicDuration kMostCaptureWait = execution::MonotonicDuration::fromSeconds(120);

/// Pictures a capture's frame names that the game does not have, by the
/// identity the frame gives each.
using CapturePictures = std::map<std::uint64_t, std::shared_ptr<const texture::Texture>>;

class SceneCaptures {
public:
    SceneCaptures() = default;
    SceneCaptures(const SceneCaptures&) = delete;
    SceneCaptures& operator=(const SceneCaptures&) = delete;
    virtual ~SceneCaptures() = default;

    /// Draws `frame` in place of the one the scene queues, from the next
    /// frame made until its light is captured, and reads its light back
    /// once a frame of it lacked nothing (`SceneRenderer::settled`). A
    /// texture it names is `pictures`' where they have it, else the game's.
    /// False while nothing is drawn yet, and while another is being captured.
    [[nodiscard]] virtual bool capture(render_scene::SceneFrame frame, CapturePictures pictures = {}) = 0;
    /// The light captured, once the device finished its frame; given once.
    /// Never waits. Once, an error for a frame whose light will not come, and
    /// it is no longer captured: one that still lacked something after
    /// `kMostCaptureWait`, one too large to read back at once, one lost with
    /// the device, and any once the scene's drawing has failed for good.
    [[nodiscard]] virtual result::Result<std::optional<LightCapture>> captured() = 0;
};

inline constexpr composition::Capability<SceneCaptures> kSceneCaptures{"rawframe.render_scene_gpu.captures"};

} // namespace rawframe::render_scene_gpu
