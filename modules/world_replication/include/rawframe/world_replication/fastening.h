#pragma once

// What hangs on another entity (physics3d's Attach3D, physics2d's Attach2D):
// its pose follows from its attachment and the pose of what it hangs on, so a
// server that finds it so leaves it out, and a client works it out from each
// state of the other that arrives, by the same function.

#include "rawframe/schema/component.h"
#include "rawframe/world/entity.h"

#include <cstddef>

namespace rawframe::world_replication {

/// One kind of attachment. Both components are replicated, and `pose` names no
/// entity.
struct Fastening {
    schema::ComponentTypeId attachment;
    schema::ComponentTypeId pose;
    /// The entity the attachment in memory names, null or its own for none.
    world::EntityHandle (*carrierOf)(const std::byte* attachment) noexcept = nullptr;
    /// Writes to `pose` where the attachment has it, what it hangs on being at
    /// `carrier`: the same bits on every platform.
    void (*place)(const std::byte* carrier, const std::byte* attachment, std::byte* pose) noexcept = nullptr;
};

} // namespace rawframe::world_replication
