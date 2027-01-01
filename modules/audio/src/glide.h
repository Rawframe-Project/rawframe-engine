#pragma once

// A pitch on its way to where it was last told to go.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace rawframe::audio {

/// A game's number moves a pitch once a tick, which the ear follows as steps. It goes to
/// each new one as on a spring without overshoot, a twentieth of a second late, whatever
/// moves it and however unevenly the frames and the device's blocks fall on the ticks. One
/// that stood for longer than any tick is no such number: it is there at once.
struct Glide {
    static constexpr float kPull = 40;
    static constexpr float kLongestTick = 0.15F;
    /// How much of it may be missing and be there: a sixtieth of a cent.
    static constexpr float kThere = 1e-5F;

    /// As a block begins and as it ends.
    float from = 1;
    float now = 1;
    float to = 1;
    /// What it goes by in a second.
    float speed = 0;
    /// The frame it was last told of another at, if it was.
    std::optional<std::uint64_t> toldAt;

    Glide() = default;
    explicit Glide(float pitch) noexcept : from{pitch}, now{pitch}, to{pitch} {
    }

    void go(float pitch, std::uint64_t at, std::uint32_t rate) noexcept {
        if (pitch == to) {
            return;
        }
        // Told twice at one frame, as where a bus and the one above it are driven, it is
        // there at once if it was the first time.
        const bool kAtOnce = !toldAt.has_value() ||
                             static_cast<float>(at - *toldAt) > kLongestTick * static_cast<float>(rate) ||
                             (at == *toldAt && now == to);
        toldAt = at;
        to = pitch;
        if (kAtOnce) {
            now = to;
            speed = 0;
        }
    }

    void pass(std::size_t frames, std::uint32_t rate) noexcept {
        from = now;
        if (now == to) {
            return;
        }
        const float kSeconds = static_cast<float>(frames) / static_cast<float>(rate);
        const float kKept = std::exp(-kPull * kSeconds);
        const float kOff = now - to;
        const float kTurned = speed + (kPull * kOff);
        const float kLeft = (kOff + (kTurned * kSeconds)) * kKept;
        speed = (speed - (kTurned * kPull * kSeconds)) * kKept;
        // Turned back on its way it stops where it is told and never goes past.
        const bool kThereNow =
            (kLeft < 0) != (kOff < 0) || (std::abs(kLeft) < kThere * to && std::abs(speed) < kThere * to * kPull);
        now = kThereNow ? to : to + kLeft;
        speed = kThereNow ? 0 : speed;
    }
};

/// How far a voice goes on in its clip with each frame of a block.
struct Steps {
    double first = 0;
    double more = 0;

    /// By its own pitch and its bus's, of a clip with `ratio` frames to one of the mix.
    Steps(const Glide& own, const Glide& bus, double ratio, std::size_t frames) noexcept
        : first{double{own.from} * double{bus.from} * ratio},
          more{((double{own.now} * double{bus.now} * ratio) - first) / static_cast<double>(frames)} {
    }

    [[nodiscard]] double at(std::size_t frame) const noexcept {
        return first + (more * static_cast<double>(frame));
    }
};

} // namespace rawframe::audio
