#pragma once

// What a device's views know of each other, each of which holds its own meshes
// and textures and draws into the one frame.
//
// Several together hold no more than a frame has room for, `kMostBuffersHeld`
// and `kMostTexturesHeld`, as a frame may draw all of it. One alone may hold
// more beside what it draws, which it loads ahead (ahead.h).

#include <cstddef>

namespace rawframe::render_scene_gpu {

inline constexpr std::size_t kMostBuffersHeld = 4096;
inline constexpr std::size_t kMostTexturesHeld = 4096;

/// The views there are, whether they draw or not, and what all of them hold.
struct Together {
    std::size_t views = 0;
    std::size_t buffers = 0;
    std::size_t textures = 0;
};

} // namespace rawframe::render_scene_gpu
