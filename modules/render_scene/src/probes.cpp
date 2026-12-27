#include "probes.h"

#include <algorithm>
#include <cmath>
#include <tuple>
#include <vector>

namespace rawframe::render_scene {

std::array<float, 4> unitOf(std::array<float, 4> rotation) noexcept {
    const float kLong = std::sqrt((rotation[0] * rotation[0]) + (rotation[1] * rotation[1]) +
                                  (rotation[2] * rotation[2]) + (rotation[3] * rotation[3]));
    if (!std::isfinite(kLong) || kLong <= 1e-6F) {
        return {0, 0, 0, 1};
    }
    for (float& part : rotation) {
        part /= kLong;
    }
    return rotation;
}

std::array<std::array<float, 3>, 3> axesOf(const SceneProbe& probe) noexcept {
    return turnOf(probe.turn);
}

std::array<float, 3> eyeIn(const SceneProbe& probe) noexcept {
    const std::array<Vector, 3> kAxes = axesOf(probe);
    std::array<float, 3> eye{};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        eye[axis] = -((kAxes[axis][0] * probe.position[0]) + (kAxes[axis][1] * probe.position[1]) +
                      (kAxes[axis][2] * probe.position[2]));
    }
    return eye;
}

float awayFrom(const SceneProbe& probe) noexcept {
    const std::array<float, 3> kEye = eyeIn(probe);
    float square = 0;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const float kPast = std::max(std::abs(kEye[axis]) - probe.half[axis], 0.0F);
        square += kPast * kPast;
    }
    return std::sqrt(square);
}

void clusterProbes(SceneFrame& frame,
                   std::span<const ProbeInstance> probes,
                   const std::map<std::uint64_t, std::shared_ptr<const light_volume::Volume>>& volumes,
                   const SceneCamera& camera,
                   const std::array<Vector, 3>& axes,
                   const ViewShape& view,
                   const SceneLimits& limits,
                   std::vector<ClusterName>& named) {
    frame.probes.clear();
    frame.probesOverLimit = 0;
    frame.unknownVolumes = 0;
    frame.uncookedVolumes = 0;
    frame.volumesOverLimit = 0;
    struct Kept {
        SceneProbe probe;
        world::EntityHandle entity;
        float away = 0;
        float radius = 0;
    };
    std::vector<Kept> kept;
    for (const ProbeInstance& each : probes) {
        ReflectionProbe probe = each.probe;
        std::shared_ptr<const light_volume::Volume> places;
        if (each.volume != 0) {
            const auto kDocument = volumes.find(each.volume);
            frame.unknownVolumes += kDocument == volumes.end() ? 1 : 0;
            frame.uncookedVolumes += kDocument != volumes.end() && kDocument->second == nullptr ? 1 : 0;
            places = kDocument != volumes.end() ? kDocument->second : nullptr;
        }
        const bool kOfItsOwn = probe.environment == 0 && places != nullptr;
        if (kOfItsOwn) {
            probe.halfX = places->half[0];
            probe.halfY = places->half[1];
            probe.halfZ = places->half[2];
        }
        const ReflectionProbe& kProbe = probe;
        const bool kFinite = std::isfinite(kProbe.halfX) && std::isfinite(kProbe.halfY) &&
                             std::isfinite(kProbe.halfZ) && std::isfinite(kProbe.intensity) &&
                             std::ranges::all_of(each.position, [](double axis) {
                                 return std::isfinite(axis);
                             });
        if (!kFinite || kProbe.halfX <= 0 || kProbe.halfY <= 0 || kProbe.halfZ <= 0 ||
            (kProbe.environment == 0 && !kOfItsOwn)) {
            continue;
        }
        const Vector kCenter = {static_cast<float>(each.position[0] - camera.eye[0]),
                                static_cast<float>(each.position[1] - camera.eye[1]),
                                static_cast<float>(each.position[2] - camera.eye[2])};
        // Its box grown by a tenth, across which it fades out.
        const float kRadius = 1.1F * std::sqrt((kProbe.halfX * kProbe.halfX) + (kProbe.halfY * kProbe.halfY) +
                                               (kProbe.halfZ * kProbe.halfZ));
        // One too far off for a float's square is no place near the eye.
        const float kFar = (kCenter[0] * kCenter[0]) + (kCenter[1] * kCenter[1]) + (kCenter[2] * kCenter[2]);
        if (!view.sees || !std::isfinite(kFar) || !std::isfinite(kRadius) ||
            outsideView(axes, view, kCenter, kRadius)) {
            continue;
        }
        const SceneProbe kPlaced{.position = kCenter,
                                 .turn = unitOf(each.rotation),
                                 .half = {kProbe.halfX, kProbe.halfY, kProbe.halfZ},
                                 .environment = kProbe.environment,
                                 .intensity = kProbe.intensity,
                                 .priority = kProbe.priority,
                                 .places = std::move(places),
                                 .entity = (std::uint64_t{each.entity.slot} << 32U) | each.entity.generation};
        kept.push_back({.probe = kPlaced, .entity = each.entity, .away = awayFrom(kPlaced), .radius = kRadius});
    }
    // The one the eye is in first, however far its middle is.
    std::ranges::stable_sort(kept, {}, &Kept::away);
    if (kept.size() > limits.maximumProbes) {
        frame.probesOverLimit = kept.size() - limits.maximumProbes;
        kept.resize(limits.maximumProbes);
    }
    // The nearest rooms are lit by place, as far as the places go.
    std::size_t places = 0;
    for (Kept& each : kept) {
        if (each.probe.places == nullptr) {
            continue;
        }
        if (places + each.probe.places->seen.size() > limits.maximumVolumePlaces) {
            each.probe.places = nullptr;
            ++frame.volumesOverLimit;
        } else {
            places += each.probe.places->seen.size();
        }
    }
    // As a point takes them: the highest priority, then the smaller box; and
    // equals as their entities are, the same from wherever the eye is.
    const auto kRank = [](const Kept& each) {
        const std::array<float, 3>& kHalf = each.probe.half;
        return std::tuple{-static_cast<std::int64_t>(each.probe.priority), kHalf[0] * kHalf[1] * kHalf[2], each.entity};
    };
    std::ranges::stable_sort(kept, {}, kRank);
    for (const Kept& each : kept) {
        const auto kIndex = static_cast<std::uint32_t>(frame.probes.size());
        frame.probes.push_back(each.probe);
        nameReach(frame.clusters,
                  axes,
                  view,
                  {.center = each.probe.position, .radius = each.radius},
                  ClusterItem::Probe,
                  kIndex,
                  named);
    }
}

