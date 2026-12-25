#include "clearance.h"

#include "scene_state.h"

#include <algorithm>
#include <cmath>

namespace rawframe::render_scene {

namespace {

/// The widest sphere, and the farthest it goes, in meters.
constexpr float kWidest = 10;
constexpr float kFarthest = 1000;
/// How far under a ceiling it stays, in meters.
constexpr float kSkin = 0.01F;

using Place = std::array<double, 3>;

Place along(const Place& from, const std::array<float, 3>& toward, double share) noexcept {
    return {from[0] + (toward[0] * share), from[1] + (toward[1] * share), from[2] + (toward[2] * share)};
}

Place above(const Place& at, float height) noexcept {
    return {at[0], at[1] + height, at[2]};
}

/// Where a sphere is that went from `pose` up by `height`, down for one below
/// nought, as far as it is let: up first, so that the way to the eye starts on
/// the player's side of a low ceiling.
Place startOf(const Place& pose,
              float radius,
              float height,
              const physics3d::StaticGeometrySource& among,
              std::uint64_t as) noexcept {
    if (height == 0) {
        return pose;
    }
    Place from = pose;
    float rest = height;
    float share = among.clearOf(from, radius, {0, rest, 0}, as);
    // The pose is an entity's feet, and the sphere stands in what is under
    // them: two radii up it is free of a slope of 60 degrees. Something thin
    // goes there first, from a little higher than the pose, which may have sunk
    // in: it does not pass a roof.
    const float kLift = std::min(2 * radius, height);
    const float kSunk = radius / 2;
    if (share <= 0 && kLift > kSunk && among.clearOf(above(pose, kSunk), radius / 8, {0, kLift - kSunk, 0}, as) >= 1) {
        from = above(pose, kLift);
        rest = height - kLift;
        share = rest > 0 ? among.clearOf(from, radius, {0, rest, 0}, as) : 1;
    }
    if (share >= 1) {
        return above(from, rest);
    }
    // Not quite to what stops it, or it would be held there at the start of its
    // way along it.
    const float kGone = std::max((std::abs(rest) * share) - kSkin, 0.0F);
    return above(from, std::copysign(kGone, rest));
}

} // namespace

std::array<double, 3> Clearing::keep(const Clearance& asked,
                                     const physics3d::Pose3D& pose,
                                     const std::array<double, 3>& eye,
                                     const physics3d::StaticGeometrySource& among,
                                     execution::MonotonicInstant now) noexcept {
    const float kRadius = std::min(asked.radius, kWidest);
    const Place kPose{pose.x, pose.y, pose.z};
    if (!(kRadius > 0) || !std::isfinite(asked.height) || !std::isfinite(kPose[0] + kPose[1] + kPose[2])) {
        forget();
        return eye;
    }
    const Place kStart =
        startOf(kPose, kRadius, std::clamp(asked.height, -kFarthest, kFarthest), among, asked.collisionClass);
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
    const double kSeconds = pulled_ > 0 ? static_cast<double>((now - asked_).nanoseconds) / 1e9 : 0;
    wanted_ = eye;
    asked_ = now;
    // The three makes it nineteen twentieths in `settle` seconds.
    const double kLeft = pulled_ > 0 ? pulled_ * std::exp(-3.0 * std::max(kSeconds, 0.0) / asked.settle) : 0;
    const double kHeld = kLength * (1 - among.clearOf(kStart, kRadius, kWay, asked.collisionClass));
    pulled_ = std::clamp(kLeft, kHeld, kLength);
    return pulled_ > 0 ? along(kStart, kWay, 1 - (pulled_ / kLength)) : eye;
}

} // namespace rawframe::render_scene
