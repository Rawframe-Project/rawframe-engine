#pragma once

// A closest cast's answer as the engine reads it: whether it hit, and the
// hit. Maul3D gives the two apart, a flag and the hit it wrote.

#include <cstdint>
#include <maul3d/world.h>

namespace rawframe::physics3d {

struct CastResult {
    m3ShapeId shapeId{};
    m3Pos3 point{};
    m3Vec3 normal{};
    float fraction = 0;
    /// The triangle or cell met, by its place in its shape; below nought for
    /// any other shape.
    std::int32_t element = -1;
    bool hit = false;
};

[[nodiscard]] inline CastResult castResult(bool hit, const m3CastHit& at) noexcept {
    return hit ? CastResult{.shapeId = at.shapeId,
                            .point = at.point,
                            .normal = at.normal,
                            .fraction = at.fraction,
                            .element = at.element,
                            .hit = true}
               : CastResult{};
}

/// The closest ray hit along `translation` from `origin`.
[[nodiscard]] inline CastResult
closestRay(const m3World* world, m3Pos3 origin, m3Vec3 translation, m3QueryFilter filter) noexcept {
    m3CastHit at{};
    const bool kHit = m3World_CastRayClosest(world, origin, translation, filter, &at);
    return castResult(kHit, at);
}

} // namespace rawframe::physics3d
