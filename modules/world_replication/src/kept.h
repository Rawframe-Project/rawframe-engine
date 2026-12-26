#pragma once

// The replicated values of a World as its last publish found them, kept from
// one publish to the next. A tick touches only the rows that changed, so what
// nothing writes costs it one comparison for a block of them.

#include "changed_rows.h"
#include "rawframe/world/entity.h"
#include "rawframe/world/world.h"
#include "rawframe/world_replication/codec.h"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace rawframe::world_replication {

/// A set of slots, walked in their order.
class SlotSet {
public:
    /// Whether it was not in it before.
    bool add(std::uint32_t slot);

    /// Calls `function(slot)` for each, lowest first, and empties the set.
    template <typename Function> void drain(Function&& function) {
        for (std::size_t word = 0; word < words_.size(); ++word) {
            for (std::uint64_t left = std::exchange(words_[word], 0); left != 0; left &= left - 1) {
                function(static_cast<std::uint32_t>((word * 64) + static_cast<std::size_t>(std::countr_zero(left))));
            }
        }
    }

    void clear() noexcept {
        words_.clear();
    }

    [[nodiscard]] std::size_t heldBytes() const noexcept;

private:
    std::vector<std::uint64_t> words_;
};

class KeptValues {
public:
    struct Value {
        world::EntityHandle entity;
        std::size_t component = 0;
        /// Its bytes, as its codec wrote them, in `bytes`.
        std::size_t offset = 0;
        std::size_t length = 0;
        /// Of one that names entities, the value in memory, while publish runs.
        const std::byte* source = nullptr;
        /// The publish that last encoded it.
        std::uint64_t seen = 0;
        /// The entity had it and has it no more: there are no bytes, and those
        /// who were sent it are to hear so.
        bool gone = false;
    };

    /// What a publish found changed, each in entity order.
    struct Changes {
        /// The entities with a value that changed, appeared or went, or that
        /// names entities.
        std::vector<world::EntityHandle> entities;
        /// The entities that appeared and that were gone.
        std::vector<world::EntityHandle> appeared;
        std::vector<world::EntityHandle> gone;
    };

    struct Counts {
        std::uint64_t encoded = 0;
        std::uint64_t dormant = 0;
    };

    /// Brings what is kept up to the World as it is now, by the `rows` of each
    /// component, which nothing else walks. `naming` says of each component
    /// whether its codec names entities: such a value goes by each connection's
    /// names for them, which may have changed, so it counts as changed every
    /// time.
    Counts update(world::World& world,
                  std::span<ChangedRows> rows,
                  std::span<const ComponentCodec> codecs,
                  std::span<const std::uint8_t> naming,
                  Changes& changes);

    /// Another World's values are no earlier state of the next one's.
    void clear() noexcept;

    /// Past the last slot any entity was found in.
    [[nodiscard]] std::size_t slots() const noexcept {
        return slots_.size();
    }
    /// The entity with replicated values in `slot`, or null.
    [[nodiscard]] world::EntityHandle entityIn(std::size_t slot) const noexcept {
        return slot < slots_.size() ? slots_[slot].entity : world::EntityHandle{};
    }
    [[nodiscard]] bool holds(world::EntityHandle entity) const noexcept {
        return !entity.isNull() && entityIn(entity.slot) == entity;
    }

    /// Where the values of a held entity stand, next to one another in the
    /// table's order: the first, and one past the last.
    [[nodiscard]] std::pair<std::size_t, std::size_t> valuesOf(world::EntityHandle entity) const noexcept {
        const Slot& kSlot = slots_[entity.slot];
        return {kSlot.first, kSlot.first + kSlot.count};
    }
    [[nodiscard]] const Value& operator[](std::size_t at) const noexcept {
        return values_[at];
    }
    [[nodiscard]] std::span<const std::byte> bytesOf(const Value& value) const noexcept {
        return value.gone ? std::span<const std::byte>{} : std::span{bytes_}.subspan(value.offset, value.length);
    }

    [[nodiscard]] std::size_t heldBytes() const noexcept;

private:
    /// An entity's values: a run of `values_` with room for `room`, a power of
    /// two, or nought for none.
    struct Slot {
        world::EntityHandle entity;
        std::size_t first = 0;
        std::size_t count = 0;
        std::size_t room = 0;
    };

    /// Remembers whom `slot` held as the publish began.
    void touch(std::uint32_t slot);
    /// The entity's value of `component`, made if it has none.
    Value& valueFor(world::EntityHandle entity, std::size_t component, std::size_t length, bool& made);
    void drop(Slot& slot);
    /// Lets the value go: with `told`, it is kept as one that is gone. An entity
    /// that has none left as the publish ends is gone itself.
    void remove(Value& value, bool told);
    /// The entity's value of `component`, or null.
    [[nodiscard]] Value* find(world::EntityHandle entity, std::size_t component) noexcept;
    /// Encodes the rows from `first` to `end`, and says how many there are.
    std::size_t takeRows(const world::ColumnChunk& chunk,
                         std::size_t first,
                         std::size_t end,
                         std::size_t component,
                         const ComponentCodec& codec);

    std::vector<Slot> slots_;
    std::vector<Value> values_;
    std::vector<std::byte> bytes_;
    /// Runs of `values_` nobody has, by the power of two they have room for;
    /// and places in `bytes_`, by component.
    std::array<std::vector<std::size_t>, 32> freeRuns_;
    std::vector<std::vector<std::size_t>> freeBytes_;
    std::uint64_t publishes_ = 0;

    // Scratch reused every publish.
    std::vector<std::byte> encoded_;
    SlotSet changed_;
    SlotSet touched_;
    /// Slots that lost a value in this publish, and may have none left.
    SlotSet bare_;
    std::vector<world::EntityHandle> before_;
};

} // namespace rawframe::world_replication
