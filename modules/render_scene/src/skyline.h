#pragma once

// The edge of what stands about the eye against the sky: a wood, a town, a
// hill. What is smooth in a room mirrors it past a window, where the room's
// own picture ends.

#include "rawframe/render_scene/scene.h"
#include "space.h"

#include <array>
#include <cstddef>
#include <span>
#include <vector>

namespace rawframe::render_scene {

/// Raises the edge by what stands about an eye. All of it goes on without steps
/// as the eye moves: a thing fades in from afar, and its sides over the way
/// beside it.
class Skyline {
public:
    /// The edge of a frame seen from `eye`, for `probes`' rooms. Without one near
    /// that has a picture there is nothing to ask, and nothing is raised.
    Skyline(std::vector<float>& rises, const std::array<double, 3>& eye, std::span<const ProbeInstance> probes);

    /// A thing about `center`, `radius` large, with the half axes `half`, all
    /// relative to the eye, of which it `fills` so much; none that is small from here, nor what a room with a
    /// picture is in or has in it.
    void stand(const Vector& center, float radius, const std::array<Vector, 3>& half, float fills) noexcept;
    /// The hills of `grounds`.
    void land(std::span<const SceneGround> grounds) noexcept;
    /// The plants of `stands`.
    void wood(std::span<const SceneStand> stands) noexcept;

private:
    /// The box of a room with a picture, relative to the eye.
    struct Room {
        Vector center{};
        std::array<Vector, 3> axes{};
        Vector half{};
    };

    /// By something whose top is `top` over the eye, `x` and `z` from it and
    /// `wide` to each side, as far as `share` says.
    void raise(float x, float top, float z, float wide, float share) noexcept;

    std::vector<float>* rises_ = nullptr;
    std::array<double, 3> eye_{};
    std::vector<Room> rooms_;
};

} // namespace rawframe::render_scene
