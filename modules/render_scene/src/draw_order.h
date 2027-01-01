#pragma once

// The order a frame's draws are made in: the opaque by their material's program, so
// a device sets each once, then by its textures, so it binds each once; within one
// as they came. Then the translucent, farthest first, so each blends over what is
// behind it.

#include "rawframe/render_scene/scene.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace rawframe::render_scene {

class DrawOrder {
public:
    /// Takes in the materials at their places in `frame`, as they change: the draws of
    /// those that share a program and textures are not told apart.
    void rank(const SceneFrame& frame, const std::vector<bool>& translucent);

    /// Takes the materials' order from `other`, which has the same.
    void rankAs(const DrawOrder& other);

    /// Puts `draws` in order, and says how many translucent ones there are at the end.
    std::size_t sort(std::vector<SceneDraw>& draws);

private:
    /// Each material's place in the order; the last for every translucent one.
    std::vector<std::uint32_t> ranks_{0};
    std::uint32_t last_ = 1;
    /// How many draws come before each rank's, then where its next one goes.
    std::vector<std::uint32_t> places_;
    std::vector<SceneDraw> sorted_;
};

} // namespace rawframe::render_scene
