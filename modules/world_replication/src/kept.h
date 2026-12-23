#pragma once

// The replicated values of a World as its last publish found them, kept from
// one publish to the next. A tick touches only the chunks whose version moved,
// so what nothing writes costs it nothing.

#include "rawframe/world/column_query.h"
#include "rawframe/world/entity.h"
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
        /// The value in memory, while publish runs. Its column moves only when
        /// rows come or go, and then its chunk's version does too.
        const std::byte* source = nullptr;
        /// The chunk it is in, and the publish that last found it there.
        std::size_t archetype = 0;
        std::uint64_t seen = 0;
    };

    /// What a publish found changed, each in entity order.
    struct Changes {
        /// The entities with a value that changed or appeared, or that names
        /// entities.
        std::vector<world::EntityHandle> entities;
        /// The entities that appeared and that were gone.
        std::vector<world::EntityHandle> appeared;
        std::vector<world::EntityHandle> gone;
    };

    struct Counts {
        std::uint64_t encoded = 0;
        std::uint64_t dormant = 0;
    };

    /// Brings what is kept up to the World as it is now. `naming` says of each
    /// component whether its codec names entities: such a value goes by each
    /// connection's names for them, which may have changed, so it counts as
    /// changed every time.
    Counts update(world::World& world,
                  std::span<world::ColumnQuery> queries,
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
        return std::span{bytes_}.subspan(value.offset, value.length);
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
    /// One of a component's chunks: the version the World gave, its rows, and
    /// how many of them have a value.
    struct Chunk {
        std::size_t archetype = 0;
        std::uint64_t version = 0;
        std::vector<world::EntityHandle> rows;
        std::size_t values = 0;
        std::uint64_t seen = 0;
    };
    struct Left {
        world::EntityHandle entity;
        std::size_t archetype = 0;
    };

    /// Remembers whom `slot` held as the publish began.
    void touch(std::uint32_t slot);
    /// The entity's value of `component`, made if it has none.
    Value& valueFor(world::EntityHandle entity, std::size_t component, std::size_t length, bool& made);
    void drop(Slot& slot);
    void remove(Slot& slot, std::size_t at);
    void takeRows(const world::ColumnChunk& found,
                  Chunk& chunk,
                  std::size_t component,
                  const ComponentCodec& codec,
                  bool names,
                  Counts& counts);

    std::vector<Slot> slots_;
    std::vector<Value> values_;
    std::vector<std::byte> bytes_;
    /// Runs of `values_` nobody has, by the power of two they have room for;
    /// and places in `bytes_`, by component.
    std::array<std::vector<std::size_t>, 32> freeRuns_;
    std::vector<std::vector<std::size_t>> freeBytes_;
    /// Each component's chunks, by archetype.
    std::vector<std::vector<Chunk>> chunks_;
    std::uint64_t publishes_ = 0;

    // Scratch reused every publish.
    std::vector<Left> left_;
    std::vector<std::byte> encoded_;
    SlotSet changed_;
    SlotSet touched_;
    std::vector<world::EntityHandle> before_;
};

} // namespace rawframe::world_replication
