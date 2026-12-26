#include "rawframe/world_replication/shown_instead.h"

#include <cstring>
#include <ranges>
#include <utility>

namespace rawframe::world_replication {

void ShownInstead::show(world::World& world,
                        world::EntityHandle entity,
                        schema::ComponentRuntimeId component,
                        std::span<const std::byte> value) {
    // Read through a const World: what stands so already stays asleep.
    const void* const kHeld = std::as_const(world).getErased(entity, component);
    if (kHeld == nullptr || std::memcmp(kHeld, value.data(), value.size()) == 0) {
        return;
    }
    own_.push_back({.entity = entity, .component = component, .offset = bytes_.size(), .size = value.size()});
    const auto* const kOwn = static_cast<const std::byte*>(kHeld);
    bytes_.insert(bytes_.end(), kOwn, kOwn + value.size());
    std::memcpy(world.writeErased(entity, component), value.data(), value.size());
}

void ShownInstead::putBack(world::World& world) noexcept {
    // The last first: shown twice, the first one kept is its own.
    for (const Own& own : own_ | std::views::reverse) {
        if (void* const kInto = world.writeErased(own.entity, own.component)) {
            std::memcpy(kInto, bytes_.data() + own.offset, own.size);
        }
    }
    own_.clear();
    bytes_.clear();
}

} // namespace rawframe::world_replication
