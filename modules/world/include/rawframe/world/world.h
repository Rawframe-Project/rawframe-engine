#pragma once

#include "rawframe/base/assert.h"
#include "rawframe/result/result.h"
#include "rawframe/schema/registry.h"
#include "rawframe/world/archetype.h"
#include "rawframe/world/command_buffer.h"
#include "rawframe/world/entity.h"
#include "rawframe/world/lifecycle.h"
#include "rawframe/world/queues.h"
#include "rawframe/world/random.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::world {

struct WorldSettings {
    /// Entity slots this World may ever use, retired slots included. Creation
    /// past it fails with `resource_exhausted`.
    std::uint32_t maximumEntities = 1U << 20U;
    /// The generation a new slot starts at. Only tests change it, to reach
    /// slot retirement without four billion reuses. Must be at least 1.
    std::uint32_t firstGeneration = 1;
    /// The seed every random stream in this World derives from.
    RootSeed rootSeed;
};

/// One table of a World's entities: exactly these component types, by runtime
/// id, and the slot of each row's entity.
struct TableStructure {
    std::vector<schema::ComponentRuntimeId> components;
    std::vector<std::uint32_t> rows;
};

/// How a World holds its entities, apart from their values: what decides which
/// slot the next one gets and in what order systems walk them. A World given
/// this again numbers and walks its entities as the one it was read from.
struct WorldStructure {
    /// Slots ever used. One that is in no row and not free is retired.
    std::uint32_t usedSlots = 0;
    /// The one reused next is the last.
    std::vector<std::uint32_t> freeSlots;
    /// In the order they were made, those without a row too. The first is that
    /// of the entities without a component.
    std::vector<TableStructure> tables;
};

/// One authoritative ECS identity domain: entity slots and generations,
/// archetype storage, and the binding to one frozen registry.
///
/// Structural operations (create, destroy, insert, remove) run directly only
/// while the structure is unlocked. While a schedule runs systems, the
/// structure is locked and changes go through command buffers applied at a
/// barrier.
class World {
public:
    World(std::shared_ptr<const schema::SchemaRegistry> registry, WorldSettings settings = {});
    World(const World&) = delete;
    World& operator=(const World&) = delete;
    ~World();

    [[nodiscard]] const schema::SchemaRegistry& registry() const noexcept {
        return *registry_;
    }

    [[nodiscard]] result::Result<EntityHandle> create();
    /// Destroys the entity and every component on it. Its handle, and every
    /// copy, is stale from this moment.
    [[nodiscard]] result::Status destroy(EntityHandle entity);
    [[nodiscard]] bool alive(EntityHandle entity) const noexcept;
    [[nodiscard]] std::size_t entityCount() const noexcept {
        return liveEntities_;
    }

    /// Adds the component, or replaces its value if the entity has it.
    template <schema::Component T>
    [[nodiscard]] result::Status insert(EntityHandle entity, schema::ComponentKey<T> key, T value) {
        RAWFRAME_ASSERT(registry_->owns(key), "a component key from another registry");
        return insertErased(entity, key.id, &value);
    }

    /// Removes the component; removing one the entity lacks does nothing.
    template <schema::Component T>
    [[nodiscard]] result::Status remove(EntityHandle entity, schema::ComponentKey<T> key) {
        RAWFRAME_ASSERT(registry_->owns(key), "a component key from another registry");
        return removeErased(entity, key.id);
    }

    /// The component, or null if the handle is stale or the entity lacks it. A
    /// tag has no value; use `has`. Through a mutable World the value is
    /// handed out to be written, which wakes what replication let sleep;
    /// a reader reads through a const World.
    template <schema::Component T> [[nodiscard]] T* get(EntityHandle entity, schema::ComponentKey<T> key) noexcept {
        RAWFRAME_ASSERT(registry_->owns(key), "a component key from another registry");
        return static_cast<T*>(writeErased(entity, key.id));
    }
    template <schema::Component T>
    [[nodiscard]] const T* get(EntityHandle entity, schema::ComponentKey<T> key) const noexcept {
        RAWFRAME_ASSERT(registry_->owns(key), "a component key from another registry");
        return static_cast<const T*>(getErased(entity, key.id));
    }

    template <schema::Component T>
    [[nodiscard]] bool has(EntityHandle entity, schema::ComponentKey<T> key) const noexcept {
        return hasErased(entity, key.id);
    }

    // The type-erased forms, for command buffers and generated bindings.
    // `value` is moved from; its owner still destroys it. Inserting a
    // persistent identity of nought (persistent.h) names the entity: it
    // keeps the identity it has, or draws a fresh one.
    [[nodiscard]] result::Status insertErased(EntityHandle entity, schema::ComponentRuntimeId component, void* value);
    [[nodiscard]] result::Status removeErased(EntityHandle entity, schema::ComponentRuntimeId component);
    /// The value to be read, and the value to be written, which wakes what
    /// replication let sleep: two names, so no reader does so unawares.
    [[nodiscard]] void* writeErased(EntityHandle entity, schema::ComponentRuntimeId component) noexcept;
    [[nodiscard]] const void* getErased(EntityHandle entity, schema::ComponentRuntimeId component) const noexcept;
    [[nodiscard]] bool hasErased(EntityHandle entity, schema::ComponentRuntimeId component) const noexcept;

    [[nodiscard]] RootSeed rootSeed() const noexcept {
        return settings_.rootSeed;
    }

