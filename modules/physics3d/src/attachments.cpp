// Where what is attached is, from its parent; and what lies between two poses.

#include "rawframe/physics3d/components.h"

#include <cmath>

namespace rawframe::physics3d {

namespace {

struct Quaternion {
    double x = 0;
    double y = 0;
    double z = 0;
    double w = 1;
};

/// Made unit, all noughts (or nothing to make unit) as none, as a pose's.
[[nodiscard]] Quaternion unit(float x, float y, float z, float w) noexcept {
    const double kLength = std::sqrt((double{x} * x) + (double{y} * y) + (double{z} * z) + (double{w} * w));
    if (!(kLength > 0) || !std::isfinite(kLength)) {
        return Quaternion{};
    }
    return Quaternion{x / kLength, y / kLength, z / kLength, w / kLength};
}

[[nodiscard]] Quaternion times(const Quaternion& a, const Quaternion& b) noexcept {
    return Quaternion{(a.w * b.x) + (a.x * b.w) + (a.y * b.z) - (a.z * b.y),
                      (a.w * b.y) - (a.x * b.z) + (a.y * b.w) + (a.z * b.x),
                      (a.w * b.z) + (a.x * b.y) - (a.y * b.x) + (a.z * b.w),
                      (a.w * b.w) - (a.x * b.x) - (a.y * b.y) - (a.z * b.z)};
}

} // namespace

Pose3D placed(const Pose3D& parent, const Attach3D& attach) noexcept {
    const Quaternion kParent = unit(parent.qx, parent.qy, parent.qz, parent.qw);
    // v + 2w (q x v) + 2 q x (q x v)
    const double kX = attach.x;
    const double kY = attach.y;
    const double kZ = attach.z;
    const double kCx = (kParent.y * kZ) - (kParent.z * kY);
    const double kCy = (kParent.z * kX) - (kParent.x * kZ);
    const double kCz = (kParent.x * kY) - (kParent.y * kX);
    const Quaternion kRotation = times(kParent, unit(attach.qx, attach.qy, attach.qz, attach.qw));
    return Pose3D{.x = parent.x + kX + (2 * kParent.w * kCx) + (2 * ((kParent.y * kCz) - (kParent.z * kCy))),
                  .y = parent.y + kY + (2 * kParent.w * kCy) + (2 * ((kParent.z * kCx) - (kParent.x * kCz))),
                  .z = parent.z + kZ + (2 * kParent.w * kCz) + (2 * ((kParent.x * kCy) - (kParent.y * kCx))),
                  .qx = static_cast<float>(kRotation.x),
                  .qy = static_cast<float>(kRotation.y),
                  .qz = static_cast<float>(kRotation.z),
                  .qw = static_cast<float>(kRotation.w)};
}

Pose3D blended(const Pose3D& from, const Pose3D& to, double along) noexcept {
    // Field by field, made unit when shown.
    const auto kBlend = [along](float one, float other) {
        return static_cast<float>(one + ((static_cast<double>(other) - one) * along));
    };
    return Pose3D{.x = from.x + ((to.x - from.x) * along),
                  .y = from.y + ((to.y - from.y) * along),
                  .z = from.z + ((to.z - from.z) * along),
                  .qx = kBlend(from.qx, to.qx),
                  .qy = kBlend(from.qy, to.qy),
                  .qz = kBlend(from.qz, to.qz),
                  .qw = kBlend(from.qw, to.qw)};
}

} // namespace rawframe::physics3d
