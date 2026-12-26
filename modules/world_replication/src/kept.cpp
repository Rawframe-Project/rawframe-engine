#include "kept.h"

#include "rawframe/network/wire.h"

#include <algorithm>
#include <bit>
#include <cstring>

namespace rawframe::world_replication {

namespace {

template <typename Vector> std::size_t capacityBytes(const Vector& vector) noexcept {
    return vector.capacity() * sizeof(typename Vector::value_type);
}

} // namespace

bool SlotSet::add(std::uint32_t slot) {
    const std::size_t kWord = slot / 64;
    if (kWord >= words_.size()) {
        words_.resize(kWord + 1, 0);
    }
    const std::uint64_t kBit = std::uint64_t{1} << (slot % 64);
    const bool kNew = (words_[kWord] & kBit) == 0;
    words_[kWord] |= kBit;
    return kNew;
}

std::size_t SlotSet::heldBytes() const noexcept {
    return capacityBytes(words_);
}

KeptValues::Counts KeptValues::update(world::World& world,
                                      std::span<ChangedRows> rows,
                                      std::span<const ComponentCodec> codecs,
                                      std::span<const std::uint8_t> naming,
                                      Changes& changes) {
    ++publishes_;
    Counts counts;
    freeBytes_.resize(rows.size());
    for (std::size_t component = 0; component < rows.size(); ++component) {
        const ComponentCodec& codec = codecs[component];
        rows[component].walk(
            world, [&](const world::ColumnChunk& chunk, std::size_t first, std::size_t end, bool changed) {
                if (changed) {
                    counts.encoded += takeRows(chunk, first, end, component, codec);
                } else {
                    counts.dormant += end - first;
                }
                for (std::size_t row = first; naming[component] != 0 && row < end; ++row) {
                    // Its column moves in memory though nothing wrote it.
                    if (Value* const value = find(chunk.entities[row], component); value != nullptr && !value->gone) {
                        value->source = chunk.columns[0] + (row * codec.size);
                        changed_.add(chunk.entities[row].slot);
                    }
                }
            });
        // One that left its row is in another by now, or has the component no
        // more.
        for (const world::EntityHandle kLeft : rows[component].left()) {
            if (Value* const value = find(kLeft, component);
                value != nullptr && !value->gone && value->seen != publishes_) {
                remove(*value, true);
            }
        }
    }
    // Only now is it known which have none left: one taken off may have come with
    // another given, whichever of the two the table has first.
    bare_.drain([this](std::uint32_t at) {
        Slot& slot = slots_[at];
        if (std::ranges::all_of(std::span{values_}.subspan(slot.first, slot.count), &Value::gone)) {
            touch(at);
            drop(slot);
        }
    });
    changed_.drain([&](std::uint32_t slot) {
        if (const world::EntityHandle kEntity = entityIn(slot); !kEntity.isNull()) {
            changes.entities.push_back(kEntity);
        }
    });
    touched_.drain([&](std::uint32_t slot) {
        const world::EntityHandle kNow = entityIn(slot);
        if (before_[slot] == kNow) {
            return;
        }
        if (!before_[slot].isNull()) {
            changes.gone.push_back(before_[slot]);
        }
        if (!kNow.isNull()) {
            changes.appeared.push_back(kNow);
        }
    });
    return counts;
}

std::size_t KeptValues::takeRows(const world::ColumnChunk& chunk,
                                 std::size_t first,
                                 std::size_t end,
                                 std::size_t component,
                                 const ComponentCodec& codec) {
    encoded_.resize(codec.wireSize());
    std::size_t taken = 0;
    for (std::size_t row = first; row < end; ++row) {
        const world::EntityHandle kEntity = chunk.entities[row];
        network::Writer writer{encoded_};
        if (!codec.encode(chunk.columns[0] + (row * codec.size), writer).has_value()) {
            if (Value* const value = find(kEntity, component); value != nullptr && !value->gone) {
                remove(*value, false);
            }
            continue;
        }
        bool made = false;
        Value& value = valueFor(kEntity, component, encoded_.size(), made);
        value.seen = publishes_;
        std::byte* const kHeld = bytes_.data() + value.offset;
        if (made || std::memcmp(kHeld, encoded_.data(), encoded_.size()) != 0) {
            std::memcpy(kHeld, encoded_.data(), encoded_.size());
            changed_.add(kEntity.slot);
        }
        ++taken;
    }
    return taken;
}

KeptValues::Value* KeptValues::find(world::EntityHandle entity, std::size_t component) noexcept {
    if (!holds(entity)) {
        return nullptr;
    }
    const auto [kFirst, kEnd] = valuesOf(entity);
    const auto kValues = std::span{values_}.subspan(kFirst, kEnd - kFirst);
    const auto kFound = std::ranges::find(kValues, component, &Value::component);
    return kFound != kValues.end() ? &*kFound : nullptr;
}

void KeptValues::touch(std::uint32_t slot) {
    if (touched_.add(slot)) {
        before_.resize(slots_.size());
        before_[slot] = slots_[slot].entity;
    }
}

KeptValues::Value&
KeptValues::valueFor(world::EntityHandle entity, std::size_t component, std::size_t length, bool& made) {
    if (entity.slot >= slots_.size()) {
        slots_.resize(std::size_t{entity.slot} + 1);
    }
    Slot& slot = slots_[entity.slot];
    if (slot.entity != entity) {
        touch(entity.slot);
        drop(slot);
        slot.entity = entity;
    }
    std::size_t at = slot.first;
    while (at < slot.first + slot.count && values_[at].component < component) {
        ++at;
    }
    const auto kPlaceFor = [&] {
        std::vector<std::size_t>& free = freeBytes_[component];
        if (free.empty()) {
            bytes_.resize(bytes_.size() + length);
            return bytes_.size() - length;
        }
        const std::size_t kOffset = free.back();
        free.pop_back();
        return kOffset;
    };
    made = at == slot.first + slot.count || values_[at].component != component || values_[at].gone;
    if (!made) {
        return values_[at];
    }
    if (at < slot.first + slot.count && values_[at].component == component) {
        // Given back.
        values_[at] = {.entity = entity, .component = component, .offset = kPlaceFor(), .length = length};
        return values_[at];
    }
    if (slot.count == slot.room) {
        // Into a run with twice the room.
        const std::size_t kRoom = std::bit_ceil(slot.count + 1);
        std::vector<std::size_t>& free = freeRuns_[static_cast<std::size_t>(std::countr_zero(kRoom))];
        std::size_t first = values_.size();
        if (free.empty()) {
            values_.resize(first + kRoom);
        } else {
            first = free.back();
            free.pop_back();
        }
        std::copy_n(values_.begin() + static_cast<std::ptrdiff_t>(slot.first),
                    slot.count,
                    values_.begin() + static_cast<std::ptrdiff_t>(first));
        if (slot.room != 0) {
            freeRuns_[static_cast<std::size_t>(std::countr_zero(slot.room))].push_back(slot.first);
        }
        at = first + (at - slot.first);
        slot.first = first;
        slot.room = kRoom;
    }
    const auto kPlace = values_.begin() + static_cast<std::ptrdiff_t>(at);
    const auto kEnd = values_.begin() + static_cast<std::ptrdiff_t>(slot.first + slot.count);
    std::copy_backward(kPlace, kEnd, kEnd + 1);
    ++slot.count;
    values_[at] = {.entity = entity, .component = component, .offset = kPlaceFor(), .length = length};
    return values_[at];
}

void KeptValues::drop(Slot& slot) {
    for (std::size_t at = slot.first; at < slot.first + slot.count; ++at) {
        if (!values_[at].gone) {
            freeBytes_[values_[at].component].push_back(values_[at].offset);
        }
    }
    if (slot.room != 0) {
        freeRuns_[static_cast<std::size_t>(std::countr_zero(slot.room))].push_back(slot.first);
    }
    slot = {};
}

void KeptValues::remove(Value& value, bool told) {
    Slot& slot = slots_[value.entity.slot];
    bare_.add(value.entity.slot);
    freeBytes_[value.component].push_back(value.offset);
    changed_.add(value.entity.slot);
    if (told) {
        value = {.entity = value.entity, .component = value.component, .gone = true};
        return;
    }
    const std::size_t kAt = static_cast<std::size_t>(&value - values_.data());
    std::copy(values_.begin() + static_cast<std::ptrdiff_t>(kAt + 1),
              values_.begin() + static_cast<std::ptrdiff_t>(slot.first + slot.count),
              values_.begin() + static_cast<std::ptrdiff_t>(kAt));
    --slot.count;
}

void KeptValues::clear() noexcept {
    *this = {};
}

std::size_t KeptValues::heldBytes() const noexcept {
    std::size_t bytes = capacityBytes(slots_) + capacityBytes(values_) + capacityBytes(bytes_) +
                        capacityBytes(freeBytes_) + capacityBytes(encoded_) + capacityBytes(before_) +
                        changed_.heldBytes() + touched_.heldBytes() + bare_.heldBytes();
    for (const auto& kFree : freeRuns_) {
        bytes += capacityBytes(kFree);
    }
    for (const auto& kFree : freeBytes_) {
        bytes += capacityBytes(kFree);
    }
    return bytes;
}

} // namespace rawframe::world_replication
