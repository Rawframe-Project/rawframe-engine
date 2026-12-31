#pragma once

// The models one sees through and the smoke behind them: which are drawn over it.

#include "rawframe/render_scene/scene.h"
#include "runs.h"

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

namespace rawframe::render_scene_gpu {

/// The most models one sees through that a frame tells apart, and the most it asks
/// about them, each a body of smoke, a puff, or a line beside a pane: under a
/// millisecond of a desktop's processor. A frame with more keeps the one order.
inline constexpr std::size_t kMostPanes = 512;
inline constexpr std::size_t kMostPanesAsked = std::size_t{1} << 17U;
/// How many seconds a pane stays under the smoke once some was before it or in it: the
/// least past puff of a plume is another many times a second.
inline constexpr float kPaneHeld = 1.0F / 3;

/// A view's panes: those drawn after its particles. A pane is any model that light
/// comes through but water, as its box lies.
///
/// It is drawn after them where some are seen through it and every one of those is past a
/// side of its box that the eye is not past: a window is flat, and its plane parts the two
/// for as long as it is. A pane that smoke goes through, or that has some before it, stays
/// as it was, and with it each farther one it is seen over, so that panes keep their order.
/// So does one that a line is seen over, which is drawn over panes.
class Panes {
public:
    /// Of each of `frame`'s draws, whether it is drawn after the particles; empty where
    /// none is. `viewProjection` is the view's own, unjittered: what is told from it may
    /// not change where nothing moves.
    [[nodiscard]] std::vector<std::uint8_t> overSmoke(const render_scene::SceneFrame& frame,
                                                      const std::map<std::uint64_t, const HeldMesh*>& usable,
                                                      const std::array<float, 16>& viewProjection);

private:
    struct Key {
        decltype(render_scene::SceneDraw::entity) entity;
        std::uint64_t mesh = 0;
        /// Not its indices, which change as the model is drawn in other pieces.
        std::uint32_t material = 0;

        friend auto operator<=>(const Key&, const Key&) = default;
    };

    /// The seconds each that stayed is still to stay.
    std::map<Key, float> held_;
    /// Those that all are, since a frame had more than are told apart.
    float allHeld_ = 0;
};

} // namespace rawframe::render_scene_gpu
