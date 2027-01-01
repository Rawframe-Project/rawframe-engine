#include "cascades.h"

#include "camera.h"

#include <algorithm>
#include <cmath>

namespace rawframe::render_scene {

void fitCascades(const ShadowSettings& settings,
                 const Vector& toSun,
                 const SceneCamera& camera,
                 const std::array<Vector, 3>& axes,
                 float half,
                 float aspect,
                 float near,
                 float ahead,
                 SceneShadows& shadows) {
    shadows.count = std::min<std::size_t>(settings.cascades, shadows.cascades.size());
    // A first cascade as long as the shadows reach leaves the others nothing.
    if (settings.first >= settings.distance) {
        shadows.count = std::min<std::size_t>(shadows.count, 1);
    }
    shadows.side = settings.side;
    shadows.distance = settings.distance;
    // The sun's axes: across its square, then along its light.
    const Vector kAlong = {-toSun[0], -toSun[1], -toSun[2]};
    const Vector kAcross = normalized(cross(kAlong, std::abs(kAlong[1]) < 0.99F ? Vector{0, 1, 0} : Vector{1, 0, 0}));
    const Vector kUpward = cross(kAcross, kAlong);
    const auto kDot = [](const Vector& left, const std::array<double, 3>& right) {
        return (left[0] * right[0]) + (left[1] * right[1]) + (left[2] * right[2]);
    };
    const auto kDotF = [](const Vector& left, const Vector& right) {
        return (left[0] * right[0]) + (left[1] * right[1]) + (left[2] * right[2]);
    };
    const Vector& kForward = axes[2];
    const float kTan = std::tan(half);
    float start = near;
    const std::size_t kAll = shadows.count;
    for (std::size_t at = 0; at < shadows.count; ++at) {
        const float kPart = static_cast<float>(at + 1) / static_cast<float>(kAll);
        const float kUniform = near + ((settings.distance - near) * kPart);
        const float kLogarithmic = near * std::pow(settings.distance / near, kPart);
        // From a first cascade the game asks for, each as many times longer.
        const float kAfter = kAll > 1 ? static_cast<float>(at) / static_cast<float>(kAll - 1) : 1;
        const float kAsked =
            settings.first > near
                ? settings.first * std::pow(settings.distance / settings.first, kAfter)
                : (settings.logarithmicBlend * kLogarithmic) + ((1 - settings.logarithmicBlend) * kUniform);
        // Never before the cascade's own start, where rounding may put it.
        const float kEnd = std::max(std::min(kAsked, ahead), start);
        if (kAsked >= ahead) {
            shadows.count = at + 1;
        }
        // The slice's bounding sphere: its center on the view's axis,
        // where it is nearest all eight corners.
        const float kNearHalf = start * kTan;
        const float kFarHalf = kEnd * kTan;
        const float kNearCorner = kNearHalf * kNearHalf * (1 + (aspect * aspect));
        const float kFarCorner = kFarHalf * kFarHalf * (1 + (aspect * aspect));
        const float kMiddle =
            kEnd > start
                ? std::clamp(
                      ((kEnd * kEnd) - (start * start) + kFarCorner - kNearCorner) / (2 * (kEnd - start)), start, kEnd)
                : kEnd;
        const float kRadiusRaw = std::sqrt(std::max(((kEnd - kMiddle) * (kEnd - kMiddle)) + kFarCorner,
                                                    ((kMiddle - start) * (kMiddle - start)) + kNearCorner));
        // Rounded up to a sixteenth of a meter, so it is the same frame
        // to frame.
        const float kRadius = std::ceil(kRadiusRaw * 16) / 16;
        const float kTexel = 2 * kRadius / static_cast<float>(settings.side);
        const Vector kCenter = {kForward[0] * kMiddle, kForward[1] * kMiddle, kForward[2] * kMiddle};
        // Snapped on the World's texels: the eye's place in the sun's
        // axes in doubles, the center's offset from it in floats.
        const double kEyeAcross = kDot(kAcross, camera.eye);
        const double kEyeUpward = kDot(kUpward, camera.eye);
        const double kWorldAcross = std::floor((kEyeAcross + kDotF(kAcross, kCenter)) / kTexel) * kTexel;
        const double kWorldUpward = std::floor((kEyeUpward + kDotF(kUpward, kCenter)) / kTexel) * kTexel;
        const auto kCenterAcross = static_cast<float>(kWorldAcross - kEyeAcross);
        const auto kCenterUpward = static_cast<float>(kWorldUpward - kEyeUpward);
        const float kCenterAlong = kDotF(kAlong, kCenter);
        // Depth one toward the sun, at the shadows' distance before the
        // sphere; nought behind it.
        const float kNearest = kCenterAlong - kRadius - settings.distance;
        const float kFarthest = kCenterAlong + kRadius;
        const float kDepth = kFarthest - kNearest;
        Matrix& matrix = shadows.cascades[at].viewProjection;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            matrix[(axis * 4) + 0] = kAcross[axis] / kRadius;
            matrix[(axis * 4) + 1] = kUpward[axis] / kRadius;
            matrix[(axis * 4) + 2] = -kAlong[axis] / kDepth;
            matrix[(axis * 4) + 3] = 0;
        }
        matrix[12] = -kCenterAcross / kRadius;
        matrix[13] = -kCenterUpward / kRadius;
        matrix[14] = kFarthest / kDepth;
        matrix[15] = 1;
        shadows.cascades[at].far = kEnd;
        shadows.cascades[at].texel = kTexel;
        start = kEnd;
    }
}

