#pragma once

// What a view writes anew each frame, named before any drawer takes its
// share of the frame's uploads (`render::UploadBudget::needs`). All of it is
// counted here, in one place: a write added to a pass is added here too, and
// a frame that writes more than was named says so
// (`render::FramerStatistics::mostUnnamedBytes`), which the tests hold to
// nought.

#include "rawframe/render_scene/scene.h"

#include <cstdint>

namespace rawframe::render_scene_gpu {

/// The bytes `frame` writes into its buffers, whatever room there is, as the
/// device counts them, at most: a model not held yet is counted, and so is a
/// pass whose pipelines are not made.
[[nodiscard]] std::uint64_t writtenBytesOf(const render_scene::SceneFrame& frame) noexcept;

} // namespace rawframe::render_scene_gpu
