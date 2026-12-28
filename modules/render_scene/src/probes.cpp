#include "probes.h"

#include <algorithm>
#include <cmath>
#include <iterator>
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

const ClosedRoom* roomAt(std::span<const ClosedRoom> rooms, const Vector& place) noexcept {
    const auto kFound = std::ranges::find_if(rooms, [&place](const ClosedRoom& room) {
        const std::array<Vector, 3> kAxes = axesOf(room.probe);
        for (std::size_t axis = 0; axis < 3; ++axis) {
            float along = 0;
            for (std::size_t part = 0; part < 3; ++part) {
                along += kAxes[axis][part] * (place[part] - room.probe.position[part]);
            }
            if (!(std::abs(along) <= room.probe.half[axis])) {
                return false;
            }
        }
        return true;
    });
    return kFound != rooms.end() ? &*kFound : nullptr;
}

void partRooms(const SceneFrame& frame,
               std::span<const ClosedRoom> rooms,
               const std::array<Vector, 3>& axes,
               const ViewShape& view,
               std::vector<ClusterName>& named) {
    // One out of view has no part of a cluster, and none of its lamps is kept.
    std::vector<const SceneProbe*> seen;
    std::uint32_t most = 0;
    for (const ClosedRoom& each : rooms) {
        if (!each.unseen) {
            seen.push_back(&each.probe);
            most = std::max(most, each.probe.room);
        }
    }
    if (seen.empty()) {
        return;
    }
    const SceneClusters& kClusters = frame.clusters;
    const std::size_t kLayer = std::size_t{kClusters.tilesX} * kClusters.tilesY;
    // Of each cluster whether some room holds all of it, and what each room has of
    // it: all, a part or nothing.
    enum class Has : std::uint8_t {
        Part,
        All,
        None
    };
    std::vector<bool> within(kLayer * kClusters.slices, false);
    std::vector<Has> has(within.size() * seen.size(), Has::None);
    // A place stands a little along its normal, and the wall's share fades there.
    constexpr float kWall = 0.2F;
    const float kTanY = std::tan(view.half);
    const float kTanX = kTanY * view.aspect;
    // How far a cluster's middle lies along each of a room's axes, and how far the
    // cluster reaches along it, as its column, its row and its slice add to it.
    struct Along {
        Vector middle{};
        Vector reach{};
    };
    const auto kSpan = [](const Vector& turned, float low, float high) {
        Along span;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            span.middle[axis] = turned[axis] * (low + high) / 2;
            span.reach[axis] = std::abs(turned[axis]) * (high - low) / 2;
        }
        return span;
    };
    // Where each slice begins: the first at the eye, since what is nearer is in it.
    std::vector<float> begins(kClusters.slices, 0.0F);
    for (std::uint32_t slice = 1; slice < kClusters.slices; ++slice) {
        begins[slice] = kClusters.near * std::pow(kClusters.far / kClusters.near,
                                                  static_cast<float>(slice) / static_cast<float>(kClusters.slices));
    }
    std::vector<Along> columns(kClusters.tilesX);
    for (std::size_t room = 0; room < seen.size(); ++room) {
        const SceneProbe& kProbe = *seen[room];
        const std::array<Vector, 3> kOwn = axesOf(kProbe);
        // The view's right, up and ahead in the room's axes, and the room's middle; and
        // how far ahead that is, and how far the room reaches from there.
        std::array<Vector, 3> turned{};
        Vector middle{};
        float ahead = 0;
        float reaches = 0;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            for (std::size_t part = 0; part < 3; ++part) {
                middle[axis] += kOwn[axis][part] * kProbe.position[part];
                for (std::size_t way = 0; way < 3; ++way) {
                    turned[way][axis] += axes[way][part] * kOwn[axis][part];
                }
            }
            ahead += axes[2][axis] * kProbe.position[axis];
            reaches += std::abs(turned[2][axis]) * (kProbe.half[axis] + kWall);
        }
        for (std::uint32_t slice = 0; slice < kClusters.slices && begins[slice] <= ahead + reaches; ++slice) {
            const float kFrom = begins[slice];
            // The last slice has no end, so the room may have a part of any of it.
            if (slice + 1 == kClusters.slices) {
                for (std::size_t at = slice * kLayer; at < within.size(); ++at) {
                    has[(at * seen.size()) + room] = Has::Part;
                }
                break;
            }
            const float kTo = begins[slice + 1];
            if (kTo < ahead - reaches) {
                continue;
            }
            for (std::uint32_t x = 0; x < kClusters.tilesX; ++x) {
                const float kLeft = ((2 * static_cast<float>(x) / static_cast<float>(kClusters.tilesX)) - 1) * kTanX;
                const float kRight = kLeft + (2 * kTanX / static_cast<float>(kClusters.tilesX));
                columns[x] =
                    kSpan(turned[0], std::min(kLeft * kFrom, kLeft * kTo), std::max(kRight * kFrom, kRight * kTo));
            }
            const Along kAhead = kSpan(turned[2], kFrom, kTo);
            for (std::uint32_t y = 0; y < kClusters.tilesY; ++y) {
                const float kTop = (1 - (2 * static_cast<float>(y) / static_cast<float>(kClusters.tilesY))) * kTanY;
                const float kBottom = kTop - (2 * kTanY / static_cast<float>(kClusters.tilesY));
                Along row =
                    kSpan(turned[1], std::min(kBottom * kFrom, kBottom * kTo), std::max(kTop * kFrom, kTop * kTo));
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    row.middle[axis] += kAhead.middle[axis] - middle[axis];
                    row.reach[axis] += kAhead.reach[axis];
                }
                for (std::uint32_t x = 0; x < kClusters.tilesX; ++x) {
                    bool holds = true;
                    bool misses = false;
                    for (std::size_t axis = 0; axis < 3; ++axis) {
                        const float kOff = std::abs(row.middle[axis] + columns[x].middle[axis]);
                        const float kReach = row.reach[axis] + columns[x].reach[axis];
                        holds = holds && kOff + kReach <= kProbe.half[axis] - kWall;
                        misses = misses || kOff - kReach >= kProbe.half[axis] + kWall;
                    }
                    if (!misses) {
                        const std::size_t kAt = (slice * kLayer) + (std::size_t{y} * kClusters.tilesX) + x;
                        has[(kAt * seen.size()) + room] = holds ? Has::All : Has::Part;
                        within[kAt] = within[kAt] || holds;
                    }
                }
            }
        }
    }
    // By a room's number its place among those seen; past them for no closed one.
    std::vector<std::size_t> places(std::size_t{most} + 1, seen.size());
    for (std::size_t room = 0; room < seen.size(); ++room) {
        places[seen[room]->room] = room;
    }
    const auto kPlaceOf = [&places, &seen](std::uint32_t room) {
        return room < places.size() ? places[room] : seen.size();
    };
    std::size_t kept = 0;
    for (ClusterName name : named) {
        if (name.item == ClusterItem::Light) {
            const SceneLight& kLight = frame.lights3d[name.index];
            const std::size_t kRoom = kPlaceOf(kLight.room);
            if (kRoom < seen.size() ? has[(name.cluster * seen.size()) + kRoom] == Has::None
                                    : !kLight.crosses && within[name.cluster]) {
                continue;
            }
        }
        if (const std::size_t kRoom =
                name.item == ClusterItem::Probe ? kPlaceOf(frame.probes[name.index].room) : seen.size();
            kRoom < seen.size()) {
            const auto kHas = std::span{has}.subspan(name.cluster * seen.size(), kRoom + 1);
            if (kHas[kRoom] == Has::None) {
                continue;
            }
            const bool kFirst = std::ranges::all_of(kHas.first(kRoom), [](Has before) {
                return before == Has::None;
            });
            name.index |= kClosedProbe | (kFirst && kHas[kRoom] == Has::All ? kWholeProbe : 0U);
        }
        named[kept++] = name;
    }
    named.resize(kept);
}

