#pragma once

// What a game's frames asked of the scene renderer's pipelines in one run,
// kept so the next run asks for them as the renderer is made, while the
// game loads, rather than on the frame that first wants each: the optional
// effects a view wanted, and the samples a pixel its multisampled passes
// took. Written as text in one canonical spelling:
//
//     pipeline_states 1
//     effects occlusion bloom fxaa
//     samples 4
//
// The effects in the renderer's order, each once, after one space each
// (`effects` alone for none): surfaces, occlusion, reflections,
// motion_blur, depth_of_field, bloom, fxaa, contact_shadows, decals,
// probes, multisampled, post_process, skinning, overlay, skies, places,
// multisampled_mirror, local_exposure, land, lamp_shades, mirror_sight,
// kept_shadows, clear_sky. The samples are 0, 2, 4 or 8, and multisampled is named exactly when they are not 0. Read
// from a file, so refused unless whole and at most `kMostPipelineStatesBytes`.

#include "rawframe/result/result.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace rawframe::render_scene_gpu {

struct PipelineStates {
    /// Bit n for the renderer's effect n, in the order above.
    std::uint32_t effects = 0;
    /// The samples a pixel the multisampled passes take; 0 for none.
    std::uint32_t samples = 0;

    friend bool operator==(const PipelineStates&, const PipelineStates&) = default;
};

inline constexpr std::size_t kMostPipelineStatesBytes = 1024;

/// `states` in the canonical spelling; bits past the last effect are
/// left out.
[[nodiscard]] std::string writePipelineStates(const PipelineStates& states);

/// The states `text` holds, which must be the canonical spelling of some;
/// an `InvalidArgument` error naming what is wrong otherwise.
[[nodiscard]] result::Result<PipelineStates> readPipelineStates(std::string_view text);

} // namespace rawframe::render_scene_gpu