void nameComingRooms(SceneFrame& frame,
                     std::span<const ProbeInstance> probes,
                     std::span<const ComingView> views,
                     float aspect,
                     float near) {
    frame.comingRooms.clear();
    for (const ComingView& kView : views) {
        std::vector<std::pair<float, std::uint64_t>> rooms;
        for (const ProbeInstance& each : probes) {
            const ReflectionProbe& kProbe = each.probe;
            SceneProbe placed{.turn = unitOf(each.rotation), .half = {kProbe.halfX, kProbe.halfY, kProbe.halfZ}};
            for (std::size_t axis = 0; axis < 3; ++axis) {
                placed.position[axis] = static_cast<float>(each.position[axis] - kView.eye[axis]);
            }
            const float kRadius = 1.1F * std::sqrt((kProbe.halfX * kProbe.halfX) + (kProbe.halfY * kProbe.halfY) +
                                                   (kProbe.halfZ * kProbe.halfZ));
            const float kAway = awayFrom(placed);
            const bool kUsable = kProbe.environment != 0 && kProbe.halfX > 0 && kProbe.halfY > 0 && kProbe.halfZ > 0 &&
                                 std::isfinite(kRadius) && std::isfinite(kAway);
            if (kUsable && !outsideView(kView.axes,
                                        {.sees = true, .half = kView.half, .aspect = aspect, .near = near},
                                        placed.position,
                                        kRadius)) {
                rooms.emplace_back(kAway, kProbe.environment);
            }
        }
        std::ranges::sort(rooms);
        for (const auto& [kAway, kPicture] : rooms) {
            if (frame.comingRooms.size() < kMostComingRooms && !std::ranges::contains(frame.comingRooms, kPicture) &&
                !std::ranges::contains(frame.probes, kPicture, &SceneProbe::environment)) {
                frame.comingRooms.push_back(kPicture);
            }
        }
    }
}

void withoutProbes(SceneFrame& frame) noexcept {
    frame.probes.clear();
    frame.probesOverLimit = 0;
    frame.comingRooms.clear();
    for (std::size_t at = 3; at < frame.clusters.ranges.size(); at += 4) {
        frame.clusters.ranges[at] = 0;
    }
}

void asReflected(SceneFrame& frame) noexcept {
    // The probes stay without their pictures: a room's volume hangs on its
    // probe, and without it the sky would light the room through its walls.
    for (SceneProbe& probe : frame.probes) {
        probe.environment = 0;
    }
    frame.particles = {};
    frame.temporal.enabled = false;
    frame.temporal.history = false;
    frame.fxaa = false;
    frame.metering.enabled = false;
    frame.localExposure = {};
    frame.mirror.reset();
    frame.mirrorsAsked.clear();
    frame.mirrorsSeen.reset();
    frame.lights.skyShown = frame.lights.skyShare;
    frame.lights.disc = {0, 0, 0};
    frame.lights.halo = {0, 0, 0};
    // The moment's clouds would stay in the room whatever the hour.
    frame.stars = {};
    frame.clouds = {};
}

} // namespace rawframe::render_scene
