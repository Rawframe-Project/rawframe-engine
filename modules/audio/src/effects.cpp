#include "effects.h"

#include <algorithm>
#include <cmath>
#include <maul-audio/reverb.h>
#include <numbers>

namespace rawframe::audio {

namespace {

/// The tail's high band falls this much faster at full damping.
constexpr float kMostDamping = 0.75F;
/// The longest pre-delay a layout gives, which the tail is made for.
constexpr float kLongestPreDelay = 0.5F;
/// The frames the tail runs a step at a time.
constexpr std::size_t kTailStep = 64;

/// Early reflections: six taps a channel, in milliseconds after the
/// pre-delay, falling away.
constexpr std::array<std::array<float, 6>, 2> kTapTimes = {{
    {7.1F, 11.3F, 17.9F, 23.3F, 31.7F, 41.3F},
    {8.3F, 13.7F, 19.1F, 27.1F, 35.3F, 44.9F},
}};
constexpr std::array<std::array<float, 6>, 2> kTapGains = {{
    {0.84F, 0.71F, 0.58F, 0.47F, 0.38F, 0.30F},
    {0.80F, 0.66F, 0.55F, 0.44F, 0.36F, 0.28F},
}};

/// Levels below this, in decibels, are silence to a dynamics processor.
constexpr float kFloor = -100;
/// An upwards compressor never raises what lies below 16-bit sound's floor,
/// nor by more than the loudest level a layout may set.
constexpr float kQuietest = -96;
constexpr float kMostBoost = 24;

/// How far ahead a limiter sees, in seconds, and so how much later a bus with one
/// is heard.
constexpr float kLooksAhead = 0.0015F;
/// All of a frame, as a limiter counts what share of it may pass.
constexpr std::uint32_t kWhole = 1U << 30U;

float decibelsOf(float gain) noexcept {
    return std::max(kFloor, 20.0F * std::log10(std::max(gain, 1e-5F)));
}

Biquad normalized(Biquad made, float a0) noexcept {
    made.b0 /= a0;
    made.b1 /= a0;
    made.b2 /= a0;
    made.a1 /= a0;
    made.a2 /= a0;
    return made;
}

/// Robert Bristow-Johnson's cookbook sections.
Biquad designFilter(const Effect& effect, std::uint32_t rate) noexcept {
    const float kCutoff = std::min(effect.cutoff, 0.45F * static_cast<float>(rate));
    const float kW0 = 2.0F * std::numbers::pi_v<float> * kCutoff / static_cast<float>(rate);
    const float kCos = std::cos(kW0);
    const float kAlpha = std::sin(kW0) / (2.0F * effect.resonance);
    Biquad made;
    switch (effect.shape) {
    case FilterShape::LowPass:
        made.b0 = (1 - kCos) / 2;
        made.b1 = 1 - kCos;
        made.b2 = (1 - kCos) / 2;
        break;
    case FilterShape::HighPass:
        made.b0 = (1 + kCos) / 2;
        made.b1 = -(1 + kCos);
        made.b2 = (1 + kCos) / 2;
        break;
    case FilterShape::BandPass:
        made.b0 = kAlpha;
        made.b1 = 0;
        made.b2 = -kAlpha;
        break;
    }
    made.a1 = -2 * kCos;
    made.a2 = 1 - kAlpha;
    return normalized(made, 1 + kAlpha);
}

Biquad designBand(const EqBand& band, std::uint32_t rate) noexcept {
    const float kFrequency = std::min(band.frequency, 0.45F * static_cast<float>(rate));
    const float kW0 = 2.0F * std::numbers::pi_v<float> * kFrequency / static_cast<float>(rate);
    const float kCos = std::cos(kW0);
    const float kAlpha = std::sin(kW0) / (2.0F * band.q);
    const float kA = std::pow(10.0F, band.gain / 40.0F);
    const float kShelf = 2.0F * std::sqrt(kA) * kAlpha;
    Biquad made;
    switch (band.shape) {
    case BandShape::Peak:
        made.b0 = 1 + (kAlpha * kA);
        made.b1 = -2 * kCos;
        made.b2 = 1 - (kAlpha * kA);
        made.a1 = -2 * kCos;
        made.a2 = 1 - (kAlpha / kA);
        return normalized(made, 1 + (kAlpha / kA));
    case BandShape::Notch:
        made.b0 = 1;
        made.b1 = -2 * kCos;
        made.b2 = 1;
        made.a1 = -2 * kCos;
        made.a2 = 1 - kAlpha;
        return normalized(made, 1 + kAlpha);
    case BandShape::LowShelf:
        made.b0 = kA * ((kA + 1) - ((kA - 1) * kCos) + kShelf);
        made.b1 = 2 * kA * ((kA - 1) - ((kA + 1) * kCos));
        made.b2 = kA * ((kA + 1) - ((kA - 1) * kCos) - kShelf);
        made.a1 = -2 * ((kA - 1) + ((kA + 1) * kCos));
        made.a2 = (kA + 1) + ((kA - 1) * kCos) - kShelf;
        return normalized(made, (kA + 1) + ((kA - 1) * kCos) + kShelf);
    case BandShape::HighShelf:
        made.b0 = kA * ((kA + 1) + ((kA - 1) * kCos) + kShelf);
        made.b1 = -2 * kA * ((kA - 1) + ((kA + 1) * kCos));
        made.b2 = kA * ((kA + 1) + ((kA - 1) * kCos) - kShelf);
        made.a1 = 2 * ((kA - 1) - ((kA + 1) * kCos));
        made.a2 = (kA + 1) - ((kA - 1) * kCos) - kShelf;
        return normalized(made, (kA + 1) - ((kA - 1) * kCos) + kShelf);
    }
    return made;
}

/// The change, in decibels, a static curve makes to a level of `level`
/// decibels: slope `slope` above the threshold, or below it, with a
/// quadratic knee `knee` decibels wide centred on it.
float above(float level, float threshold, float knee, float slope) noexcept {
    const float kOver = level - threshold;
    if (2 * kOver < -knee) {
        return 0;
    }
    if (knee > 0 && 2 * std::abs(kOver) <= knee) {
        const float kInto = kOver + (knee / 2);
        return (slope - 1) * kInto * kInto / (2 * knee);
    }
    return (slope - 1) * kOver;
}

float below(float level, float threshold, float knee, float slope) noexcept {
    const float kOver = level - threshold;
    if (2 * kOver > knee) {
        return 0;
    }
    if (knee > 0 && 2 * std::abs(kOver) <= knee) {
        const float kInto = kOver - (knee / 2);
        return -(slope - 1) * kInto * kInto / (2 * knee);
    }
    return (slope - 1) * kOver;
}

float coefficient(float seconds, std::uint32_t rate) noexcept {
    return std::exp(-1.0F / (seconds * static_cast<float>(rate)));
}

std::size_t framesOf(float seconds, std::uint32_t rate) noexcept {
    return static_cast<std::size_t>(std::lround(seconds * static_cast<float>(rate)));
}

} // namespace

/// Maul Audio's reverb, what it is told, and a step's send and its
/// first-order bed (W, Y, Z then X, a step each).
struct ReverbTail {
    maudReverb* reverb = nullptr;
    maudReverbParams params{};
    std::array<float, kTailStep> send{};
    std::array<float, 4 * kTailStep> bed{};

