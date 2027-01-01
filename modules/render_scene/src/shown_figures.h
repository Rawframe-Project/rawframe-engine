#pragma once

// A World's figures as its pictures show them, with what hangs on them: the springs of a
// figure's graph, moved on from picture to picture. Every scene that shows the World asks
// the same one, so a mane hangs alike in both eyes and beside a split.

#include "rawframe/springs/springs.h"
#include "rawframe/world_animation/figures.h"

#include <map>
#include <memory>
#include <optional>

namespace rawframe::render_scene {

class ShownFigures final : public world_animation::ShownPoses {
public:
    /// The figures `animation` plays (`Figures::take`), for a picture of the World at
    /// `seconds` of its presented time.
    void take(const world_animation::AnimationQueries& animation, double seconds);
    /// Holds none.
    void leave() noexcept;

    [[nodiscard]] world_animation::ShownPose shown(world::EntityHandle entity) const noexcept override;
    [[nodiscard]] world_animation::ShownPose nearly(world::EntityHandle entity,
                                                    const world_animation::Nearly& to) const noexcept override;
    [[nodiscard]] std::span<const base::Bits128> bones(world::EntityHandle entity) const noexcept override;
    void hang(world::EntityHandle entity,
              const world_animation::Standing& standing,
              double weight,
              animation::Pose& shown) const override;

private:
    struct Hung {
        std::shared_ptr<const animation::Springs> springs;
        springs::Swing swing;
        /// When it was hung last, and how: the meshes of one figure, and every view of a
        /// picture, take it from here.
        std::optional<double> at;
        animation::Pose shown;
    };

    world_animation::Figures figures_;
    double now_ = 0;
    /// The springs of each graph, made ready as a figure first shows them; none for those
    /// that could not be.
    mutable std::map<std::shared_ptr<const animation::Springs>, std::shared_ptr<const springs::SpringSet>> sets_;
    mutable std::map<world::EntityHandle, Hung> hung_;
};

} // namespace rawframe::render_scene