ShadowedSlice::ShadowedSlice(const Vector& toSun,
                             const SceneCamera& camera,
                             const std::array<double, 3>& eye,
                             float from,
                             float to,
                             float margin) noexcept
    : light_({-toSun[0], -toSun[1], -toSun[2]}), margin_(margin) {
    const std::array<Vector, 3> kAxes = axesOf(camera);
    const float kTall = std::tan(camera.fovY / 2);
    std::array<Vector, 6> edges = {kAxes[0], kAxes[1]};
    for (std::size_t corner = 0; corner < 4; ++corner) {
        const float kAcross = (corner % 2 == 0 ? -kTall : kTall) * camera.aspect;
        const float kUpward = corner < 2 ? -kTall : kTall;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const float kRay = kAxes[2][axis] + (kAxes[0][axis] * kAcross) + (kAxes[1][axis] * kUpward);
            const auto kFrom = static_cast<float>(camera.eye[axis] - eye[axis]);
            edges[2 + corner][axis] = kRay;
            corners_[corner][axis] = kFrom + (kRay * from);
            corners_[4 + corner][axis] = kFrom + (kRay * to);
        }
    }
    measure(edges);
}

ShadowedSlice::ShadowedSlice(const Vector& toSun, const Vector& least, const Vector& most, float margin) noexcept
    : light_({-toSun[0], -toSun[1], -toSun[2]}), margin_(margin) {
    for (std::size_t corner = 0; corner < corners_.size(); ++corner) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            corners_[corner][axis] = (corner >> axis) % 2 == 0 ? least[axis] : most[axis];
        }
    }
    // Its edges go three ways only; each stands for two.
    measure({Vector{1, 0, 0}, Vector{0, 1, 0}, Vector{0, 0, 1}, Vector{1, 0, 0}, Vector{0, 1, 0}, Vector{0, 0, 1}});
}

void ShadowedSlice::measure(const std::array<Vector, 6>& edges) noexcept {
    for (std::size_t at = 0; at < edges.size(); ++at) {
        ways_[at] = cross(light_, edges[at]);
        reach_[at] = reachAlong(ways_[at]);
    }
    last_ = reachAlong(light_)[1];
}

