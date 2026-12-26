#include "rawframe/view/view.h"

#include "rawframe/view/preview.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace rawframe::view {

namespace {

using Vector = std::array<float, 3>;

Vector cross(const Vector& a, const Vector& b) noexcept {
    return {(a[1] * b[2]) - (a[2] * b[1]), (a[2] * b[0]) - (a[0] * b[2]), (a[0] * b[1]) - (a[1] * b[0])};
}

Vector normalized(const Vector& v) noexcept {
    const float kLength = std::sqrt((v[0] * v[0]) + (v[1] * v[1]) + (v[2] * v[2]));
    return kLength > 0 ? Vector{v[0] / kLength, v[1] / kLength, v[2] / kLength} : Vector{0, 0, 0};
}

bool sized(ViewSize size) noexcept {
    return std::isfinite(size.width) && std::isfinite(size.height) && size.width > 0 && size.height > 0;
}

/// A point as asked, none where a place too far off for its numbers left one
/// that is none.
std::expected<ViewPoint, Failure> told(const ViewPoint& point) noexcept {
    if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.depth)) {
        return std::unexpected{Failure::NotFinite};
    }
    return point;
}

/// A perspective view's failure before any point, if it has one.
std::expected<void, Failure> checked(const Perspective& view, ViewSize size) noexcept {
    if (!sized(size)) {
        return std::unexpected{Failure::NoViewSize};
    }
    const bool kFinite = std::ranges::all_of(view.eye,
                                             [](double value) {
                                                 return std::isfinite(value);
                                             }) &&
                         std::isfinite(view.yaw) && std::isfinite(view.pitch) && std::isfinite(view.roll) &&
                         std::isfinite(view.fovY) && std::isfinite(view.near);
    if (!kFinite) {
        return std::unexpected{Failure::NotFinite};
    }
    if (view.fovY <= 0 || view.fovY >= std::numbers::pi_v<float> || view.near <= 0) {
        return std::unexpected{Failure::SeesNothing};
    }
    return {};
}

std::expected<void, Failure> checked(const Orthographic& view, ViewSize size) noexcept {
    if (!sized(size)) {
        return std::unexpected{Failure::NoViewSize};
    }
    if (!std::isfinite(view.middle[0]) || !std::isfinite(view.middle[1]) || !std::isfinite(view.height)) {
        return std::unexpected{Failure::NotFinite};
    }
    if (view.height <= 0) {
        return std::unexpected{Failure::SeesNothing};
    }
    return {};
}

} // namespace

Axes axesOf(float yaw, float pitch, float roll) noexcept {
    constexpr float kSteepest = (std::numbers::pi_v<float> / 2) - 0.001F;
    const float kPitch = std::clamp(pitch, -kSteepest, kSteepest);
    const Vector kForward = {-std::sin(yaw) * std::cos(kPitch), std::sin(kPitch), -std::cos(yaw) * std::cos(kPitch)};
    const Vector kRight = normalized(cross(kForward, {0, 1, 0}));
    const Vector kUp = cross(kRight, kForward);
    if (roll == 0) {
        return {.right = kRight, .up = kUp, .forward = kForward};
    }
    const float kCos = std::cos(roll);
    const float kSin = std::sin(roll);
    const auto kTurned = [](const Vector& one, float share, const Vector& other, float rest) {
        return Vector{(one[0] * share) + (other[0] * rest),
                      (one[1] * share) + (other[1] * rest),
                      (one[2] * share) + (other[2] * rest)};
    };
    return {.right = kTurned(kRight, kCos, kUp, -kSin), .up = kTurned(kUp, kCos, kRight, kSin), .forward = kForward};
}

std::optional<Perspective>
lookingAt(const std::array<double, 3>& eye, const std::array<double, 3>& target, float fovY) noexcept {
    const double kX = target[0] - eye[0];
    const double kY = target[1] - eye[1];
    const double kZ = target[2] - eye[2];
    const double kAcross = std::hypot(kX, kZ);
    if (!std::isfinite(kAcross) || !std::isfinite(kY) || (kAcross == 0 && kY == 0) || !std::isfinite(fovY) ||
        !std::ranges::all_of(eye, [](double each) {
            return std::isfinite(each);
        })) {
        return std::nullopt;
    }
    // Forward is (-sin yaw cos pitch, sin pitch, -cos yaw cos pitch).
    return Perspective{.eye = eye,
                       .yaw = static_cast<float>(std::atan2(-kX, -kZ)),
                       .pitch = static_cast<float>(std::atan2(kY, kAcross)),
                       .fovY = fovY};
}

