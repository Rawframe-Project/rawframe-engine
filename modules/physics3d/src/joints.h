#pragma once

// Joints as Maul3D makes them: private to the module, as Maul3D is.

#include "rawframe/physics/joint_refusals.h"
#include "rawframe/physics3d/components.h"

#include <expected>
#include <maul3d/maul3d.h>

namespace rawframe::physics3d {

/// One entity's joint: the joint made, what it was made of, and between
/// which bodies, to tell when either was made again.
struct MappedJoint {
    m3JointId joint{};
    Joint3D made;
    m3BodyId a{};
    m3BodyId b{};
    bool refused = false;
};

/// Field by field, for the padding a Joint3D may have.
[[nodiscard]] bool same(const Joint3D& left, const Joint3D& right) noexcept;

/// Makes the Maul3D joint a Joint3D is, of its kind, between two bodies;
/// or what is at fault, a number that is not finite, a value out of range or
/// what Maul3D refuses (a limit's order, the angular contract, a motor on a
/// locked axis, a ratio or a spring out of range).
[[nodiscard]] std::expected<m3JointId, physics::JointFault>
makeJoint(m3World* physics, const Joint3D& joint, m3BodyId a, m3BodyId b) noexcept;

} // namespace rawframe::physics3d