std::array<float, 2> ShadowedSlice::reachAlong(const Vector& way) const noexcept {
    float least = dotOf(way, corners_[0]);
    float most = least;
    for (const Vector& kCorner : corners_) {
        least = std::min(least, dotOf(way, kCorner));
        most = std::max(most, dotOf(way, kCorner));
    }
    return {least, most};
}

bool ShadowedSlice::shadowedBy(const ShadowCandidate& caster) const noexcept {
    const auto kParted = [&](const Vector& way, const std::array<float, 2>& reach) {
        const float kAt = dotOf(way, caster.center);
        if (kAt >= reach[0] && kAt <= reach[1]) {
            return false;
        }
        const float kReach = caster.along(way) + (margin_ * std::sqrt(dotOf(way, way)));
        return kAt - kReach > reach[1] || kAt + kReach < reach[0];
    };
    if (dotOf(light_, caster.center) - caster.along(light_) > last_ + margin_) {
        return false;
    }
    for (std::size_t at = 0; at < ways_.size(); ++at) {
        if (kParted(ways_[at], reach_[at])) {
            return false;
        }
    }
    return std::ranges::none_of(caster.half, [&](const Vector& half) {
        const Vector kWay = cross(light_, half);
        return kParted(kWay, reachAlong(kWay));
    });
}

bool ShadowedSlice::shadowedBy(const Vector& center, float radius) const noexcept {
    const float kReach = radius + margin_;
    if (dotOf(light_, center) - kReach > last_) {
        return false;
    }
    for (std::size_t at = 0; at < ways_.size(); ++at) {
        const float kAt = dotOf(ways_[at], center);
        const float kWide = kReach * std::sqrt(dotOf(ways_[at], ways_[at]));
        if (kAt - kWide > reach_[at][1] || kAt + kWide < reach_[at][0]) {
            return false;
        }
    }
    return true;
}

void castInto(const ShadowCascade& cascade,
              std::span<const ShadowedSlice> parts,
              const ShadowCandidate& candidate,
              std::size_t room,
              SceneShadows& shadows) {
    const Matrix& kSeen = cascade.viewProjection;
    // Whether what lies about `center`, `margin` along each axis of the square,
    // is past its sides or behind it.
    const auto kBeside = [&kSeen](const Vector& center, const auto& margin) {
        for (std::size_t row = 0; row < 3; ++row) {
            const Vector kWay = {kSeen[row], kSeen[4 + row], kSeen[8 + row]};
            const float kAt = dotOf(kWay, center) + kSeen[12 + row];
            const float kLeast = row == 2 ? 0.0F : -1.0F;
            // How far it reaches is asked only where its middle is not enough.
            if (kAt < kLeast || kAt > 1) {
                const float kMargin = margin(kWay);
                if (kAt < kLeast - kMargin || kAt > 1 + kMargin) {
                    return true;
                }
            }
        }
        return false;
    };
    if (kBeside(candidate.center,
                [&candidate](const Vector& way) {
                    return candidate.along(way);
                }) ||
        std::ranges::none_of(parts, [&candidate](const ShadowedSlice& part) {
            return part.shadowedBy(candidate);
        })) {
        return;
    }
    candidate.cast(
        [&cascade](const Vector& /*center*/, float /*radius*/) {
            return cascade.texel / 2;
        },
        [&](const Vector& center, float radius) {
            return kBeside(center,
                           [radius](const Vector& way) {
                               return radius * std::sqrt(dotOf(way, way));
                           }) ||
                   std::ranges::none_of(parts, [&](const ShadowedSlice& part) {
                       return part.shadowedBy(center, radius);
                   });
        },
        [&](const Range& range) {
            if (shadows.casters.size() >= room) {
                ++shadows.overLimit;
                return;
            }
            SceneDraw& caster = shadows.casters.emplace_back(*candidate.draw);
            caster.firstIndex = range.firstIndex;
            caster.indexCount = range.indexCount;
        });
}

} // namespace rawframe::render_scene
