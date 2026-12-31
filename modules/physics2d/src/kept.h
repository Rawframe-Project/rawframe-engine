#pragma once

// The physics' part of a checkpoint (world_snapshot/part.h): the library's
// own snapshot, and what the step keeps beside it. Private to the module, as
// Maul2D is.

#include "bodies.h"
#include "drives.h"
#include "joints.h"
#include "rawframe/base/sha256.h"
#include "rawframe/physics/filters.h"
#include "rawframe/physics/step_overlaps.h"
#include "rawframe/physics2d/physics.h"
#include "rawframe/world_snapshot/part.h"

#include <cstdint>
#include <map>
#include <maul2d/maul2d.h>
#include <utility>

namespace rawframe::physics2d {

/// Each tilemap's solid runs, by its identity.
using Tilemaps = std::map<std::uint64_t, std::vector<tilemap::SolidRun>>;

/// What the step takes from one tick to the next. Where each body was before
/// is not in it: only a cast back in time asks that, for a client who saw it.
struct Kept {
    m2World* physics = nullptr;
    std::map<world::EntityHandle, Mapped> mapped;
    std::map<world::EntityHandle, MappedJoint> joints;
    std::map<world::EntityHandle, Aligned> aligned;
    ShapeOwners owners;
    /// Those of the bodies whose entity was gone as this was taken, each as of
    /// one that no World has, for the next step to tell them apart.
    ShapeOwners departed;
    physics::StepOverlaps overlaps;
    std::uint64_t lastTick = 0;
};

/// The same where the step has it, to be written.
struct KeptView {
    const m2World* physics;
    const std::map<world::EntityHandle, Mapped>& mapped;
    const std::map<world::EntityHandle, MappedJoint>& joints;
    const std::map<world::EntityHandle, Aligned>& aligned;
    const physics::StepOverlaps& overlaps;
    std::uint64_t lastTick;
};

/// Everything a snapshot was taken under and does not check itself: gravity,
/// the collision document, and the runs of tiles bodies are made of. A
/// snapshot holds the shapes made of them, so it is only for a
/// World set up the same.
[[nodiscard]] base::Sha256Digest setupOf(const Physics2DSettings& settings, const Tilemaps& tilemaps);

[[nodiscard]] result::Status keep(const world::World& world,
                                  const KeptView& kept,
                                  const m2WorldDef& definition,
                                  const base::Sha256Digest& setup,
                                  world_snapshot::PartWriter& into);

/// Reads it back into a physics world of its own, the caller's to destroy,
/// checked whole: every body, shape and joint of the library's is of one of
/// the step's and the other way round, and each body is one that `filters` and
/// its component would have made so. None where it is of another library or
/// setup.
[[nodiscard]] result::Result<std::optional<Kept>> takeBack(const world::World& world,
                                                           const m2WorldDef& definition,
                                                           const base::Sha256Digest& setup,
                                                           const Tilemaps& tilemaps,
                                                           const physics::CollisionFilters& filters,
                                                           world_snapshot::PartReader& from);

} // namespace rawframe::physics2d
