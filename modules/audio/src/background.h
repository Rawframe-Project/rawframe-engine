#pragma once

// A mix turned down while its player is at another window, but for the buses that play
// on: at the last place where what is turned down and what is not are still apart, so a
// reverb's tail goes with the sound that rang it.

#include "rawframe/audio/layout.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace rawframe::audio {

class BackgroundLevel {
public:
    BackgroundLevel(const Layout& layout, std::uint32_t rate);

    /// From any thread: the linear gain to go to, over the fade, or the first time at once.
    void set(float gain) noexcept {
        target_.store(gain, std::memory_order_relaxed);
        told_.store(true, std::memory_order_release);
    }

    /// Takes the next `frames` of the fade. The mix thread's, as all below; whether
    /// there is anything to turn down in them.
    [[nodiscard]] bool advance(std::size_t frames) noexcept;

    /// Whether bus `bus` is turned down as it is mixed, everything in it with it.
    [[nodiscard]] bool turnsDown(std::size_t bus) const noexcept {
        return parts_[bus] == Part::TurnedDown;
    }
    /// Whether only what is played into `bus` itself is, since a bus under it plays on.
    [[nodiscard]] bool turnsDownOwn(std::size_t bus) const noexcept {
        return parts_[bus] == Part::Holds;
    }
    /// Whether a send from `bus` to `target` leaves what a bus above it turns down.
    [[nodiscard]] bool escapes(std::size_t bus, std::size_t target) const noexcept {
        return parts_[bus] == Part::Under && (parts_[target] == Part::Holds || parts_[target] == Part::PlaysOn);
    }

    void turnDown(std::span<float> stereo) const noexcept;
    /// Adds `from` times `gain` into `target`, turned down.
    void addInto(std::span<float> target, const float* from, float gain) const noexcept;

private:
    enum class Part : std::uint8_t {
        PlaysOn,
        /// Turned down, with a bus under it that plays on.
        Holds,
        TurnedDown,
        /// Under one that is turned down.
        Under,
    };

    std::vector<Part> parts_;
    /// What the gain moves by in a frame of the fade.
    float step_;
    std::atomic<float> target_{1};
    std::atomic<bool> told_{false};
    /// The mix thread's: whether it has taken what it was first told.
    bool begun_ = false;
    float from_ = 1;
    float slope_ = 0;
    float current_ = 1;
};

} // namespace rawframe::audio
