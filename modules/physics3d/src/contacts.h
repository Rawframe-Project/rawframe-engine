#pragma once

// The step's contact report, over the bodies the step keeps.

#include "bodies.h"
#include "rawframe/physics/step_overlaps.h"
#include "rawframe/physics3d/physics.h"
#include "rawframe/schema/registry.h"
#include "rawframe/world/world.h"

#include <cstdint>
#include <map>
#include <maul3d/maul3d.h>
#include <utility>
#include <vector>

namespace rawframe::physics3d {

/// What the report reads of the step, and what it writes besides the
/// Contact3D components.
struct ContactReport {
    const m3World* physics = nullptr;
    const std::vector<Row>* rows = nullptr;
    const ShapeOwners* owners = nullptr;
    schema::ComponentRuntimeId contact{};
    /// Entity pairs overlapping now, lower entity first, and through how
    /// many shape pairs; the report keeps it.
    std::map<std::pair<world::EntityHandle, world::EntityHandle>, std::uint32_t>* overlapping = nullptr;
    /// The pairs that overlapped until a body of theirs was removed, since the
    /// last report, which tells both and empties it. A body made anew, as one
    /// that is elsewhere now, is removed first, so its entity is still there.
    std::vector<std::pair<world::EntityHandle, world::EntityHandle>>* departed = nullptr;
    /// Who began and ended an overlap with whom in this step.
    physics::StepOverlaps* met = nullptr;
    /// Scratch for the contacts of a step, kept between steps.
    std::vector<m3ContactData>* touching = nullptr;
    Physics3DStatistics* statistics = nullptr;
};

/// Every Contact3D of a body, from this step's event streams and what
/// touches and overlaps now, all in Maul3D's canonical order.
void reportContacts(world::World& world, const ContactReport& report);

} // namespace rawframe::physics3d
