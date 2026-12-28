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

double dot(const std::array<double, 3>& a, const std::array<double, 3>& b) noexcept {
    return (a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]);
}

/// The axes of a box turned by `rotation`, the World's for one that is no turn.
std::array<std::array<double, 3>, 3> axesOf(const std::array<float, 4>& rotation) noexcept {
    const render_scene::Matrix kTurn = along({1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, rotation);
    std::array<std::array<double, 3>, 3> made{};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        made[axis] = {kTurn[axis * 4], kTurn[(axis * 4) + 1], kTurn[(axis * 4) + 2]};
    }
    return made;
}

/// How far past its box's wall, in parts of the way to it, what a probe sees is
/// still its room's: a wall may stand a little outside a box drawn by hand.
constexpr double kStillRoom = 1.25;
/// And from where on it is none of it.
constexpr double kNoRoom = 2;

/// How far `room`'s wall is from where the probe stands in it along the unit
/// vector `way`.
double wallAlong(const BakedRoom& room, const std::array<double, 3>& way) noexcept {
    double wall = std::numeric_limits<double>::infinity();
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const double kAlong = dot(room.axes[axis], way);
        if (std::abs(kAlong) > 1e-9) {
            wall = std::min(wall, ((kAlong < 0 ? -room.half[axis] : room.half[axis]) - room.from[axis]) / kAlong);
        }
    }
    return std::max(wall, 1e-6);
}

} // namespace

std::vector<BakedRoom> roomsAbout(std::span<const render_scene::ProbeInstance> probes,
                                  const render_scene::ProbeInstance& probe) {
    const std::array<std::array<double, 3>, 3> kPicture = axesOf(probe.rotation);
    // As a frame ranks them (`ProbeInstance` in render_scene).
    const auto kRank = [](const render_scene::ProbeInstance& each) {
        return std::tuple{-static_cast<std::int64_t>(each.probe.priority),
                          each.probe.halfX * each.probe.halfY * each.probe.halfZ,
                          each.entity};
    };
    std::vector<BakedRoom> made;
    for (const render_scene::ProbeInstance& kEach : probes) {
        BakedRoom room{.half = {kEach.probe.halfX, kEach.probe.halfY, kEach.probe.halfZ}};
        const std::array<double, 3> kTo = {probe.position[0] - kEach.position[0],
                                           probe.position[1] - kEach.position[1],
                                           probe.position[2] - kEach.position[2]};
        const std::array<std::array<double, 3>, 3> kAxes = axesOf(kEach.rotation);
        bool within = kEach.probe.environment != 0 && !(kRank(kEach) < kRank(probe));
        for (std::size_t axis = 0; axis < 3; ++axis) {
            room.from[axis] = dot(kTo, kAxes[axis]);
            // Neither one of no size nor one of no number holds anything.
            within = within && std::abs(room.from[axis]) < room.half[axis];
            for (std::size_t of = 0; of < 3; ++of) {
                room.axes[axis][of] = dot(kAxes[axis], kPicture[of]);
            }
        }
        if (within) {
            made.push_back(room);
        }
    }
    // As many as a picture tells.
    made.resize(std::min<std::size_t>(made.size(), 8));
    return made;
}

