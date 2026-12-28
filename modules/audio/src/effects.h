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

/// A pitch shifter, Maul Audio's.
struct PitchShift;
struct PitchShiftRelease {
    void operator()(PitchShift* shift) const noexcept;
};

/// The most stages a phaser has.
inline constexpr std::size_t kMostPhaserStages = 12;

class EffectRuntime {
public:
    /// Everything the effect will hold, allocated now; it is run over at most
    /// `mostFrames` at a time.
    EffectRuntime(const Effect& effect, std::uint32_t rate, float shortestFade, std::size_t mostFrames);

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
    /// Lets go all it remembers, after a block that was no numbers: it goes on
    /// as if made anew, but for where its oscillator is.
    void mend() noexcept;

private:
    /// The effect itself, bypassed or not.
    void apply(float* buffer, const float* key, std::size_t frames) noexcept;
    void runDynamics(float* buffer, const float* key, std::size_t frames) noexcept;
    void runReverb(float* buffer, std::size_t frames) noexcept;
    void runSweep(float* buffer, std::size_t frames) noexcept;
    void runPhaser(float* buffer, std::size_t frames) noexcept;
    void runTremolo(float* buffer, std::size_t frames) noexcept;
    void runShaper(float* buffer, std::size_t frames) noexcept;
    void runCrusher(float* buffer, std::size_t frames) noexcept;
    void runPitch(float* buffer, std::size_t frames) noexcept;
    /// The oscillator, -1 to 1: the right channel a quarter cycle on, so
    /// the two sound apart.
    [[nodiscard]] float oscillator(std::size_t channel) const noexcept;
    /// Moves the oscillator on by a frame.
    void turn() noexcept;
    /// A reverb's tail's times and level from its parameters.
    void tune() noexcept;
    /// What an effect does with what comes in, which says how it leaves a bypass and
    /// comes back.
    enum class Nature : std::uint8_t {
        /// The sum of what it does to each part: what comes in may rise to it.
        Linear,
        /// Does more or less to it by how loud it is, so it is heard whole at every
        /// level but its own: what comes out of it rises.
        ByLevel,
        /// Gives what came in some time ago, and so goes on while it is bypassed.
        Late,
    };
    [[nodiscard]] Nature nature() const noexcept;
    /// Lets go the sound it holds, but not what waits in one that is late, the level it
    /// has measured nor how far its gate is open, and is at its parameters.
    void clear() noexcept;
    /// Takes a frame into the level a dynamics effect follows, in decibels, and
    /// moves its gate by it.
    [[nodiscard]] float measure(const float* frame, float threshold) noexcept;
    /// Hands a limiter's frame on `ahead_` frames later, by when the gain has come
    /// down over all of them to where the frame passes `ceiling` by nothing.
    void guard(float* frame, float ceiling) noexcept;

    Effect effect_;
    std::uint32_t rate_ = 0;
    /// What came in, kept over the block in which the effect is bypassed or
    /// comes back, and whether it was heard in the last.
    std::vector<float> dry_;
    bool heard_ = true;
    /// As last applied: a gain effect's gain or a dynamics effect's makeup, how
    /// much of an effect with a mix is heard, a feedback, a reverb's early gain, a
    /// sweep's depth and center, the decibels a signal is driven by, and a dynamics
    /// effect's curve.
    float appliedGain_ = 1;
    float appliedMix_ = 0;
    float appliedFeedback_ = 0;
    float appliedEarly_ = 0;
    float appliedDepth_ = 0;
    float appliedCenter_ = 0;
    float appliedDrive_ = 0;
    Dynamics appliedDynamics_;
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
    /// A limiter's look ahead, none for one keyed by another bus: over the last
    /// `ahead_` frames and this one, the frames, the share of each that may pass, and
    /// the least of those at each. The shares are whole numbers, `kWhole` for all of
    /// it, so their sum stays exact however long it runs.
    std::size_t ahead_ = 0;
    std::vector<float> waiting_;
    std::vector<std::uint32_t> shares_;
    std::vector<std::uint32_t> least_;
    std::uint64_t leastSum_ = 0;
    /// Where the next frame goes, and how long ago the least share came in.
    std::size_t next_ = 0;
    std::size_t leastAge_ = 0;
    /// Reverb: the pre-delay line (mono) and its early taps; the tail, Maul
    /// Audio's (none at a rate below what it takes), its params, and a
    /// step's send and first-order bed.
    std::vector<float> preDelay_;
    std::size_t preDelayFrames_ = 0;
    std::array<std::array<std::size_t, 6>, 2> tapFrames_{};
    std::unique_ptr<ReverbTail, ReverbTailRelease> tail_;
    /// The oscillator's place in its cycle, nought to one.
    double phase_ = 0;
    /// A phaser's stages, each channel's input and output a frame ago, and
    /// what it fed back.
    std::array<std::array<float, kMostPhaserStages>, 2> stageIn_{};
    std::array<std::array<float, kMostPhaserStages>, 2> stageOut_{};
    std::array<float, 2> phased_{};
    /// A bitcrusher's held samples, and the frames they are held for yet, less
    /// than nought by what the last were held too long.
    std::array<float, 2> crushed_{};
    float holding_ = 0;
    /// A pitch shift's shifter (none where it could not be made, which
    /// leaves the signal as it is); its dry signal is delayed by `lines_`
    /// to meet the shifted one.
    std::unique_ptr<PitchShift, PitchShiftRelease> pitch_;
};

} // namespace rawframe::audio
