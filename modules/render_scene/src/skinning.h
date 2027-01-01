#pragma once

// Skinned models' palettes: for each joint of a skinned mesh, the
// matrix taking its vertices from the mesh's bind space to its entity's
// model space as the entity's pose has it, the joint's bone posed after
// its inverse bind.

#include "rawframe/animation/sample.h"
#include "rawframe/base/bits128.h"
#include "rawframe/mesh/mesh.h"
#include "rawframe/render_scene/scene.h"

#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace rawframe::render_scene {

/// Puts a posed model's palette `now` among the frame's `palette`, and
/// after it `before`, the frame before's, where it holds as many joints,
/// naming both on `draw`; false, putting nothing, past `room`
/// matrices.
bool paletteInto(std::span<const Matrix> now,
                 std::span<const Matrix> before,
                 std::size_t room,
                 std::vector<Matrix>& palette,
                 SceneDraw& draw);

class Skinning {
public:
    /// Whether every joint of a skin names one of `bones`: whether a pose of them
    /// poses it. `mesh` names the skin, so which bone each joint is is found once
    /// for a mesh and a skeleton's bones.
    bool fits(std::uint64_t mesh, std::span<const mesh::Joint> joints, std::span<const base::Bits128> bones) {
        return joinedTo(mesh, joints, bones) != nullptr;
    }
    /// Appends the skin's palette posed by `pose`, which stands and whose bones are
    /// `bones` in order, to `palette`; false, appending nothing, where it does not fit
    /// them or the pose is not of so many bones.
    bool pose(std::uint64_t mesh,
              std::span<const mesh::Joint> joints,
              std::span<const base::Bits128> bones,
              const animation::Pose& pose,
              std::vector<Matrix>& palette);

private:
    /// What a mesh's joints are on one skeleton.
    struct Joined {
        /// The bone each names, by its place; past them where it names none of them.
        std::vector<std::uint32_t> bones;
        /// The same for poses of the skeleton that one was last shown in.
        std::shared_ptr<const animation::Skin> skin;
    };
    /// Null where a joint names none of `bones`.
    Joined* joinedTo(std::uint64_t mesh, std::span<const mesh::Joint> joints, std::span<const base::Bits128> bones);

    /// By mesh and by the bones' list.
    std::map<std::pair<std::uint64_t, const base::Bits128*>, Joined> joints_;
};

} // namespace rawframe::render_scene
