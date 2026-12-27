#pragma once

// A bus's effects as the mix thread runs them: made with every buffer they
// will need on the owner's thread, then run without allocating, locking, or
// blocking.

#include "rawframe/audio/layout.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace rawframe::audio {

/// A second-order section's coefficients, the first of the denominator one.
struct Biquad {
    float b0 = 1;
    float b1 = 0;
    float b2 = 0;
    float a1 = 0;
    float a2 = 0;

    friend bool operator==(const Biquad&, const Biquad&) = default;
};

/// One such section, transposed direct form II, per channel.
struct Section {
    /// What it was last run by, and what it goes to over the next block: between
    /// two stable sections every one on the straight way is stable.
    Biquad by;
    Biquad to;
    std::array<float, 2> z1{};
    std::array<float, 2> z2{};

    void run(float* buffer, std::size_t frames) noexcept;
};

/// A reverb's tail: Maul Audio's where the module links it, none on the
/// web, where the page plays the sound.
struct ReverbTail;
struct ReverbTailRelease {
    void operator()(ReverbTail* tail) const noexcept;
};

class EffectRuntime {
public:
    /// Everything the effect will hold, allocated now.
    EffectRuntime(const Effect& effect, std::uint32_t rate, float shortestFade);

    /// Runs over `frames` frames of interleaved stereo in `buffer`; `key` is
    /// the keying bus's output for a dynamics effect keyed by one.
    void run(float* buffer, const float* key, std::size_t frames) noexcept;

    /// Writes a parameter the owner checked, recomputing what depends on
    /// it; allocates nothing.
    void set(EffectParameter parameter, std::size_t band, float value) noexcept;

    /// The bus a dynamics effect reads its level from, if not its own.
    [[nodiscard]] std::optional<std::size_t> key() const noexcept {
        return effect_.type == EffectType::Dynamics ? effect_.dynamics.key : std::nullopt;
    }

private:
    void runDynamics(float* buffer, const float* key, std::size_t frames) noexcept;
    void runReverb(float* buffer, std::size_t frames) noexcept;
    /// A reverb's tap gains and its tail's times and level from its
    /// parameters.
    void tune() noexcept;

    Effect effect_;
    std::uint32_t rate_ = 0;
    /// As last applied: a gain effect's gain, how much of a delay or reverb is
    /// heard, and a delay's feedback.
    float appliedGain_ = 1;
    float appliedMix_ = 0;
    float appliedFeedback_ = 0;
    /// A filter's sections, one for 12 dB an octave and two for 24; an
    /// equalizer's, one a band.
    std::vector<Section> sections_;
    /// A delay's lines, one a channel, and where the next sample goes.
    std::array<std::vector<float>, 2> lines_;
    std::size_t written_ = 0;
    std::array<std::size_t, 2> delayFrames_{};
    /// Dynamics: the peak held, the level followed, the gate's gain, and
    /// the coefficients.
    float held_ = 0;
    float envelope_ = 0;
    float gate_ = 0;
    float attack_ = 0;
    float release_ = 0;
    float gateStep_ = 0;
    /// Reverb: the pre-delay line (mono) and its early taps; the tail, Maul
    /// Audio's (none at a rate below what it takes), its params, and a
    /// step's send and first-order bed.
    std::vector<float> preDelay_;
    std::size_t preDelayFrames_ = 0;
    std::array<std::array<std::size_t, 6>, 2> tapFrames_{};
    std::array<std::array<float, 6>, 2> tapGains_{};
    std::unique_ptr<ReverbTail, ReverbTailRelease> tail_;
};

} // namespace rawframe::audio
