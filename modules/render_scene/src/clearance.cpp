#include "clearance.h"

#include "scene_state.h"

#include <algorithm>
#include <cmath>

namespace rawframe::render_scene {

namespace {

/// The widest sphere, and the farthest it goes, in meters.
constexpr float kWidest = 10;
constexpr float kFarthest = 1000;

using Place = std::array<double, 3>;

Place along(const Place& from, const std::array<float, 3>& toward, double share) noexcept {
    return {from[0] + (toward[0] * share), from[1] + (toward[1] * share), from[2] + (toward[2] * share)};
}

} // namespace

std::array<double, 3> Clearing::keep(const Clearance& asked,
                                     const physics3d::Pose3D& pose,
                                     const std::array<double, 3>& eye,
                                     const physics3d::StaticGeometrySource& among,
                                     float seconds) noexcept {
    const float kRadius = std::min(asked.radius, kWidest);
    const Place kFeet{pose.x, pose.y, pose.z};
    if (!(kRadius > 0) || !std::isfinite(asked.height) || !std::isfinite(kFeet[0] + kFeet[1] + kFeet[2])) {
        forget();
        return eye;
    }
    // Up first, so that it starts on the player's side of a low ceiling.
    const std::array<float, 3> kUp{0, std::clamp(asked.height, -kFarthest, kFarthest), 0};
    const Place kStart =
        kUp[1] != 0 ? along(kFeet, kUp, among.clearOf(kFeet, kRadius, kUp, asked.collisionClass)) : kFeet;
    const std::array<float, 3> kWay{static_cast<float>(eye[0] - kStart[0]),
                                    static_cast<float>(eye[1] - kStart[1]),
                                    static_cast<float>(eye[2] - kStart[2])};
    const double kLength = std::hypot(double{kWay[0]}, double{kWay[1]}, double{kWay[2]});
    if (!(kLength > 0 && kLength < kFarthest)) {
        forget();
        return eye;
    }
    double moved = 0;
    for (std::size_t axis = 0; axis < 3 && wanted_.has_value(); ++axis) {
        moved += (eye[axis] - (*wanted_)[axis]) * (eye[axis] - (*wanted_)[axis]);
    }
    if (!wanted_.has_value() || moved > kCutDistance * kCutDistance || !(asked.settle > 0)) {
        pulled_ = 0;
    }
    wanted_ = eye;
    // The three makes it nineteen twentieths in `settle` seconds.
    const double kLeft = pulled_ > 0 ? pulled_ * std::exp(-3.0 * std::max(seconds, 0.0F) / asked.settle) : 0;
    const double kHeld = kLength * (1 - among.clearOf(kStart, kRadius, kWay, asked.collisionClass));
    pulled_ = std::clamp(kLeft, kHeld, kLength);
    return pulled_ > 0 ? along(kStart, kWay, 1 - (pulled_ / kLength)) : eye;
}

} // namespace rawframe::render_scene
