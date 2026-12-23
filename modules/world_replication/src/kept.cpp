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
                                      std::span<world::ColumnQuery> queries,
                                      std::span<const ComponentCodec> codecs,
                                      std::span<const std::uint8_t> naming,
                                      Changes& changes) {
    ++publishes_;
    Counts counts;
    chunks_.resize(queries.size());
    freeBytes_.resize(queries.size());
    for (std::size_t component = 0; component < queries.size(); ++component) {
        std::vector<Chunk>& chunks = chunks_[component];
        left_.clear();
        std::size_t at = 0;
        queries[component].forEachChunk(world, [&](const world::ColumnChunk& found) {
            // Both in archetype order. One passed over has no rows any more.
            while (at < chunks.size() && chunks[at].archetype < found.archetype) {
                ++at;
            }
            if (at == chunks.size() || chunks[at].archetype != found.archetype) {
                chunks.insert(chunks.begin() + static_cast<std::ptrdiff_t>(at), Chunk{.archetype = found.archetype});
            } else if (chunks[at].version == found.version) {
                // Nothing wrote it and no row came or went.
                chunks[at].seen = publishes_;
                counts.dormant += chunks[at].values;
                for (std::size_t row = 0; naming[component] != 0 && row < chunks[at].rows.size(); ++row) {
                    changed_.add(chunks[at].rows[row].slot);
                }
                return;
            }
            takeRows(found, chunks[at], component, codecs[component], naming[component] != 0, counts);
        });
        std::erase_if(chunks, [&](const Chunk& chunk) {
            if (chunk.seen == publishes_) {
                return false;
            }
            for (const world::EntityHandle kRow : chunk.rows) {
                left_.push_back({.entity = kRow, .archetype = chunk.archetype});
            }
            return true;
        });
        // An entity that left a chunk is in another by now, or has the
        // component no more.
        for (const Left& kLeft : left_) {
            if (!holds(kLeft.entity)) {
                continue;
            }
            Slot& slot = slots_[kLeft.entity.slot];
            for (std::size_t value = slot.first; value < slot.first + slot.count; ++value) {
                if (values_[value].component == component) {
                    if (values_[value].archetype == kLeft.archetype && values_[value].seen != publishes_) {
                        remove(slot, value);
                    }
                    break;
                }
            }
        }
    }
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

void KeptValues::takeRows(const world::ColumnChunk& found,
                          Chunk& chunk,
                          std::size_t component,
                          const ComponentCodec& codec,
                          bool names,
                          Counts& counts) {
    const std::size_t kWire = codec.wireSize();
    encoded_.resize(kWire);
    chunk.values = 0;
    for (std::size_t row = 0; row < found.entities.size(); ++row) {
        const std::byte* const kSource = found.columns[0] + (row * codec.size);
        network::Writer writer{encoded_};
        if (!codec.encode(kSource, writer).has_value()) {
            continue;
        }
        bool made = false;
        Value& value = valueFor(found.entities[row], component, kWire, made);
        value.source = kSource;
        value.archetype = found.archetype;
        value.seen = publishes_;
        std::byte* const kHeld = bytes_.data() + value.offset;
        if (made || names || std::memcmp(kHeld, encoded_.data(), kWire) != 0) {
            std::memcpy(kHeld, encoded_.data(), kWire);
            changed_.add(found.entities[row].slot);
        }
        ++chunk.values;
        ++counts.encoded;
    }
    const bool kSameRows = std::ranges::equal(chunk.rows, found.entities);
    if (!kSameRows || chunk.values < chunk.rows.size()) {
        for (const world::EntityHandle kRow : chunk.rows) {
            left_.push_back({.entity = kRow, .archetype = chunk.archetype});
        }
    }
    if (!kSameRows) {
        chunk.rows.assign(found.entities.begin(), found.entities.end());
    }
    chunk.version = found.version;
    chunk.seen = publishes_;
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
    if (at < slot.first + slot.count && values_[at].component == component) {
        return values_[at];
    }
    made = true;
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
    Value value{.entity = entity, .component = component, .offset = bytes_.size(), .length = length};
    if (std::vector<std::size_t>& free = freeBytes_[component]; free.empty()) {
        bytes_.resize(bytes_.size() + length);
    } else {
        value.offset = free.back();
        free.pop_back();
    }
    values_[at] = value;
    return values_[at];
}

void KeptValues::drop(Slot& slot) {
    for (std::size_t at = slot.first; at < slot.first + slot.count; ++at) {
        freeBytes_[values_[at].component].push_back(values_[at].offset);
    }
    if (slot.room != 0) {
        freeRuns_[static_cast<std::size_t>(std::countr_zero(slot.room))].push_back(slot.first);
    }
    slot = {};
}

void KeptValues::remove(Slot& slot, std::size_t at) {
    if (slot.count == 1) {
        touch(slot.entity.slot);
        drop(slot);
        return;
    }
    freeBytes_[values_[at].component].push_back(values_[at].offset);
    std::copy(values_.begin() + static_cast<std::ptrdiff_t>(at + 1),
              values_.begin() + static_cast<std::ptrdiff_t>(slot.first + slot.count),
              values_.begin() + static_cast<std::ptrdiff_t>(at));
    --slot.count;
}

void KeptValues::clear() noexcept {
    *this = {};
}

std::size_t KeptValues::heldBytes() const noexcept {
    std::size_t bytes = capacityBytes(slots_) + capacityBytes(values_) + capacityBytes(bytes_) +
                        capacityBytes(freeBytes_) + capacityBytes(chunks_) + capacityBytes(left_) +
                        capacityBytes(encoded_) + capacityBytes(before_) + changed_.heldBytes() + touched_.heldBytes();
    for (const auto& kFree : freeRuns_) {
        bytes += capacityBytes(kFree);
    }
    for (const auto& kFree : freeBytes_) {
        bytes += capacityBytes(kFree);
    }
    for (const auto& kChunks : chunks_) {
        bytes += capacityBytes(kChunks);
        for (const Chunk& kChunk : kChunks) {
            bytes += capacityBytes(kChunk.rows);
        }
    }
    return bytes;
}

} // namespace rawframe::world_replication
