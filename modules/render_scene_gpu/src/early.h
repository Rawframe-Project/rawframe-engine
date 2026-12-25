#pragma once

// The scene's renderer made while the rest of the game is still read: what its
// materials' programs are drawn with takes seconds to compile the first time,
// and is known without a World.

#include "rawframe/composition/participant.h"
#include "rawframe/composition/registrar.h"
#include "rawframe/diagnostics/emitter.h"
#include "rawframe/render/device.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/render_scene_gpu/states.h"

#include <filesystem>
#include <memory>
#include <optional>

namespace rawframe::render_scene_gpu {

/// A renderer whose pipelines are being compiled, and the last run's states
/// that some of them were asked for by.
struct EarlyRenderer {
    std::unique_ptr<SceneRenderer> renderer;
    std::optional<PipelineStates> kept;
};

/// Holds it until the scene is there to be drawn.
class EarlyRenderers {
public:
    EarlyRenderers() = default;
    EarlyRenderers(const EarlyRenderers&) = delete;
    EarlyRenderers& operator=(const EarlyRenderers&) = delete;
    virtual ~EarlyRenderers() = default;

    /// The one made on `device`, no longer held here; none where none was, as
    /// in a game without materials.
    [[nodiscard]] virtual EarlyRenderer take(const render::Device& device) noexcept = 0;
};

inline constexpr composition::Capability<EarlyRenderers> kEarlyRenderers{"rawframe.render_scene_gpu.early_renderers"};

/// The effects the last run's views wanted, read from the file at `path`, asked
/// of `renderer` while the game loads. A file missing, or not their canonical
/// spelling (said so), asks for nothing.
[[nodiscard]] std::optional<PipelineStates>
prewarm(SceneRenderer& renderer, const std::filesystem::path& path, diagnostics::Emitter& emitter) noexcept;

void registerEarly(composition::ParticipantRegistrar& registrar) noexcept;

} // namespace rawframe::render_scene_gpu