    /// The stream `name` of the durable owner `owner`, derived from the root
    /// seed on first use. Its state is World state: it advances only through
    /// its owner's draws.
    [[nodiscard]] Pcg32& randomStream(std::string_view owner, std::string_view name);

    /// Every stream drawn from so far, by owner then name: World state a
    /// checkpoint carries.
    [[nodiscard]] const std::map<std::pair<std::string, std::string>, Pcg32, std::less<>>&
    randomStreams() const noexcept {
        return randomStreams_;
    }
    /// Sets a stream's state, as a checkpoint restore does before the World
    /// is published.
    void restoreRandomStream(std::string owner, std::string name, Pcg32 state);

    /// Its message queues: World state a checkpoint carries.
    [[nodiscard]] Queues& queues() noexcept {
        return queues_;
    }
    [[nodiscard]] const Queues& queues() const noexcept {
        return queues_;
    }
    /// The components entities gained and lost and the entities destroyed,
    /// for the readers that watch them: recorded as the structure changes,
    /// so at the barrier for a system's commands.
    [[nodiscard]] Lifecycle& lifecycle() noexcept {
        return lifecycle_;
    }
    [[nodiscard]] const Lifecycle& lifecycle() const noexcept {
        return lifecycle_;
    }

    /// Applies a command buffer in recording order and clears it. All or
    /// nothing on capacity: if the World cannot fit every entity the buffer
    /// creates, nothing is applied and the result is `resource_exhausted`.
    /// Commands on entities destroyed before they apply are skipped and counted.
    /// Requires the structure unlocked: this is the barrier.
    [[nodiscard]] result::Result<CommitReport> apply(CommandBuffer& buffer);

    /// While locked, direct structural operations fail with
    /// `failed_precondition`. The scheduler locks around system execution.
    void lockStructure() noexcept {
        structureLocked_ = true;
    }
    void unlockStructure() noexcept {
        structureLocked_ = false;
    }
    [[nodiscard]] bool structureLocked() const noexcept {
        return structureLocked_;
    }

    /// The generation the entity of a slot never used before gets.
    [[nodiscard]] std::uint32_t firstGeneration() const noexcept {
        return settings_.firstGeneration;
    }
    /// Slots ever used, retired ones included.
    [[nodiscard]] std::size_t usedSlots() const noexcept {
        return records_.size();
    }
    /// The slots a create reuses, the next one last.
    [[nodiscard]] std::span<const std::uint32_t> freeSlots() const noexcept {
        return freeSlots_;
    }
    /// The value of `component` for the entity of a slot, which is moved from:
    /// never null for one that `structure` gives it and that has a size.
    using ValueOf = std::function<void*(schema::ComponentRuntimeId component, std::uint32_t slot)>;
    /// Gives a World no entity was ever made in the entities of `structure`,
    /// each at its slot and its row, at the first generation. All or nothing:
    /// fails with `invalid_structure`, and changes nothing, where a slot is
    /// used twice or past the World's bound, a table is there twice or has a
    /// component twice, or a persistent identity has no name.
    [[nodiscard]] result::Status restoreStructure(const WorldStructure& structure, const ValueOf& valueOf);

    /// Bytes the World holds for its entities and their values, at the
    /// capacity each table has grown to: the World/ECS attribution.
    [[nodiscard]] std::size_t heldBytes() const noexcept;

    /// Archetypes in creation order, for queries. Only ever appended to.
    [[nodiscard]] std::span<const std::unique_ptr<detail::Archetype>> archetypes() const noexcept {
        return archetypes_;
    }

private:
    struct EntityRecord {
        std::uint32_t generation = 0;
        std::uint32_t archetype = 0;
        std::uint32_t row = 0;
        bool alive = false;
    };

    [[nodiscard]] result::Status checkStructure() const;
    /// Slots a create can still use: free ones and never-used ones.
    [[nodiscard]] std::size_t availableSlots() const noexcept;
    [[nodiscard]] result::Status checkLive(EntityHandle entity) const;
    [[nodiscard]] std::uint32_t findOrCreateArchetype(std::vector<schema::ComponentRuntimeId> components);
    [[nodiscard]] std::uint32_t transition(std::uint32_t from, schema::ComponentRuntimeId component, bool adding);
    /// Moves an entity's row to another archetype, carrying shared components,
    /// and returns its new row.
    std::size_t moveEntity(EntityHandle entity, std::uint32_t to);
    /// Records the removal of `component` from a live entity that holds it,
    /// with its value, if a reader watches it.
    void recordRemoval(EntityHandle entity, schema::ComponentRuntimeId component);

    std::shared_ptr<const schema::SchemaRegistry> registry_;
    WorldSettings settings_;
    std::vector<EntityRecord> records_;
    std::vector<std::uint32_t> freeSlots_;
    std::size_t liveEntities_ = 0;
    std::vector<std::unique_ptr<detail::Archetype>> archetypes_;
    std::map<std::vector<schema::ComponentRuntimeId>, std::uint32_t> archetypeIndex_;
    bool structureLocked_ = false;
    std::map<std::pair<std::string, std::string>, Pcg32, std::less<>> randomStreams_;
    Queues queues_;
    /// The persistent identity component, if the registry has it.
    std::optional<schema::ComponentRuntimeId> persistent_;
    Lifecycle lifecycle_;
};

} // namespace rawframe::world