    ReverbTail() = default;
    ReverbTail(const ReverbTail&) = delete;
    ReverbTail& operator=(const ReverbTail&) = delete;
    ~ReverbTail() {
        maudDestroyReverb(reverb);
    }
};

void Section::run(float* buffer, std::size_t frames) noexcept {
    const auto kShare = 1.0F / static_cast<float>(frames);
    const bool kMoves = by != to;
    const Biquad kFrom = by;
    for (std::size_t frame = 0; frame < frames; ++frame) {
        if (kMoves) {
            const float kInto = kShare * static_cast<float>(frame);
            by = {.b0 = std::lerp(kFrom.b0, to.b0, kInto),
                  .b1 = std::lerp(kFrom.b1, to.b1, kInto),
                  .b2 = std::lerp(kFrom.b2, to.b2, kInto),
                  .a1 = std::lerp(kFrom.a1, to.a1, kInto),
                  .a2 = std::lerp(kFrom.a2, to.a2, kInto)};
        }
        for (std::size_t channel = 0; channel < 2; ++channel) {
            float& sample = buffer[(frame * 2) + channel];
            const float kY = (by.b0 * sample) + z1[channel];
            z1[channel] = (by.b1 * sample) - (by.a1 * kY) + z2[channel];
            z2[channel] = (by.b2 * sample) - (by.a2 * kY);
            sample = kY;
        }
    }
    by = to;
}

EffectRuntime::EffectRuntime(const Effect& effect, std::uint32_t rate, float shortestFade, std::size_t mostFrames)
    : effect_(effect), rate_(rate), dry_(mostFrames * 2), heard_(!effect.bypass) {
    switch (effect.type) {
    case EffectType::Gain:
        break;
    case EffectType::Filter: {
        const Biquad kDesigned = designFilter(effect, rate);
        sections_.assign(effect.slope == 24 ? 2 : 1, Section{.by = kDesigned, .to = kDesigned});
        break;
    }
    case EffectType::Delay:
        delayFrames_ = {framesOf(effect.time, rate), framesOf(effect.time + effect.offset, rate)};
        for (std::vector<float>& line : lines_) {
            line.assign(framesOf(effect.time + effect.offset, rate) + 1, 0.0F);
        }
        break;
    case EffectType::ParametricEq:
        for (const EqBand& band : effect.bands) {
            const Biquad kDesigned = designBand(band, rate);
            sections_.push_back(Section{.by = kDesigned, .to = kDesigned});
        }
        break;
    case EffectType::Dynamics:
        attack_ = coefficient(effect.dynamics.attack, rate);
        release_ = coefficient(effect.dynamics.release, rate);
        gateStep_ = 1.0F - coefficient(shortestFade, rate);
        if (effect.dynamics.processor == Processor::Limiter && !effect.dynamics.key.has_value()) {
            ahead_ = framesOf(kLooksAhead, rate);
            waiting_.resize((ahead_ + 1) * 2);
            shares_.resize(ahead_ + 1);
            least_.resize(ahead_ + 1);
        }
        break;
    case EffectType::Reverb: {
        const Reverb& reverb = effect.reverb;
        std::size_t longestTap = 0;
        for (std::size_t channel = 0; channel < 2; ++channel) {
            for (std::size_t tap = 0; tap < kTapTimes[channel].size(); ++tap) {
                tapFrames_[channel][tap] = framesOf(kTapTimes[channel][tap] / 1000.0F, rate);
                longestTap = std::max(longestTap, tapFrames_[channel][tap]);
            }
        }
        // The tail, Maul Audio's, which takes every rate a mixer runs at:
        // a tail it could not make (no memory) leaves the reverb its early
        // reflections alone.
        maudReverbDef def = maudDefaultReverbDef();
        def.sampleRate = rate;
        def.maxDelay = kLongestPreDelay;
        maudReverb* made = nullptr;
        if (maudCreateReverb(&def, &made) == maud_success) {
            tail_.reset(new ReverbTail);
            tail_->reverb = made;
        }
        tune();
        preDelayFrames_ = framesOf(reverb.preDelay, rate);
        preDelay_.assign(preDelayFrames_ + longestTap + 1, 0.0F);
        break;
    }
    }
    mend();
}

void ReverbTailRelease::operator()(ReverbTail* tail) const noexcept {
    delete tail;
}

void EffectRuntime::tune() noexcept {
    const Reverb& reverb = effect_.reverb;
    // The tail falls in the decay time below and through the middle; its
    // highs faster as it is damped. Its level is the late level.
    if (tail_ != nullptr) {
        const float kHigh = std::max(0.1F, reverb.decay * (1.0F - (kMostDamping * reverb.damping)));
        const float kLevel = std::clamp(reverb.late, -96.0F, 24.0F);
        for (std::size_t band = 0; band < MAUD_BANDS; ++band) {
            tail_->params.reverbTime[band] = band + 1 == MAUD_BANDS ? kHigh : reverb.decay;
            tail_->params.level[band] = kLevel;
        }
        tail_->params.delay = std::clamp(reverb.preDelay, 0.0F, kLongestPreDelay);
    }
}

void EffectRuntime::clear() noexcept {
    appliedGain_ = gainOf(effect_.type == EffectType::Dynamics ? effect_.dynamics.makeup : effect_.level);
    appliedMix_ = effect_.type == EffectType::Reverb ? effect_.reverb.mix : effect_.mix;
    appliedFeedback_ = effect_.feedback;
    appliedEarly_ = gainOf(effect_.reverb.early);
    appliedDynamics_ = effect_.dynamics;
    for (Section& section : sections_) {
        section = {.by = section.to, .to = section.to};
    }
    for (std::vector<float>& line : lines_) {
        std::ranges::fill(line, 0.0F);
    }
    std::ranges::fill(preDelay_, 0.0F);
    if (tail_ != nullptr) {
        // Refused for no reverb alone, and there is one.
        static_cast<void>(maudReverb_Reset(tail_->reverb));
    }
}

void EffectRuntime::mend() noexcept {
    clear();
    std::ranges::fill(waiting_, 0.0F);
    std::ranges::fill(shares_, kWhole);
    std::ranges::fill(least_, kWhole);
    leastSum_ = std::uint64_t{kWhole} * least_.size();
    leastAge_ = 0;
    held_ = 0;
    envelope_ = 0;
    gate_ = 0;
}

void EffectRuntime::set(EffectParameter parameter, std::size_t band, float value) noexcept {
    using enum EffectParameter;
    Effect& effect = effect_;
    switch (parameter) {
    case Bypass:
        effect.bypass = value != 0;
        return;
    case Level:
        effect.level = value;
        return;
    case Cutoff:
    case Resonance: {
        (parameter == Cutoff ? effect.cutoff : effect.resonance) = value;
        // New coefficients; each section keeps what it holds.
        const Biquad kDesigned = designFilter(effect, rate_);
        for (Section& section : sections_) {
            section.to = kDesigned;
        }
        return;
    }
    case Feedback:
        effect.feedback = value;
        return;
    case Mix:
        (effect.type == EffectType::Reverb ? effect.reverb.mix : effect.mix) = value;
        return;
    case BandFrequency:
    case BandGain:
    case BandQ: {
        EqBand& written = effect.bands[band];
        (parameter == BandFrequency ? written.frequency : parameter == BandGain ? written.gain : written.q) = value;
        sections_[band].to = designBand(written, rate_);
        return;
    }
    case Threshold:
        effect.dynamics.threshold = value;
        return;
    case Ratio:
        effect.dynamics.ratio = value;
        return;
    case Attack:
        effect.dynamics.attack = value;
        attack_ = coefficient(value, rate_);
        return;
    case Release:
        effect.dynamics.release = value;
        release_ = coefficient(value, rate_);
        return;
    case Makeup:
        effect.dynamics.makeup = value;
        return;
    case Knee:
        effect.dynamics.knee = value;
        return;
    case Decay:
        effect.reverb.decay = value;
        break;
    case Early:
        effect.reverb.early = value;
        break;
    case Late:
        effect.reverb.late = value;
        break;
    case Damping:
        effect.reverb.damping = value;
        break;
    }
    tune();
}

void EffectRuntime::run(float* buffer, const float* key, std::size_t frames) noexcept {
    const bool kHeard = !effect_.bypass;
    if (kHeard == heard_) {
        if (kHeard) {
            apply(buffer, key, frames);
        } else if (ahead_ > 0) {
            // What it has waiting goes on too: empty, it would come back with a silence
            // and a step.
            std::copy_n(buffer, frames * 2, dry_.begin());
            apply(dry_.data(), key, frames);
        } else if (effect_.type == EffectType::Dynamics) {
            // It listens on: measured only from when it comes back, the level would
            // leave the makeup heard whole until the attack has caught up, and a gate
            // shut in a silence would open into a sound that has long begun.
            for (std::size_t frame = 0; frame < frames; ++frame) {
                static_cast<void>(measure((key != nullptr ? key : buffer) + (frame * 2), effect_.dynamics.threshold));
            }
        }
        return;
    }
    // Bypassed, or no longer: from one to the other across the block, and from
    // then on no sound is left in it, so no old tail is heard when it comes back.
    std::copy_n(buffer, frames * 2, dry_.begin());
    apply(buffer, key, frames);
    const float kStep = 1.0F / static_cast<float>(frames);
    for (std::size_t sample = 0; sample < frames * 2; ++sample) {
        const float kInto = kStep * static_cast<float>(sample / 2);
        buffer[sample] = std::lerp(dry_[sample], buffer[sample], kHeard ? kInto : 1.0F - kInto);
    }
    heard_ = kHeard;
    if (!kHeard) {
        clear();
    }
}

void EffectRuntime::apply(float* buffer, const float* key, std::size_t frames) noexcept {
    const Effect& effect = effect_;
    switch (effect.type) {
    case EffectType::Gain: {
        // A level written while playing moves across the block, never in
        // one step.
        const float kTarget = gainOf(effect.level);
        const float kStep = (kTarget - appliedGain_) / static_cast<float>(frames);
        for (std::size_t frame = 0; frame < frames; ++frame) {
            const float kGain = appliedGain_ + (kStep * static_cast<float>(frame));
            buffer[frame * 2] *= kGain;
            buffer[(frame * 2) + 1] *= kGain;
        }
        appliedGain_ = kTarget;
        break;
    }
    case EffectType::Filter:
    case EffectType::ParametricEq:
        for (Section& section : sections_) {
            section.run(buffer, frames);
        }
        break;
    case EffectType::Delay: {
        const std::size_t kLength = lines_[0].size();
        const float kMixStep = (effect.mix - appliedMix_) / static_cast<float>(frames);
        const float kFeedbackStep = (effect.feedback - appliedFeedback_) / static_cast<float>(frames);
        for (std::size_t frame = 0; frame < frames; ++frame) {
            const float kMix = appliedMix_ + (kMixStep * static_cast<float>(frame));
            const float kFeedback = appliedFeedback_ + (kFeedbackStep * static_cast<float>(frame));
            for (std::size_t channel = 0; channel < 2; ++channel) {
                std::vector<float>& line = lines_[channel];
                const std::size_t kRead = (written_ + kLength - delayFrames_[channel]) % kLength;
                const float kDelayed = line[kRead];
                const float kDry = buffer[(frame * 2) + channel];
                line[written_] = kDry + (kDelayed * kFeedback);
                buffer[(frame * 2) + channel] = (kDry * (1 - kMix)) + (kDelayed * kMix);
            }
            written_ = (written_ + 1) % kLength;
        }
        appliedMix_ = effect.mix;
        appliedFeedback_ = effect.feedback;
        break;
    }
    case EffectType::Dynamics:
        runDynamics(buffer, key, frames);
        break;
    case EffectType::Reverb:
        runReverb(buffer, frames);
        break;
    }
}

float EffectRuntime::measure(const float* frame, float threshold) noexcept {
    // Both channels' peak, so the two move together, through a smooth
    // decoupled peak detector (Giannoulis, Massberg, and Reiss, 2012):
    // the peak is held and falls at the release, and the level follows
    // it at the attack, so a steady tone reads at its peak.
    const float kPeak = std::max(std::abs(frame[0]), std::abs(frame[1]));
    held_ = std::max(kPeak, (release_ * held_) + ((1 - release_) * kPeak));
    envelope_ = (attack_ * envelope_) + ((1 - attack_) * held_);
    const float kLevel = decibelsOf(envelope_);
    // A gate is open or shut, moving over the mixer's shortest fade so it
    // never clicks.
    const float kOpen = kLevel >= threshold ? 1.0F : 0.0F;
    gate_ += (kOpen - gate_) * gateStep_;
    return kLevel;
}

void EffectRuntime::guard(float* frame, float ceiling) noexcept {
    // Each frame leaves by the mean of the least shares of as many frames as it
    // waited, and its own share is among those each of them is the least of: so the
    // mean is no more than its own, and moves in no step.
    const std::size_t kLength = shares_.size();
    const float kPeak = std::max(std::abs(frame[0]), std::abs(frame[1]));
    const std::uint32_t kShare =
        kPeak > ceiling ? static_cast<std::uint32_t>(static_cast<double>(ceiling) / kPeak * kWhole) : kWhole;
    const std::size_t kNow = next_;
    const std::uint32_t kBefore = least_[(kNow + kLength - 1) % kLength];
    shares_[kNow] = kShare;
    std::uint32_t least = kBefore;
    ++leastAge_;
    if (kShare <= least) {
        least = kShare;
        leastAge_ = 0;
    } else if (leastAge_ >= kLength) {
        // It has left: the least of what is there now, the newest of them.
        least = kWhole;
        for (std::size_t age = kLength; age-- > 0;) {
            const std::uint32_t kThen = shares_[(kNow + kLength - age) % kLength];
            if (kThen <= least) {
                least = kThen;
                leastAge_ = age;
            }
        }
    }
    leastSum_ += least;
    leastSum_ -= least_[kNow];
    least_[kNow] = least;
    waiting_[kNow * 2] = frame[0];
    waiting_[(kNow * 2) + 1] = frame[1];
    next_ = (kNow + 1) % kLength;
    const auto kGain = static_cast<float>(static_cast<double>(leastSum_) /
                                          (static_cast<double>(kWhole) * static_cast<double>(kLength)));
    frame[0] = waiting_[next_ * 2] * kGain;
    frame[1] = waiting_[(next_ * 2) + 1] * kGain;
}

void EffectRuntime::runDynamics(float* buffer, const float* key, std::size_t frames) noexcept {
    // A curve or makeup written while playing moves across the block.
    const Dynamics& to = effect_.dynamics;
    const Dynamics kFrom = appliedDynamics_;
    Dynamics dynamics = to;
    const float* const kHeard = key != nullptr ? key : buffer;
    const float kMakeup = gainOf(to.makeup);
    const float kShare = 1.0F / static_cast<float>(frames);
    const bool kMoves = kFrom.threshold != to.threshold || kFrom.ratio != to.ratio || kFrom.knee != to.knee;
    for (std::size_t frame = 0; frame < frames; ++frame) {
        const float kInto = kShare * static_cast<float>(frame);
        if (kMoves) {
            dynamics.threshold = std::lerp(kFrom.threshold, to.threshold, kInto);
            dynamics.ratio = std::lerp(kFrom.ratio, to.ratio, kInto);
            dynamics.knee = std::lerp(kFrom.knee, to.knee, kInto);
        }
        const float kLevel = measure(kHeard + (frame * 2), dynamics.threshold);
        const float kRaised = std::lerp(appliedGain_, kMakeup, kInto);
        float gain = kRaised;
        switch (dynamics.processor) {
        case Processor::Compressor:
            gain *= gainOf(above(kLevel, dynamics.threshold, dynamics.knee, 1.0F / dynamics.ratio));
            break;
        case Processor::Limiter:
            gain *= gainOf(above(kLevel, dynamics.threshold, dynamics.knee, 0.0F));
            if (ahead_ > 0) {
                // What the attack is too slow for.
                buffer[frame * 2] *= gain;
                buffer[(frame * 2) + 1] *= gain;
                guard(buffer + (frame * 2), gainOf(dynamics.threshold) * kRaised);
                continue;
            }
            break;
        case Processor::Expander:
            gain *= gainOf(below(kLevel, dynamics.threshold, dynamics.knee, dynamics.ratio));
            break;
        case Processor::UpwardsCompressor: {
            const float kBoost = below(kLevel, dynamics.threshold, dynamics.knee, 1.0F / dynamics.ratio);
            gain *= gainOf(std::min({kBoost, kMostBoost, std::max(0.0F, kLevel - kQuietest)}));
            break;
        }
        case Processor::Gate:
            gain *= gate_;
            break;
        }
        buffer[frame * 2] *= gain;
        buffer[(frame * 2) + 1] *= gain;
    }
    appliedGain_ = kMakeup;
    appliedDynamics_ = to;
}

void EffectRuntime::runReverb(float* buffer, std::size_t frames) noexcept {
    const Reverb& reverb = effect_.reverb;
    const std::size_t kLength = preDelay_.size();
    const float kMixStep = (reverb.mix - appliedMix_) / static_cast<float>(frames);
    const float kEarly = gainOf(reverb.early);
    const float kEarlyStep = (kEarly - appliedEarly_) / static_cast<float>(frames);
    for (std::size_t start = 0; start < frames; start += kTailStep) {
        const std::size_t kStep = std::min(kTailStep, frames - start);
        float* const kBlock = buffer + (start * 2);
        // The tail's send, mono and undelayed: the tail delays it itself.
        std::array<float, kTailStep> send{};
        for (std::size_t frame = 0; frame < kStep; ++frame) {
            send[frame] = (kBlock[frame * 2] + kBlock[(frame * 2) + 1]) * 0.5F;
        }
        const float* bedW = nullptr;
        const float* bedY = nullptr;
        if (tail_ != nullptr) {
            ReverbTail& tail = *tail_;
            tail.send = send;
            tail.bed.fill(0.0F);
            const std::array<float*, 4> kBed = {tail.bed.data(),
                                                tail.bed.data() + kTailStep,
                                                tail.bed.data() + (2 * kTailStep),
                                                tail.bed.data() + (3 * kTailStep)};
            if (maudReverb_Process(
                    tail.reverb, &tail.params, tail.send.data(), kBed.data(), static_cast<std::uint32_t>(kStep)) ==
                maud_success) {
                bedW = kBed[0];
                bedY = kBed[1];
            }
        }
        for (std::size_t frame = 0; frame < kStep; ++frame) {
            preDelay_[written_] = send[frame];
            const auto kAgo = [this, kLength](std::size_t delay) {
                return preDelay_[(written_ + kLength - delay) % kLength];
            };
            // The first-order bed heard by two cardioids facing left and
            // right.
            const float kW = bedW != nullptr ? bedW[frame] : 0.0F;
            const float kY = bedY != nullptr ? bedY[frame] : 0.0F;
            const float kMix = appliedMix_ + (kMixStep * static_cast<float>(start + frame));
            const float kEarlyGain = appliedEarly_ + (kEarlyStep * static_cast<float>(start + frame));
            const std::array<float, 2> kLate = {0.5F * (kW + kY), 0.5F * (kW - kY)};
            for (std::size_t channel = 0; channel < 2; ++channel) {
                float early = 0;
                for (std::size_t tap = 0; tap < tapFrames_[channel].size(); ++tap) {
                    early += kTapGains[channel][tap] * kAgo(preDelayFrames_ + tapFrames_[channel][tap]);
                }
                float& sample = kBlock[(frame * 2) + channel];
                sample = (sample * (1 - kMix)) + (((early * kEarlyGain) + kLate[channel]) * kMix);
            }
            written_ = (written_ + 1) % kLength;
        }
    }
    appliedMix_ = reverb.mix;
    appliedEarly_ = kEarly;
}

} // namespace rawframe::audio
