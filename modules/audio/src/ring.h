#pragma once

// How the mixer's owner and its mix thread hand each other what they have to say.

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <vector>

namespace rawframe::audio {

/// A bounded queue from one thread to one other, allocated once. Neither
/// side waits: a push to a full queue and a pop from an empty one say so.
template <typename T> class Ring {
public:
    explicit Ring(std::size_t capacity) : slots_(std::bit_ceil(std::max<std::size_t>(capacity, 2))) {
    }

    bool push(const T& value) noexcept {
        const std::size_t kHead = head_.load(std::memory_order_relaxed);
        if (kHead - tail_.load(std::memory_order_acquire) == slots_.size()) {
            return false;
        }
        slots_[kHead & (slots_.size() - 1)] = value;
        head_.store(kHead + 1, std::memory_order_release);
        return true;
    }

    bool pop(T& value) noexcept {
        const std::size_t kTail = tail_.load(std::memory_order_relaxed);
        if (kTail == head_.load(std::memory_order_acquire)) {
            return false;
        }
        value = slots_[kTail & (slots_.size() - 1)];
        tail_.store(kTail + 1, std::memory_order_release);
        return true;
    }

private:
    std::vector<T> slots_;
    alignas(64) std::atomic<std::size_t> head_{0};
    alignas(64) std::atomic<std::size_t> tail_{0};
};

} // namespace rawframe::audio