std::expected<Ray, Failure> pointToRay(const Perspective& view, ViewSize size, float x, float y) noexcept {
    if (auto kChecked = checked(view, size); !kChecked.has_value()) {
        return std::unexpected{kChecked.error()};
    }
    if (!std::isfinite(x) || !std::isfinite(y)) {
        return std::unexpected{Failure::NotFinite};
    }
    const auto [kRight, kUp, kForward] = axesOf(view.yaw, view.pitch, view.roll);
    const float kSlope = std::tan(view.fovY / 2);
    // The point on the plane one meter ahead, in the eye's axes.
    const float kAcross = ((2 * x / size.width) - 1) * kSlope * (size.width / size.height);
    const float kUpward = (1 - (2 * y / size.height)) * kSlope;
    Vector ahead{};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        ahead[axis] = (kRight[axis] * kAcross) + (kUp[axis] * kUpward) + kForward[axis];
    }
    // A point so far to a side that its direction has no length.
    Ray ray{.direction = normalized(ahead)};
    if (!std::ranges::all_of(ahead,
                             [](float value) {
                                 return std::isfinite(value);
                             }) ||
        ray.direction == Vector{0, 0, 0}) {
        return std::unexpected{Failure::NotFinite};
    }
    for (std::size_t axis = 0; axis < 3; ++axis) {
        ray.origin[axis] = view.eye[axis] + (static_cast<double>(ahead[axis]) * view.near);
    }
    return ray;
}

std::expected<ViewPoint, Failure>
worldToPoint(const Perspective& view, ViewSize size, const std::array<double, 3>& world) noexcept {
    if (auto kChecked = checked(view, size); !kChecked.has_value()) {
        return std::unexpected{kChecked.error()};
    }
    if (!std::ranges::all_of(world, [](double value) {
            return std::isfinite(value);
        })) {
        return std::unexpected{Failure::NotFinite};
    }
    const auto [kRight, kUp, kForward] = axesOf(view.yaw, view.pitch, view.roll);
    // Relative to the eye in doubles first, as the scene draws.
    const Vector kFrom = {static_cast<float>(world[0] - view.eye[0]),
                          static_cast<float>(world[1] - view.eye[1]),
                          static_cast<float>(world[2] - view.eye[2])};
    const auto kDot = [&kFrom](const Vector& axis) {
        return (kFrom[0] * axis[0]) + (kFrom[1] * axis[1]) + (kFrom[2] * axis[2]);
    };
    const float kDepth = kDot(kForward);
    if (kDepth <= view.near) {
        return std::unexpected{Failure::BehindNear};
    }
    const float kSlope = std::tan(view.fovY / 2);
    const float kAcross = kDot(kRight) / (kDepth * kSlope * (size.width / size.height));
    const float kUpward = kDot(kUp) / (kDepth * kSlope);
    return told({.x = (kAcross + 1) / 2 * size.width, .y = (1 - kUpward) / 2 * size.height, .depth = kDepth});
}

std::expected<std::array<double, 2>, Failure>
pointToWorld(const Orthographic& view, ViewSize size, float x, float y) noexcept {
    if (auto kChecked = checked(view, size); !kChecked.has_value()) {
        return std::unexpected{kChecked.error()};
    }
    if (!std::isfinite(x) || !std::isfinite(y)) {
        return std::unexpected{Failure::NotFinite};
    }
    const double kHalfHeight = view.height / 2.0;
    const double kHalfWidth = kHalfHeight * size.width / size.height;
    return std::array<double, 2>{view.middle[0] + (((2.0 * x / size.width) - 1) * kHalfWidth),
                                 view.middle[1] + ((1 - (2.0 * y / size.height)) * kHalfHeight)};
}

std::expected<ViewPoint, Failure>
worldToPoint(const Orthographic& view, ViewSize size, const std::array<double, 2>& world) noexcept {
    if (auto kChecked = checked(view, size); !kChecked.has_value()) {
        return std::unexpected{kChecked.error()};
    }
    if (!std::isfinite(world[0]) || !std::isfinite(world[1])) {
        return std::unexpected{Failure::NotFinite};
    }
    const double kHalfHeight = view.height / 2.0;
    const double kHalfWidth = kHalfHeight * size.width / size.height;
    return told({.x = static_cast<float>(((world[0] - view.middle[0]) / kHalfWidth + 1) / 2 * size.width),
                 .y = static_cast<float>((1 - ((world[1] - view.middle[1]) / kHalfHeight)) / 2 * size.height)});
}

std::optional<ViewMode> viewModeNamed(std::string_view name) noexcept {
    if (name == "lit") {
        return ViewMode::Lit;
    }
    if (name == "unlit") {
        return ViewMode::Unlit;
    }
    if (name == "normals") {
        return ViewMode::Normals;
    }
    return std::nullopt;
}

Region previewRegion(std::size_t count, std::size_t at) noexcept {
    if (count <= 1) {
        return Region{};
    }
    if (count == 2 || (count == 3 && at == 0)) {
        return Region{.left = at == 0 ? 0.0F : 0.5F, .top = 0, .width = 0.5F, .height = 1};
    }
    if (count == 3) {
        return Region{.left = 0.5F, .top = at == 1 ? 0.0F : 0.5F, .width = 0.5F, .height = 0.5F};
    }
    return Region{.left = at % 2 == 0 ? 0.0F : 0.5F, .top = at < 2 ? 0.0F : 0.5F, .width = 0.5F, .height = 0.5F};
}

std::optional<Overlay> overlayNamed(std::string_view name) noexcept {
    if (name == "colliders") {
        return Overlay::Colliders;
    }
    if (name == "lights") {
        return Overlay::Lights;
    }
    if (name == "grid") {
        return Overlay::Grid;
    }
    if (name == "ui") {
        return Overlay::Ui;
    }
    return std::nullopt;
}

} // namespace rawframe::view
