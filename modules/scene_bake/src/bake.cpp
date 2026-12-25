#include "rawframe/scene_bake/bake.h"

#include "rawframe/base/elementary.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <tuple>
#include <vector>

namespace rawframe::scene_bake {

namespace {

/// A quarter turn and a little: the faces overlap, so a direction on the
/// edge between two is seen whole by the one it is most ahead of.
constexpr float kQuarterAndMore = (std::numbers::pi_v<float> / 2) * 1.1F;

/// `matrix` times a direction (w nought), x, y, and w; column-major.
std::array<double, 3> directed(const render_scene::Matrix& matrix, const std::array<double, 3>& direction) noexcept {
    std::array<double, 4> out{};
    for (std::size_t row = 0; row < 4; ++row) {
        for (std::size_t column = 0; column < 3; ++column) {
            out[row] += static_cast<double>(matrix[(column * 4) + row]) * direction[column];
        }
    }
    return {out[0], out[1], out[3]};
}

render_scene::Matrix product(const render_scene::Matrix& left, const render_scene::Matrix& right) noexcept {
    render_scene::Matrix made{};
    for (std::size_t column = 0; column < 4; ++column) {
        for (std::size_t row = 0; row < 4; ++row) {
            float sum = 0;
            for (std::size_t inner = 0; inner < 4; ++inner) {
                sum += left[(inner * 4) + row] * right[(column * 4) + inner];
            }
            made[(column * 4) + row] = sum;
        }
    }
    return made;
}

} // namespace

std::array<render_scene::SceneCamera, 6>
faceCameras(const std::array<double, 3>& eye, float aspect, float exposure) noexcept {
    constexpr float kQuarter = std::numbers::pi_v<float> / 2;
    // Yaw nought looks along -Z and a quarter turn less along +X; pitch
    // looks up.
    constexpr std::array<std::array<float, 2>, 6> kWays = {
        {{-kQuarter, 0}, {kQuarter, 0}, {0, kQuarter}, {0, -kQuarter}, {std::numbers::pi_v<float>, 0}, {0, 0}}};
    // Tall or wide, neither side sees less than a quarter turn and more.
    const float kAspect = aspect > 0 && std::isfinite(aspect) ? aspect : 1.0F;
    const float kFovY =
        kAspect >= 1 ? kQuarterAndMore : 2 * static_cast<float>(base::atan(base::tan(kQuarterAndMore / 2) / kAspect));
    std::array<render_scene::SceneCamera, 6> made{};
    for (std::size_t face = 0; face < 6; ++face) {
        made[face] = render_scene::SceneCamera{.eye = eye,
                                               .yaw = kWays[face][0],
                                               .pitch = kWays[face][1],
                                               .fovY = kFovY,
                                               .near = 0.05F,
                                               .exposure = exposure,
                                               .aspect = kAspect};
    }
    return made;
}

render_scene::Matrix along(const render_scene::Matrix& view, const std::array<float, 4>& rotation) noexcept {
    const auto [kX, kY, kZ, kW] = rotation;
    const float kSquare = (kX * kX) + (kY * kY) + (kZ * kZ) + (kW * kW);
    if (!std::isfinite(kSquare) || kSquare < 1e-12F) {
        return view;
    }
    const float kTwo = 2 / kSquare;
    // The box's axes in the World's, a column each.
    const render_scene::Matrix kTurn = {1 - (kTwo * ((kY * kY) + (kZ * kZ))),
                                        kTwo * ((kX * kY) + (kW * kZ)),
                                        kTwo * ((kX * kZ) - (kW * kY)),
                                        0,
                                        kTwo * ((kX * kY) - (kW * kZ)),
                                        1 - (kTwo * ((kX * kX) + (kZ * kZ))),
                                        kTwo * ((kY * kZ) + (kW * kX)),
                                        0,
                                        kTwo * ((kX * kZ) + (kW * kY)),
                                        kTwo * ((kY * kZ) - (kW * kX)),
                                        1 - (kTwo * ((kX * kX) + (kY * kY))),
                                        0,
                                        0,
                                        0,
                                        0,
                                        1};
    return product(view, kTurn);
}

namespace {

/// How far past its box's wall, in parts of the way to it, what a probe sees is
/// still its room's: a wall may stand a little outside a box drawn by hand.
constexpr double kStillRoom = 1.25;
/// And from where on it is none of it.
constexpr double kNoRoom = 2;

/// How far the middle of a box of the sizes `half` is from its wall along the
/// unit vector `way`.
double wallAlong(const std::array<float, 3>& half, const std::array<double, 3>& way) noexcept {
    double wall = std::numeric_limits<double>::infinity();
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const double kAlong = std::abs(way[axis]);
        wall = kAlong > 1e-9 ? std::min(wall, half[axis] / kAlong) : wall;
    }
    return wall;
}

} // namespace

