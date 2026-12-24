#pragma once

// Slots, each due at some amount: which are due by now costs nothing to know
// while none is.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace rawframe::world_replication {

/// A heap, the least amount first, that knows where in it each slot is.
class DueSlots {
public:
    /// Makes `slot` due at `at`, whatever it was due at before.
    void set(std::uint32_t slot, double at);
    void remove(std::uint32_t slot);
    void clear() noexcept;

    /// Takes out one that is due at `amount` or less, if there is any.
    [[nodiscard]] bool take(double amount, std::uint32_t& slot);

    [[nodiscard]] std::size_t heldBytes() const noexcept;

private:
    struct Entry {
        double at = 0;
        std::uint32_t slot = 0;
    };

    /// Puts `entry` at `place`, or where it belongs above or below it.
    void settle(std::size_t place, Entry entry);
    void removeAt(std::size_t place);

    std::vector<Entry> heap_;
    /// By slot, one past its place in the heap; nought for none.
    std::vector<std::uint32_t> placeOf_;
};

} // namespace rawframe::world_replication