void clusterProbes(SceneFrame& frame,
                   std::span<const ProbeInstance> probes,
                   const std::map<std::uint64_t, std::shared_ptr<const light_volume::Volume>>& volumes,
                   const SceneCamera& camera,
                   const std::array<Vector, 3>& axes,
                   const ViewShape& view,
                   const SceneLimits& limits,
                   std::vector<ClusterName>& named,
                   std::vector<ClosedRoom>& rooms) {
    rooms.clear();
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
        bool closed = false;
    };
    std::vector<Kept> kept;
    std::vector<Kept> unseen;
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
        if (!view.sees || !std::isfinite(kFar) || !std::isfinite(kRadius)) {
            continue;
        }
        const bool kUnseen = outsideView(axes, view, kCenter, kRadius);
        if (kUnseen && !each.closed) {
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
        (kUnseen ? unseen : kept)
            .push_back({.probe = kPlaced,
                        .entity = each.entity,
                        .away = awayFrom(kPlaced),
                        .radius = kRadius,
                        .closed = each.closed});
    }
    // Numbered as their entities are, the same for every view of the World.
    std::vector<Kept*> closed;
    for (std::vector<Kept>* const kAll : {&kept, &unseen}) {
        for (Kept& each : *kAll) {
            if (each.closed) {
                closed.push_back(&each);
            }
        }
    }
    std::ranges::sort(closed, {}, &Kept::entity);
    for (std::size_t at = 0; at < closed.size(); ++at) {
        closed[at]->probe.room = static_cast<std::uint32_t>(at + 1);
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
    const auto kOrder = [](const SceneProbe& probe) {
        const std::array<float, 3>& kHalf = probe.half;
        return std::tuple{-static_cast<std::int64_t>(probe.priority), kHalf[0] * kHalf[1] * kHalf[2], probe.room};
    };
    const auto kRank = [](const Kept& each) {
        const std::array<float, 3>& kHalf = each.probe.half;
        return std::tuple{-static_cast<std::int64_t>(each.probe.priority), kHalf[0] * kHalf[1] * kHalf[2], each.entity};
    };
    std::ranges::stable_sort(kept, {}, kRank);
    std::vector<Kept> standing;
    std::ranges::copy_if(kept, std::back_inserter(standing), &Kept::closed);
    const std::size_t kSeen = standing.size();
    std::ranges::copy(unseen, std::back_inserter(standing));
    for (std::size_t at = 0; at < standing.size(); ++at) {
        rooms.push_back({.probe = standing[at].probe, .unseen = at >= kSeen});
    }
    std::ranges::stable_sort(rooms, {}, [&](const ClosedRoom& room) {
        return kOrder(room.probe);
    });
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
    for (SceneLight& light : frame.lights3d) {
        light.room = 0;
    }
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
