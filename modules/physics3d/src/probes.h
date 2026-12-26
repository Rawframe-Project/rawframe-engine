#pragma once

// A shape that is no body, swept through Maul3D's world or held into it: the
// library has a call a shape for each question, chosen here.

#include "rawframe/physics3d/components.h"

#include <cstdint>
#include <maul3d/maul3d.h>
#include <span>

namespace rawframe::physics3d {

/// Where a query of `probe` begins, how it is turned, and what it sees. A probe
/// of no size, or of a shape that is not swept, finds nothing.
struct ProbeQuery {
    const m3World* world = nullptr;
    Probe3D probe;
    Pose3D at;
    m3QueryFilter filter{};
};

/// The first shape the probe meets along `toward`.
[[nodiscard]] bool castClosest(const ProbeQuery& query, m3Vec3 toward, m3CastHit& at) noexcept;
/// Every shape it meets, the nearest first, as many as `into` has room for: how
/// many there are.
[[nodiscard]] std::int32_t castAll(const ProbeQuery& query, m3Vec3 toward, std::span<m3CastHit> into) noexcept;
/// Every shape it overlaps, in the same way.
[[nodiscard]] std::int32_t overlapAll(const ProbeQuery& query, std::span<m3ShapeId> into) noexcept;

} // namespace rawframe::physics3d