std::optional<texture_import::LightImage>
pictureOf(std::span<const BakedFace> faces, std::uint32_t width, std::span<const BakedRoom> rooms) {
    std::vector<const BakedFace*> usable;
    std::vector<render_scene::Matrix> seen;
    for (const BakedFace& face : faces) {
        if (face.light.width > 0 && face.light.height > 0 &&
            face.light.light.size() == std::size_t{face.light.width} * face.light.height * 3 &&
            (rooms.empty() || face.light.ahead.size() * 3 == face.light.light.size())) {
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
            double wall = 0;
            for (const BakedRoom& kRoom : rooms) {
                wall = std::max(wall, wallAlong(kRoom, kWay) * kW);
            }
            std::array<double, 4> sum{};
            for (const auto& [kColumn, kLine, kShare] : {std::tuple{kLeft, kTop, (1 - kAcross) * (1 - kDown)},
                                                         std::tuple{kRight, kTop, kAcross * (1 - kDown)},
                                                         std::tuple{kLeft, kBottom, (1 - kAcross) * kDown},
                                                         std::tuple{kRight, kBottom, kAcross * kDown}}) {
                const std::size_t kAt = (std::size_t{kLine} * kLight.width) + kColumn;
                const double kOwn =
                    !rooms.empty() ? kShare * std::clamp((kNoRoom - (static_cast<double>(kLight.ahead[kAt]) / wall)) /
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
            if (!rooms.empty()) {
                picture.own.push_back(static_cast<float>(sum[3] * static_cast<double>(rooms.size())));
            }
        }
    }
    return picture;
}

namespace {

/// How far `place` lies within the box of `probe`, from its nearest side; below
/// nought outside.
double depthIn(const render_scene::ProbeInstance& probe, const std::array<double, 3>& place) noexcept {
    const std::array<std::array<double, 3>, 3> kAxes = axesOf(probe.rotation);
    const std::array<double, 3> kFrom = {
        place[0] - probe.position[0], place[1] - probe.position[1], place[2] - probe.position[2]};
    const std::array<double, 3> kHalf = {probe.probe.halfX, probe.probe.halfY, probe.probe.halfZ};
    double depth = std::numeric_limits<double>::infinity();
    for (std::size_t axis = 0; axis < 3; ++axis) {
        depth = std::min(depth, kHalf[axis] - std::abs(dot(kFrom, kAxes[axis])));
    }
    return depth;
}

/// How far from a side of its box a wall may stand, in meters.
constexpr double kWall = 0.25;

} // namespace

std::vector<PartedLamp> partedLamps(std::span<const render_scene::LightInstance> lamps,
                                    std::span<const render_scene::ProbeInstance> probes) {
    std::vector<const render_scene::ProbeInstance*> closed;
    for (const render_scene::ProbeInstance& probe : probes) {
        if (probe.closed) {
            closed.push_back(&probe);
        }
    }
    // As a point takes them.
    std::ranges::sort(closed, {}, [](const render_scene::ProbeInstance* each) {
        return std::tuple{-static_cast<std::int64_t>(each->probe.priority),
                          each->probe.halfX * each->probe.halfY * each->probe.halfZ,
                          each->entity};
    });
    std::vector<PartedLamp> made;
    for (const render_scene::LightInstance& lamp : lamps) {
        if (lamp.crosses || !(lamp.light.range > 0)) {
            continue;
        }
        const auto kIn = std::ranges::find_if(closed, [&lamp](const render_scene::ProbeInstance* each) {
            return depthIn(*each, lamp.position) >= 0;
        });
        if (kIn != closed.end()) {
            if (depthIn(**kIn, lamp.position) < lamp.light.range) {
                made.push_back({.lamp = lamp, .room = **kIn, .within = true});
            }
            continue;
        }
        for (const render_scene::ProbeInstance* each : closed) {
            if (-depthIn(*each, lamp.position) < lamp.light.range) {
                made.push_back({.lamp = lamp, .room = *each});
            }
        }
    }
    return made;
}

double strayingShare(const PartedLamp& parted, std::span<const BakedFace> faces) {
    constexpr std::uint32_t kWide = 128;
    std::vector<render_scene::Matrix> seen;
    for (const BakedFace& face : faces) {
        if (face.light.width == 0 ||
            face.light.ahead.size() != std::size_t{face.light.width} * std::size_t{face.light.height}) {
            return 0;
        }
        seen.push_back(product(face.projection, face.view));
    }
    const render_scene::SpotLight& kLight = parted.lamp.light;
    const std::array<double, 3> kBack = axesOf(parted.lamp.rotation)[2];
    const double kCone = parted.lamp.spot ? base::cos(std::clamp(double{kLight.outer}, 0.0, std::numbers::pi)) : -1;
    double sum = 0;
    double strays = 0;
    for (std::uint32_t row = 0; row < kWide / 2; ++row) {
        const double kDown = (row + 0.5) / (kWide / 2.0);
        // A row near a pole is as short as this.
        const double kWeight = base::sin(kDown * std::numbers::pi);
        for (std::uint32_t x = 0; x < kWide; ++x) {
            const std::array<double, 3> kWay = texture_import::pictureDirection((x + 0.5) / kWide, kDown);
            if (-dot(kWay, kBack) < kCone) {
                continue;
            }
            sum += kWeight;
            std::size_t best = 0;
            std::array<double, 3> clip{};
            for (std::size_t at = 0; at < faces.size(); ++at) {
                const std::array<double, 3> kClip = directed(seen[at], kWay);
                if (at == 0 || kClip[2] > clip[2]) {
                    best = at;
                    clip = kClip;
                }
            }
            if (faces.empty() || !(clip[2] > 0)) {
                continue;
            }
            const render_scene_gpu::LightCapture& kSeen = faces[best].light;
            const auto kTexel = [](double part, std::uint32_t side) {
                return static_cast<std::size_t>(std::clamp(part * side, 0.0, side - 1.0));
            };
            const std::size_t kAt = (kTexel((1 - (clip[1] / clip[2])) / 2, kSeen.height) * kSeen.width) +
                                    kTexel(((clip[0] / clip[2]) + 1) / 2, kSeen.width);
            const double kFar = static_cast<double>(kSeen.ahead[kAt]) / clip[2];
            // Nothing is there, or the light does not reach it.
            if (!(kFar < kLight.range)) {
                continue;
            }
            std::array<double, 3> place{};
            for (std::size_t axis = 0; axis < 3; ++axis) {
                place[axis] = parted.lamp.position[axis] + (kWay[axis] * kFar);
            }
            const double kDepth = depthIn(parted.room, place);
            strays += (parted.within ? -kDepth : kDepth) > kWall ? kWeight : 0;
        }
    }
    return sum > 0 ? strays / sum : 0;
}

} // namespace rawframe::scene_bake
