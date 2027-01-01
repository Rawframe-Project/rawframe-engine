#pragma once

// A World's figures as a frame shows them, to be asked while the World goes on.
//
// The picture is made beside the World's next steps (`host.drawing_beside`), so
// drawing may ask the World for nothing. What the poses are made from is taken over
// as the World stands, which costs little, and the few that are drawn are posed
// where the picture is made.

#include "rawframe/world_animation/animation.h"

#include <cstdint>
#include <memory>

namespace rawframe::world_animation {

class Figures final : public ShownPoses {
public:
    Figures();
    ~Figures() override;
    Figures(Figures&&) noexcept;
    Figures& operator=(Figures&&) noexcept;

    /// Holds the figures `animation` plays, as it has them, in place of those it
    /// held. On the thread that steps the World, while nothing asks here. The poses
    /// made for an earlier frame of the same step are kept.
    void take(const AnimationQueries& animation);
    /// Holds none, as where the World shown now has no animation.
    void leave() noexcept;

    /// Made as it is first asked for, so from one thread at a time.
    [[nodiscard]] ShownPose shown(world::EntityHandle entity) const noexcept override;
    /// Between a pose it had and the one it comes to if nothing else moves it: its
    /// graph is played ahead, so it is drawn no later than the others, and a step that
    /// plays another thing than was foretold ends the way there. How far ahead goes by
    /// how evenly it last moved. Each figure has a beat of its own, so a crowd
    /// that comes into view is not posed on the same ticks ever after.
    [[nodiscard]] ShownPose nearly(world::EntityHandle entity, const Nearly& to) const noexcept override;
    [[nodiscard]] std::span<const base::Bits128> bones(world::EntityHandle entity) const noexcept override;

    /// What the entity plays, as the last step left it; null for one not played here.
    [[nodiscard]] const animation::GraphInstance* playing(world::EntityHandle entity) const noexcept;

    /// How many poses were made here.
    [[nodiscard]] std::uint64_t posesMade() const noexcept;

private:
    std::unique_ptr<FiguresState> state_;
};

} // namespace rawframe::world_animation
