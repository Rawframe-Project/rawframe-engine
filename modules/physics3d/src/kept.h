#pragma once

// The physics' part of a checkpoint (world_snapshot/part.h): the library's
// own snapshot, and what the step keeps beside it. Private to the module, as
// Maul3D is.

#include "bodies.h"
#include "drives.h"
#include "joints.h"
#include "meshes.h"
#include "rawframe/base/sha256.h"
#include "rawframe/physics/filters.h"
#include "rawframe/physics/step_overlaps.h"
#include "rawframe/physics3d/physics.h"
#include "rawframe/world_snapshot/part.h"

#include <cstdint>
#include <map>
#include <maul3d/maul3d.h>
#include <utility>
#include <vector>

namespace rawframe::physics3d {

/// What the step takes from one tick to the next. Where each body was before
/// is not in it: only a cast back in time asks that, for a client who saw it.
struct Kept {
    m3World* physics = nullptr;
    std::map<world::EntityHandle, Mapped> mapped;
    std::map<world::EntityHandle, MappedJoint> joints;
    std::map<world::EntityHandle, Aligned> aligned;
    std::map<std::pair<world::EntityHandle, world::EntityHandle>, std::uint32_t> overlapping;
    /// The pairs of a body whose entity was gone as this was taken, for the
    /// next step to tell.
    std::vector<std::pair<world::EntityHandle, world::EntityHandle>> departed;
    ShapeOwners owners;
    physics::StepOverlaps overlaps;
    std::uint64_t lastTick = 0;
};

/// The same where the step has it, to be written.
struct KeptView {
    const m3World* physics;
    const std::map<world::EntityHandle, Mapped>& mapped;
    const std::map<world::EntityHandle, MappedJoint>& joints;
    const std::map<world::EntityHandle, Aligned>& aligned;
    const std::map<std::pair<world::EntityHandle, world::EntityHandle>, std::uint32_t>& overlapping;
    const physics::StepOverlaps& overlaps;
    std::uint64_t lastTick;
};

/// Everything a snapshot was taken under and does not check itself: gravity,
/// the collision document, and the triangles, heights and trunks bodies are
/// made of. A snapshot holds the shapes made of them, so it is only for a
/// World set up the same.
[[nodiscard]] base::Sha256Digest setupOf(const Physics3DSettings& settings, const PreparedMeshes& meshes);

[[nodiscard]] result::Status keep(const world::World& world,
                                  const KeptView& kept,
                                  const m3WorldDef& definition,
                                  const base::Sha256Digest& setup,
                                  world_snapshot::PartWriter& into);

/// Reads it back into a physics world of its own, the caller's to destroy,
/// checked whole: every body, shape and joint of the library's is of one of
/// the step's and the other way round, and each body is one that `filters` and
/// its component would have made so. None where it is of another library or
/// setup.
[[nodiscard]] result::Result<std::optional<Kept>> takeBack(const world::World& world,
                                                           const m3WorldDef& definition,
                                                           const base::Sha256Digest& setup,
                                                           const PreparedMeshes& meshes,
                                                           const physics::CollisionFilters& filters,
                                                           world_snapshot::PartReader& from);

} // namespace rawframe::physics3d
