#pragma once

// What a mixer's buses are read by: how loud each is, and the octave bands of those
// asked for. The mix thread hears each bus's block into them; any thread reads them.

#include "rawframe/audio/mixer.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

struct maudSpectrumAnalyzer;

namespace rawframe::audio {

/// A bus's block as its fader leaves it: its frames, two channels each, and each
/// channel's highest level and sum of squares.
struct HeardBlock {
    const float* samples = nullptr;
    std::size_t frames = 0;
    std::array<float, 2> peak{};
    std::array<float, 2> power{};
};

class Readings {
public:
    Readings(std::size_t buses, std::uint32_t rate);
    Readings(const Readings&) = delete;
    Readings& operator=(const Readings&) = delete;
    ~Readings();

    /// The owner's: bus `bus`'s analyzer, made and kept until these go; the one it has
    /// where it has one, and null where none could be made. The mix thread uses it once
    /// it was given to `read`.
    [[nodiscard]] maudSpectrumAnalyzer* analyzerOf(std::size_t bus);
    /// The mix thread's: reads the bus's bands with `analyzer` from its next block on.
    void read(std::size_t bus, maudSpectrumAnalyzer* analyzer) noexcept;
    /// The mix thread's: hears a bus's block; one past what a float holds moves its meter alone.
    void hear(std::size_t bus, const HeardBlock& block) noexcept;

    [[nodiscard]] BusMeter meter(std::size_t bus) const noexcept;
    [[nodiscard]] BusLevel level(std::size_t bus) const noexcept;
    [[nodiscard]] std::array<float, kSpectrumBands> bands(std::size_t bus) const noexcept;

private:
    struct Reading {
        std::array<std::atomic<float>, 2> peak{};
        std::array<std::atomic<float>, 2> rms{};
        std::atomic<float> fallingPeak{0};
        std::atomic<float> meanSquare{0};
        std::array<std::atomic<float>, kSpectrumBands> bands{};
        maudSpectrumAnalyzer* analyzer = nullptr;
    };

    std::size_t buses_;
    std::uint32_t rate_;
    std::unique_ptr<Reading[]> readings_;
    std::vector<maudSpectrumAnalyzer*> analyzers_;
    /// The octave bands below half the rate, and their edges.
    std::array<float, kSpectrumBands + 1> edges_{};
    std::uint32_t bands_ = 1;
};

} // namespace rawframe::audio