std::optional<texture_import::LightImage>
pictureOf(std::span<const BakedFace> faces, std::uint32_t width, const std::optional<std::array<float, 3>>& half) {
    std::vector<const BakedFace*> usable;
    std::vector<render_scene::Matrix> seen;
    for (const BakedFace& face : faces) {
        if (face.light.width > 0 && face.light.height > 0 &&
            face.light.light.size() == std::size_t{face.light.width} * face.light.height * 3 &&
            (!half.has_value() || face.light.ahead.size() * 3 == face.light.light.size())) {
            usable.push_back(&face);
            seen.push_back(product(face.projection, face.view));
        }
    }
    if (usable.empty() || width < 2) {
        return std::nullopt;
    }
    texture_import::LightImage picture{.width = width, .height = width / 2};
    picture.rgb.reserve(std::size_t{picture.width} * picture.height * 3);
    for (std::uint32_t row = 0; row < picture.height; ++row) {
        for (std::uint32_t x = 0; x < picture.width; ++x) {
            const std::array<double, 3> kWay =
                texture_import::pictureDirection((x + 0.5) / picture.width, (row + 0.5) / picture.height);
            // The face the direction is most ahead of.
            std::size_t best = 0;
            std::array<double, 3> bestClip{};
            for (std::size_t at = 0; at < usable.size(); ++at) {
                const std::array<double, 3> kClip = directed(seen[at], kWay);
                if (at == 0 || kClip[2] > bestClip[2]) {
                    best = at;
                    bestClip = kClip;
                }
            }
            const render_scene_gpu::LightCapture& kLight = usable[best]->light;
            // Where it is on that face's target, rows top first.
            const double kW = std::max(bestClip[2], 1e-9);
            const double kX = std::clamp(
                (((bestClip[0] / kW) + 1) / 2 * kLight.width) - 0.5, 0.0, static_cast<double>(kLight.width - 1));
            const double kY = std::clamp(
                (((1 - (bestClip[1] / kW)) / 2) * kLight.height) - 0.5, 0.0, static_cast<double>(kLight.height - 1));
            const auto kLeft = static_cast<std::uint32_t>(kX);
            const auto kTop = static_cast<std::uint32_t>(kY);
            const std::uint32_t kRight = std::min(kLeft + 1, kLight.width - 1);
            const std::uint32_t kBottom = std::min(kTop + 1, kLight.height - 1);
            const double kAcross = kX - kLeft;
            const double kDown = kY - kTop;
            // The way's place is as far along it as its pixel lies ahead, over how
            // much of the way goes ahead.
            const double kWall = half.has_value() ? wallAlong(*half, kWay) * kW : 0;
            std::array<double, 4> sum{};
            for (const auto& [kColumn, kLine, kShare] : {std::tuple{kLeft, kTop, (1 - kAcross) * (1 - kDown)},
                                                         std::tuple{kRight, kTop, kAcross * (1 - kDown)},
                                                         std::tuple{kLeft, kBottom, (1 - kAcross) * kDown},
                                                         std::tuple{kRight, kBottom, kAcross * kDown}}) {
                const std::size_t kAt = (std::size_t{kLine} * kLight.width) + kColumn;
                const double kOwn =
                    half.has_value()
                        ? kShare * std::clamp((kNoRoom - (static_cast<double>(kLight.ahead[kAt]) / kWall)) /
                                                  (kNoRoom - kStillRoom),
                                              0.0,
                                              1.0)
                        : kShare;
                for (std::size_t channel = 0; channel < 3; ++channel) {
                    sum[channel] += kOwn * static_cast<double>(kLight.light[(kAt * 3) + channel]);
                }
                sum[3] += kOwn;
            }
            for (std::size_t channel = 0; channel < 3; ++channel) {
                picture.rgb.push_back(static_cast<float>(sum[channel]));
            }
            if (half.has_value()) {
                picture.own.push_back(static_cast<float>(sum[3]));
            }
        }
    }
    return picture;
}

} // namespace rawframe::scene_bake
