// Where what is attached is, from its parent; and what lies between two poses.

#include "rawframe/physics2d/components.h"

#include <cmath>

namespace rawframe::physics2d {

namespace {

/// A rotation's cosine and sine made unit, all noughts (or nothing to make
/// unit) as none, as a pose's.
struct Turn {
    double c = 1;
    double s = 0;
};

[[nodiscard]] Turn unit(float c, float s) noexcept {
    const double kLength = std::sqrt((double{c} * c) + (double{s} * s));
    if (!(kLength > 0) || !std::isfinite(kLength)) {
        return Turn{};
    }
    return Turn{c / kLength, s / kLength};
}

} // namespace

Pose2D placed(const Pose2D& parent, const Attach2D& attach) noexcept {
    const Turn kParent = unit(parent.c, parent.s);
    const Turn kOwn = unit(attach.c, attach.s);
    return Pose2D{.x = parent.x + (kParent.c * attach.x) - (kParent.s * attach.y),
                  .y = parent.y + (kParent.s * attach.x) + (kParent.c * attach.y),
                  .c = static_cast<float>((kParent.c * kOwn.c) - (kParent.s * kOwn.s)),
                  .s = static_cast<float>((kParent.s * kOwn.c) + (kParent.c * kOwn.s))};
}

Pose2D blended(const Pose2D& from, const Pose2D& to, double along) noexcept {
    return Pose2D{.x = from.x + ((to.x - from.x) * along),
                  .y = from.y + ((to.y - from.y) * along),
                  .c = static_cast<float>(from.c + ((static_cast<double>(to.c) - from.c) * along)),
                  .s = static_cast<float>(from.s + ((static_cast<double>(to.s) - from.s) * along))};
}

} // namespace rawframe::physics2d
