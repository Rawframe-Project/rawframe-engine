#pragma once

// The models one sees through and the particles beside them: which of the two is
// drawn over the other.

#include "meshes.h"
#include "rawframe/particles_gpu/particles.h"
#include "rawframe/render_scene/scene.h"

#include <array>
#include <cstdint>
#include <map>
#include <maul-rhi/frame.h>
#include <optional>

namespace rawframe::render_scene_gpu {

/// On which side of the panes a frame's particles lie, a pane being any model
/// that light comes through but water. Told by boxes, so a side may be named
/// that has none.
struct PaneSides {
    /// Some lie past a pane, where it is seen: they are drawn before it.
    bool past = false;
    /// Where on the picture some may lie nearer than one: they are drawn after it.
    /// Least and most across, then up, each from -1 to 1 (least x, least y, most x,
    /// most y); none where none do.
    std::optional<std::array<float, 4>> nearer;
};

/// Of `frame`'s particles and its draws whose mesh is `usable`, by the view's
/// projection. None where a pixel has more than one of `samples`: those are the
/// models' alone, and the panes are drawn among them.
[[nodiscard]] PaneSides paneSidesOf(const render_scene::SceneFrame& frame,
                                    const std::map<std::uint64_t, const HeldMesh*>& usable,
                                    const std::array<float, 16>& viewProjection,
                                    std::uint32_t samples);

/// The panes as the particles take them, `depth` their own; none unless
/// something lies past one.
[[nodiscard]] std::optional<particles_gpu::Panes> particlePanesOf(const PaneSides& sides,
                                                                  mrhiResourceId depth) noexcept;

} // namespace rawframe::render_scene_gpu
