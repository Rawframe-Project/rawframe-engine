#pragma once

// What a client's World shows in the stead of an entity's own values, for the
// time of a picture. The World holds what is shown, for whatever reads it; the
// own values wait here, and are back in it before the client next hears from its
// server or foresees a tick, so that neither takes what was shown for them.

#include "rawframe/world/world.h"

#include <cstddef>
#include <span>
#include <vector>

namespace rawframe::world_replication {

class ShownInstead {
public:
    /// Writes `value` over what `entity` holds of `component` and keeps that; an
    /// entity without it is left alone.
    void show(world::World& world,
              world::EntityHandle entity,
              schema::ComponentRuntimeId component,
              std::span<const std::byte> value);
    /// Every value shown so gives way to the entity's own again.
    void putBack(world::World& world) noexcept;

private:
    struct Own {
        world::EntityHandle entity;
        schema::ComponentRuntimeId component{};
        std::size_t offset = 0;
        std::size_t size = 0;
    };
    std::vector<Own> own_;
    std::vector<std::byte> bytes_;
};

} // namespace rawframe::world_replication
