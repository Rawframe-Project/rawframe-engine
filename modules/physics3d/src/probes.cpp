#include "probes.h"

#include "bodies.h"
#include "geometry.h"
#include "rawframe/base/elementary.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace rawframe::physics3d {

namespace {

[[nodiscard]] bool sized(float value) noexcept {
    return value > 0 && std::isfinite(value);
}

[[nodiscard]] m3Vec3 turned(m3Quat by, double x, double y, double z) noexcept {
    const Turned kTo = turn(by, Turned{x, y, z}, false);
    return {static_cast<float>(kTo.x), static_cast<float>(kTo.y), static_cast<float>(kTo.z)};
}

/// A cylinder's rim, top and bottom, as a body's is.
using Rim = std::array<m3Vec3, std::size_t{2} * kCylinderSides>;
[[nodiscard]] Rim rimOf(const Probe3D& probe, m3Quat by) noexcept {
    Rim rim;
    for (std::size_t side = 0; side < kCylinderSides; ++side) {
        const base::SineCosine kTurn = base::sinCos(2 * std::numbers::pi * static_cast<double>(side) / kCylinderSides);
        rim[side] = turned(by, probe.width * kTurn.cosine, probe.height, probe.width * kTurn.sine);
        rim[kCylinderSides + side] = turned(by, probe.width * kTurn.cosine, -probe.height, probe.width * kTurn.sine);
    }
    return rim;
}

/// Answers by the one of four functions that is for the probe's shape: a
/// sphere's radius; a box's halves; a capsule's two ends and radius; the points
/// of a hull. `none` for a probe that finds nothing.
template <typename Result, typename Sphere, typename Box, typename Capsule, typename Hull>
[[nodiscard]] Result
byShape(const Probe3D& probe, m3Quat by, Result none, Sphere sphere, Box box, Capsule capsule, Hull hull) noexcept {
    const bool kTall = sized(probe.width) && sized(probe.height);
    switch (static_cast<Shape>(probe.shape)) {
    case Shape::Sphere:
        return sized(probe.width) ? sphere(probe.width) : none;
    case Shape::Box:
        return kTall && sized(probe.depth) ? box(m3Vec3{probe.width, probe.height, probe.depth}) : none;
    case Shape::Capsule:
        return kTall ? capsule(turned(by, 0, -probe.height, 0), turned(by, 0, probe.height, 0), probe.width) : none;
    case Shape::Cylinder:
        return kTall ? hull(rimOf(probe, by)) : none;
    case Shape::Mesh:
        break;
    }
    return none;
}

} // namespace

bool castClosest(const ProbeQuery& query, m3Vec3 toward, m3CastHit& at) noexcept {
    const m3Pos3 kFrom{query.at.x, query.at.y, query.at.z};
    const m3Quat kTurn = rotationOf(query.at);
    return byShape(
        query.probe,
        kTurn,
        false,
        [&](float radius) {
            return m3World_CastSphereClosest(query.world, kFrom, radius, toward, query.filter, &at);
        },
        [&](m3Vec3 halves) {
            return m3World_CastBoxClosest(query.world, kFrom, halves, kTurn, toward, query.filter, &at);
        },
        [&](m3Vec3 low, m3Vec3 high, float radius) {
            return m3World_CastCapsuleClosest(query.world, kFrom, low, high, radius, toward, query.filter, &at);
        },
        [&](const Rim& rim) {
            return m3World_CastHullClosest(
                query.world, kFrom, rim.data(), static_cast<std::int32_t>(rim.size()), toward, query.filter, &at);
        });
}

std::int32_t castAll(const ProbeQuery& query, m3Vec3 toward, std::span<m3CastHit> into) noexcept {
    const m3Pos3 kFrom{query.at.x, query.at.y, query.at.z};
    const m3Quat kTurn = rotationOf(query.at);
    const auto kRoom = static_cast<std::int32_t>(into.size());
    return byShape(
        query.probe,
        kTurn,
        std::int32_t{0},
        [&](float radius) {
            return m3World_CastSphereAll(query.world, kFrom, radius, toward, query.filter, into.data(), kRoom);
        },
        [&](m3Vec3 halves) {
            return m3World_CastBoxAll(query.world, kFrom, halves, kTurn, toward, query.filter, into.data(), kRoom);
        },
        [&](m3Vec3 low, m3Vec3 high, float radius) {
            return m3World_CastCapsuleAll(
                query.world, kFrom, low, high, radius, toward, query.filter, into.data(), kRoom);
        },
        [&](const Rim& rim) {
            return m3World_CastHullAll(query.world,
                                       kFrom,
                                       rim.data(),
                                       static_cast<std::int32_t>(rim.size()),
                                       toward,
                                       query.filter,
                                       into.data(),
                                       kRoom);
        });
}

std::int32_t overlapAll(const ProbeQuery& query, std::span<m3ShapeId> into) noexcept {
    const m3Pos3 kAt{query.at.x, query.at.y, query.at.z};
    const m3Quat kTurn = rotationOf(query.at);
    const auto kRoom = static_cast<std::int32_t>(into.size());
    return byShape(
        query.probe,
        kTurn,
        std::int32_t{0},
        [&](float radius) {
            return m3World_OverlapSphere(query.world, kAt, radius, query.filter, into.data(), kRoom);
        },
        [&](m3Vec3 halves) {
            return m3World_OverlapBox(query.world, kAt, halves, kTurn, query.filter, into.data(), kRoom);
        },
        [&](m3Vec3 low, m3Vec3 high, float radius) {
            return m3World_OverlapCapsule(query.world, kAt, low, high, radius, query.filter, into.data(), kRoom);
        },
        [&](const Rim& rim) {
            return m3World_OverlapHull(query.world,
                                       kAt,
                                       rim.data(),
                                       static_cast<std::int32_t>(rim.size()),
                                       0,
                                       query.filter,
                                       into.data(),
                                       kRoom);
        });
}

} // namespace rawframe::physics3d
