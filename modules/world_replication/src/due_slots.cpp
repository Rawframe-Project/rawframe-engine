#include "due_slots.h"

#include "rawframe/base/assert.h"

#include <cmath>

namespace rawframe::world_replication {

void DueSlots::set(std::uint32_t slot, double at) {
    RAWFRAME_ASSERT(!std::isnan(at), "a slot due at no number would hide those below it");
    if (slot >= placeOf_.size()) {
        placeOf_.resize(std::size_t{slot} + 1, 0);
    }
    if (placeOf_[slot] == 0) {
        heap_.emplace_back();
        placeOf_[slot] = static_cast<std::uint32_t>(heap_.size());
    }
    settle(placeOf_[slot] - 1, Entry{.at = at, .slot = slot});
}

void DueSlots::remove(std::uint32_t slot) {
    if (slot < placeOf_.size() && placeOf_[slot] != 0) {
        removeAt(placeOf_[slot] - 1);
    }
}

void DueSlots::clear() noexcept {
    for (const Entry& kEntry : heap_) {
        placeOf_[kEntry.slot] = 0;
    }
    heap_.clear();
}

bool DueSlots::take(double amount, std::uint32_t& slot) {
    if (heap_.empty() || heap_.front().at > amount) {
        return false;
    }
    slot = heap_.front().slot;
    removeAt(0);
    return true;
}

void DueSlots::removeAt(std::size_t place) {
    placeOf_[heap_[place].slot] = 0;
    const Entry kLast = heap_.back();
    heap_.pop_back();
    if (place < heap_.size()) {
        settle(place, kLast);
    }
}

void DueSlots::settle(std::size_t place, Entry entry) {
    const auto kPut = [this](std::size_t at, const Entry& moved) {
        heap_[at] = moved;
        placeOf_[moved.slot] = static_cast<std::uint32_t>(at + 1);
    };
    while (place > 0 && entry.at < heap_[(place - 1) / 2].at) {
        kPut(place, heap_[(place - 1) / 2]);
        place = (place - 1) / 2;
    }
    for (std::size_t child = (place * 2) + 1; child < heap_.size(); child = (place * 2) + 1) {
        if (child + 1 < heap_.size() && heap_[child + 1].at < heap_[child].at) {
            ++child;
        }
        if (entry.at <= heap_[child].at) {
            break;
        }
        kPut(place, heap_[child]);
        place = child;
    }
    kPut(place, entry);
}

std::size_t DueSlots::heldBytes() const noexcept {
    return (heap_.capacity() * sizeof(Entry)) + (placeOf_.capacity() * sizeof(std::uint32_t));
}

} // namespace rawframe::world_replication
