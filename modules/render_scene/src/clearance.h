#pragma once

// A camera kept out of what stands still (rawframe.model's Clearance): private
// to the module.

#include "rawframe/physics3d/components.h"
#include "rawframe/physics3d/physics.h"
#include "rawframe/render_scene/components.h"

#include <array>
#include <optional>

namespace rawframe::render_scene {

/// One view's clearance: in at once and out over time, so it is held from
/// frame to frame. Only what stands still counts: the client's physics has
/// what moves where it last heard of it or has predicted it, and the picture
/// shows it at another moment, so an eye held by that would shake.
class Clearing {
public:
    /// The eye, wanted at `eye` by a camera on an entity at `pose`, where
    /// `among` lets it be `seconds` after the last. Across a cut nothing is
    /// left of what held the eye before.
    [[nodiscard]] std::array<double, 3> keep(const Clearance& asked,
                                             const physics3d::Pose3D& pose,
                                             const std::array<double, 3>& eye,
                                             const physics3d::StaticGeometrySource& among,
                                             float seconds) noexcept;
    /// Nothing holds this view's eye.
    void forget() noexcept {
        *this = {};
    }

private:
    std::optional<std::array<double, 3>> wanted_;
    /// How far before the wanted eye the last one was, in meters.
    double pulled_ = 0;
};

} // namespace rawframe::render_scene
