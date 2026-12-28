// The effects against what they are meant to do, measured through the
// mixer: an equalizer's bands at their frequencies and nowhere else, each
// dynamics processor's static curve with its knee, makeup, and a key from
// another bus, and a reverb's pre-delay, early taps, and decay time; and that
// nothing written while they play is heard as a step.

#include "rawframe/audio/errors.h"
#include "rawframe/audio/mixer.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <numbers>
#include <vector>

using namespace rawframe;
using namespace rawframe::audio;

namespace {

constexpr std::uint32_t kRate = 48'000;

Layout master(std::vector<Effect> effects) {
    Layout made;
    made.buses.push_back(
        Bus{.id = 1, .name = "master", .role = Role::Master, .effects = std::move(effects), .parent = 0});
    return made;
}

/// A stereo clip, both channels alike, so a centred play is heard as is.
std::shared_ptr<const Clip> sine(float hertz, float amplitude, float seconds) {
    auto clip = std::make_shared<Clip>();
    clip->channels = 2;
    const auto kFrames = static_cast<std::size_t>(seconds * kRate);
    for (std::size_t frame = 0; frame < kFrames; ++frame) {
        const float kValue = amplitude * std::sin(2.0F * std::numbers::pi_v<float> * hertz * static_cast<float>(frame) /
                                                  static_cast<float>(kRate));
        clip->samples.push_back(kValue);
        clip->samples.push_back(kValue);
    }
    return clip;
}

std::shared_ptr<const Clip> impulse(std::uint32_t rate = kRate) {
    auto clip = std::make_shared<Clip>();
    clip->channels = 2;
    clip->rate = rate;
    clip->samples = {1.0F, 1.0F, 0.0F, 0.0F};
    return clip;
}

std::vector<float> render(Mixer& mixer, float seconds, std::uint32_t rate = kRate) {
    std::vector<float> out(static_cast<std::size_t>(seconds * static_cast<float>(rate)) * 2);
    mixer.render(out);
    return out;
}

float decibels(float value) {
    return 20.0F * std::log10(std::max(value, 1e-9F));
}

/// The left channel's peak over the last `seconds` of `out`, in decibels.
float peakAtEnd(const std::vector<float>& out, float seconds) {
    const std::size_t kFrom = out.size() - (static_cast<std::size_t>(seconds * kRate) * 2);
    float peak = 0;
    for (std::size_t index = kFrom; index < out.size(); index += 2) {
        peak = std::max(peak, std::abs(out[index]));
    }
    return decibels(peak);
}

/// The left channel's root mean square from `from` to `to` seconds.
float rmsBetween(const std::vector<float>& out, float from, float to, std::uint32_t rate = kRate) {
    double power = 0;
    std::size_t count = 0;
    const auto kRateF = static_cast<float>(rate);
    for (auto frame = static_cast<std::size_t>(from * kRateF); frame < static_cast<std::size_t>(to * kRateF); ++frame) {
        power += static_cast<double>(out[frame * 2]) * out[frame * 2];
        ++count;
    }
    return decibels(static_cast<float>(std::sqrt(power / static_cast<double>(count))));
}

/// What `effects` do to a sine of `hertz` at `amplitude`, in decibels, once
/// settled.
float change(const std::vector<Effect>& effects, float hertz, float amplitude = 0.25F) {
    const auto kMeasure = [&](std::vector<Effect> chain) {
        auto mixer = *Mixer::create(master(std::move(chain)), {});
        static_cast<void>(mixer->play(sine(hertz, amplitude, 1.0F), {.bus = 0}));
        return peakAtEnd(render(*mixer, 0.6F), 0.2F);
    };
    return kMeasure(effects) - kMeasure({});
}

bool near(float value, float expected, float tolerance) {
    const bool kNear = std::abs(value - expected) <= tolerance;
    if (!kNear) {
        std::fprintf(stderr, "  %.3f, expected %.3f within %.3f\n", value, expected, tolerance);
    }
    return kNear;
}

Effect eq(std::vector<EqBand> bands) {
    return Effect{.type = EffectType::ParametricEq, .bands = std::move(bands)};
}

Effect dynamics(Dynamics parameters) {
    return Effect{.type = EffectType::Dynamics, .dynamics = parameters};
}

Effect reverb(Reverb parameters) {
    return Effect{.type = EffectType::Reverb, .reverb = parameters};
}

} // namespace

RAWFRAME_TEST(EqualizerBandsActAtTheirFrequencies) {
    const Effect kPeak = eq({{.shape = BandShape::Peak, .frequency = 1000, .gain = 12, .q = 1}});
    RAWFRAME_EXPECT(near(change({kPeak}, 1000), 12, 0.3F));
    RAWFRAME_EXPECT(near(change({kPeak}, 60), 0, 0.5F));
    const Effect kLow = eq({{.shape = BandShape::LowShelf, .frequency = 200, .gain = -12}});
    RAWFRAME_EXPECT(near(change({kLow}, 30), -12, 1));
    RAWFRAME_EXPECT(near(change({kLow}, 5000), 0, 0.3F));
    const Effect kHigh = eq({{.shape = BandShape::HighShelf, .frequency = 4000, .gain = 6}});
    RAWFRAME_EXPECT(near(change({kHigh}, 16000), 6, 1));
    RAWFRAME_EXPECT(near(change({kHigh}, 200), 0, 0.3F));
    const Effect kNotch = eq({{.shape = BandShape::Notch, .frequency = 1000, .q = 4}});
    RAWFRAME_EXPECT(change({kNotch}, 1000) < -30);
    RAWFRAME_EXPECT(near(change({kNotch}, 250), 0, 0.3F));
    // Bands add up, in order.
    const Effect kBoth = eq({{.shape = BandShape::Peak, .frequency = 1000, .gain = 6, .q = 1},
                             {.shape = BandShape::Peak, .frequency = 1000, .gain = -6, .q = 1}});
    RAWFRAME_EXPECT(near(change({kBoth}, 1000), 0, 0.2F));
    // A bypassed equalizer does nothing.
    Effect bypassed = kPeak;
    bypassed.bypass = true;
    RAWFRAME_EXPECT(near(change({bypassed}, 1000), 0, 0.01F));
}

RAWFRAME_TEST(WhatIsNoNumberLeavesNoEffectSpoiled) {
    const auto kBroken = [](float seconds) {
        auto clip = std::make_shared<Clip>(*sine(500, 0.5F, seconds));
        clip->samples[200] = std::numeric_limits<float>::quiet_NaN();
        return std::shared_ptr<const Clip>{std::move(clip)};
    };
    // A tone after one such sample is what it is in a mixer that heard none.
    const std::vector<Effect> kEffects = {
        Effect{.type = EffectType::Filter, .cutoff = 2000},
        eq({{.shape = BandShape::Peak, .frequency = 1000, .gain = 12, .q = 1}}),
        Effect{.type = EffectType::Delay, .time = 0.01F, .feedback = 0.5F},
        dynamics({.processor = Processor::Limiter, .threshold = -12}),
        dynamics({.processor = Processor::Gate, .threshold = -40}),
        reverb({}),
    };
    for (const Effect& effect : kEffects) {
        const auto kAfter = [&effect](const std::shared_ptr<const Clip>& first) {
            auto mixer = *Mixer::create(master({effect}), {});
            if (first != nullptr) {
                RAWFRAME_EXPECT(mixer->play(first, {.bus = 0}).has_value());
            }
            const std::vector<float> kBefore = render(*mixer, 0.0053F);
            RAWFRAME_EXPECT(std::ranges::all_of(kBefore, [](float each) {
                return std::isfinite(each);
            }));
            RAWFRAME_EXPECT(first == nullptr || mixer->pastFullScale().broken > 0);
            RAWFRAME_EXPECT(mixer->play(sine(1000, 0.5F, 0.5F), {.bus = 0}).has_value());
            return render(*mixer, 0.2F);
        };
        RAWFRAME_EXPECT(kAfter(kBroken(0.005F)) == kAfter(nullptr));
    }
    // A voice's own filter goes on too, and the bus is silent for a block alone.
    auto mixer = *Mixer::create(master({}), {});
    RAWFRAME_EXPECT(mixer->play(kBroken(0.5F), {.bus = 0, .airDistance = 30}).has_value());
    RAWFRAME_EXPECT(peakAtEnd(render(*mixer, 0.2F), 0.1F) > -10);
}

RAWFRAME_TEST(DynamicsFollowTheirCurves) {
    // A 0 dB sine through a 4:1 compressor at -20 dB comes out at -15 dB.
    RAWFRAME_EXPECT(near(
        change({dynamics({.processor = Processor::Compressor, .threshold = -20, .ratio = 4})}, 1000, 1.0F), -15, 1));
    // Below its threshold a compressor leaves a sound alone, but for makeup.
    RAWFRAME_EXPECT(near(
        change({dynamics({.processor = Processor::Compressor, .threshold = -20, .makeup = 6})}, 1000, 0.03F), 6, 0.3F));
    // A limiter holds a 0 dB sine at its threshold.
    const float kLimited = change({dynamics({.processor = Processor::Limiter, .threshold = -6})}, 1000, 1.0F);
    RAWFRAME_EXPECT(near(kLimited, -6, 1));
    // A knee twelve decibels wide takes a quarter of its half-width off a
    // sound at the threshold, as the quadratic has it.
    const float kKneed =
        change({dynamics({.processor = Processor::Limiter, .threshold = -12, .knee = 12})}, 1000, 0.2512F);
    RAWFRAME_EXPECT(near(kKneed, -1.5F, 0.6F));
    // A 2:1 expander at -20 dB takes a -30 dB sine to -40 dB.
    RAWFRAME_EXPECT(
        near(change({dynamics({.processor = Processor::Expander, .threshold = -20, .ratio = 2})}, 1000, 0.0316F),
             -10,
             1.5F));
    // A gate at -40 dB shuts on -50 dB and passes -30 dB.
    const Effect kGate = dynamics({.processor = Processor::Gate, .threshold = -40});
    RAWFRAME_EXPECT(change({kGate}, 1000, 0.00316F) < -60);
    RAWFRAME_EXPECT(near(change({kGate}, 1000, 0.0316F), 0, 0.3F));
    // A 2:1 upwards compressor at -20 dB raises -40 dB to -30 dB.
    RAWFRAME_EXPECT(
        near(change({dynamics({.processor = Processor::UpwardsCompressor, .threshold = -20, .ratio = 2})}, 1000, 0.01F),
             10,
             1.5F));
}

RAWFRAME_TEST(ALimiterLetsNothingPastItsThreshold) {
    // A quiet tone with what an attack of a millisecond is too slow for: peaks of one
    // frame, some alone and some close together, and a loud tone from one frame to the
    // next, at the least rate a mixer runs at too.
    for (const std::uint32_t kAt : {8'000U, kRate}) {
        auto clip = std::make_shared<Clip>(*sine(330, 0.4F, 0.6F));
        clip->rate = kAt;
        clip->samples.resize(kAt);
        const std::size_t kFrames = clip->samples.size() / 2;
        for (std::size_t frame = kFrames / 5; frame < kFrames; ++frame) {
            const bool kPeak = frame % 997 == 0 || frame % 1'511 < 3 || frame % 2'003 == 40;
            const float kBy = frame >= kFrames * 4 / 5 ? 5.0F : kPeak ? 0.0F : 1.0F;
            for (std::size_t sample = frame * 2; sample < (frame * 2) + 2; ++sample) {
                clip->samples[sample] = kPeak ? (frame % 2 == 0 ? 1.9F : -2.6F) : clip->samples[sample] * kBy;
            }
        }
        const auto kThrough = [&](std::vector<Effect> chain) {
            auto mixer = *Mixer::create(master(std::move(chain)), {.rate = kAt});
            RAWFRAME_EXPECT(mixer->play(clip, {.bus = 0}).has_value());
            return render(*mixer, 0.5F, kAt);
        };
        const std::vector<float> kPlain = kThrough({});
        const std::vector<float> kHeld =
            kThrough({dynamics({.processor = Processor::Limiter, .threshold = -1, .attack = 0.001F})});
        const float kCeiling = std::pow(10.0F, -1.0F / 20.0F);
        const float kTop = std::abs(*std::ranges::max_element(kHeld, {}, [](float each) {
            return std::abs(each);
        }));
        const float kCame = std::abs(*std::ranges::max_element(kPlain, {}, [](float each) {
            return std::abs(each);
        }));
        std::printf("%u Hz: %.3f comes in, %.4f goes out of %.4f\n",
                    kAt,
                    static_cast<double>(kCame),
                    static_cast<double>(kTop),
                    static_cast<double>(kCeiling));
        RAWFRAME_EXPECT(kCame > 1.8F && kTop <= kCeiling * 1.00001F && kTop > kCeiling * 0.95F);
        // What is below it is as it was, a millisecond and a half later.
        const std::size_t kLater = static_cast<std::size_t>(kAt) * 3 / 2'000 * 2;
        const std::size_t kQuiet = kFrames / 5 * 2 - kLater;
        RAWFRAME_EXPECT(std::equal(kPlain.begin(),
                                   kPlain.begin() + static_cast<std::ptrdiff_t>(kQuiet),
                                   kHeld.begin() + static_cast<std::ptrdiff_t>(kLater)));
    }
}

RAWFRAME_TEST(AKeyFromAnotherBusDucksABus) {
    // The music is compressed by the voice's level: quiet music under no
    // voice is left alone, and falls when the voice speaks.
    Layout layout = master({});
    layout.buses.push_back(
        Bus{.id = 2,
            .name = "music",
            .role = Role::Music,
            .effects = {dynamics({.processor = Processor::Compressor, .threshold = -30, .ratio = 10, .key = 2})},
            .parent = 0});
    layout.buses.push_back(Bus{.id = 3, .name = "voice", .role = Role::Voice, .parent = 0});
    auto mixer = *Mixer::create(layout, {});
    static_cast<void>(mixer->play(sine(500, 0.1F, 2.0F), {.bus = 1}));
    static_cast<void>(render(*mixer, 0.3F));
    const float kAlone = decibels(mixer->meter(1).peakLeft);
    static_cast<void>(mixer->play(sine(1000, 1.0F, 1.0F), {.bus = 2}));
    static_cast<void>(render(*mixer, 0.3F));
    const float kDucked = decibels(mixer->meter(1).peakLeft);
    RAWFRAME_EXPECT(near(kAlone, -20, 0.3F));
    // 0 dB is 30 over the threshold, less a tenth: 27 dB down.
    RAWFRAME_EXPECT(near(kDucked - kAlone, -27, 1.5F));
}

RAWFRAME_TEST(AReverbWaitsReflectsAndDecays) {
    const auto kImpulse = [](Reverb parameters) {
        auto mixer = *Mixer::create(master({reverb(parameters)}), {});
        static_cast<void>(mixer->play(impulse(), {.bus = 0}));
        return render(*mixer, 1.5F);
    };
    // Wet only, no early reflections: nothing before the pre-delay, then a
    // tail falling 60 dB a decay time, here a second.
    const std::vector<float> kTail = kImpulse({.decay = 1, .preDelay = 0.05F, .early = -96, .damping = 0, .mix = 1});
    const auto kBefore = static_cast<std::size_t>(0.05F * kRate) * 2;
    RAWFRAME_EXPECT(std::all_of(kTail.begin(), kTail.begin() + static_cast<std::ptrdiff_t>(kBefore), [](float value) {
        return std::abs(value) < 1e-6F;
    }));
    RAWFRAME_EXPECT(std::ranges::all_of(kTail, [](float value) {
        return std::isfinite(value);
    }));
    RAWFRAME_EXPECT(near(rmsBetween(kTail, 0.7F, 0.8F) - rmsBetween(kTail, 0.2F, 0.3F), -30, 6));
    // Twice the decay falls half as fast.
    const std::vector<float> kLonger = kImpulse({.decay = 2, .preDelay = 0.05F, .early = -96, .damping = 0, .mix = 1});
    RAWFRAME_EXPECT(near(rmsBetween(kLonger, 0.7F, 0.8F) - rmsBetween(kLonger, 0.2F, 0.3F), -15, 4));
    // The two channels' tails differ.
    bool differ = false;
    for (std::size_t index = kBefore; index + 1 < kTail.size(); index += 2) {
        differ = differ || kTail[index] != kTail[index + 1];
    }
    RAWFRAME_EXPECT(differ);

    // Early reflections only: the first sound on the left is its first tap,
    // 7.1 ms after the pre-delay.
    const std::vector<float> kEarly = kImpulse({.decay = 1, .preDelay = 0.02F, .early = 0, .late = -96, .mix = 1});
    std::size_t first = 0;
    while (first < kEarly.size() / 2 && std::abs(kEarly[first * 2]) < 0.01F) {
        ++first;
    }
    RAWFRAME_EXPECT(first == static_cast<std::size_t>(std::lround(0.02F * kRate)) +
                                 static_cast<std::size_t>(std::lround(0.0071F * kRate)));
    RAWFRAME_EXPECT(near(kEarly[first * 2], 0.84F, 0.01F));

    // Dry only, it is not there.
    RAWFRAME_EXPECT(near(change({reverb({.decay = 3, .mix = 0})}, 440), 0, 0.001F));
}

RAWFRAME_TEST(AReverbHasItsTailAtEveryRateAMixerRuns) {
    // Wet only, no early reflections, a one-second decay, at the lowest
    // rate a mixer takes and two more below 44.1 kHz: silence before the
    // pre-delay, then a tail falling 60 dB a second (measured within 0.1 dB of
    // it at each).
    for (const std::uint32_t kLow : {8'000U, 16'000U, 22'050U}) {
        auto mixer = *Mixer::create(
            master({reverb({.decay = 1, .preDelay = 0.05F, .early = -96, .damping = 0, .mix = 1})}), {.rate = kLow});
        static_cast<void>(mixer->play(impulse(kLow), {.bus = 0}));
        const std::vector<float> kTail = render(*mixer, 1.5F, kLow);
        const auto kBefore = static_cast<std::size_t>(0.05F * static_cast<float>(kLow)) * 2;
        RAWFRAME_EXPECT(
            std::all_of(kTail.begin(), kTail.begin() + static_cast<std::ptrdiff_t>(kBefore), [](float value) {
                return std::abs(value) < 1e-6F;
            }));
        RAWFRAME_EXPECT(std::ranges::all_of(kTail, [](float value) {
            return std::isfinite(value);
        }));
        const float kEarly = rmsBetween(kTail, 0.2F, 0.3F, kLow);
        const float kLate = rmsBetween(kTail, 0.7F, 0.8F, kLow);
        RAWFRAME_EXPECT(kEarly > -80 && near(kLate - kEarly, -30, 2));
    }
}

RAWFRAME_TEST(ParametersWrittenWhilePlayingTakeEffect) {
    // A low pass opened while a 2 kHz tone plays through it.
    const Effect kLowPass{.type = EffectType::Filter, .cutoff = 200};
    auto mixer = *Mixer::create(master({kLowPass, eq({{.shape = BandShape::Peak, .frequency = 2000, .q = 1}})}), {});
    static_cast<void>(mixer->play(sine(2000, 0.5F, 2.0F), {.bus = 0}));
    const float kShut = peakAtEnd(render(*mixer, 0.2F), 0.1F);
    RAWFRAME_EXPECT(mixer->setEffectParameter(0, 0, EffectParameter::Cutoff, 20000).has_value());
    const float kOpen = peakAtEnd(render(*mixer, 0.2F), 0.1F);
    RAWFRAME_EXPECT(kShut < decibels(0.5F) - 20 && near(kOpen, decibels(0.5F), 1));
    // The equalizer's band raised by 12 dB.
    RAWFRAME_EXPECT(mixer->setEffectParameter(0, 1, EffectParameter::BandGain, 12, 0).has_value());
    RAWFRAME_EXPECT(near(peakAtEnd(render(*mixer, 0.2F), 0.1F) - kOpen, 12, 1));

    // A compressor's threshold lowered under a 0 dB tone.
    auto compressed = *Mixer::create(master({dynamics({.processor = Processor::Compressor, .ratio = 4})}), {});
    static_cast<void>(compressed->play(sine(1000, 1.0F, 2.0F), {.bus = 0}));
    RAWFRAME_EXPECT(near(peakAtEnd(render(*compressed, 0.3F), 0.1F), 0, 0.5F));
    RAWFRAME_EXPECT(compressed->setEffectParameter(0, 0, EffectParameter::Threshold, -20).has_value());
    RAWFRAME_EXPECT(near(peakAtEnd(render(*compressed, 0.5F), 0.1F), -15, 1));

    // A reverb turned dry.
    auto room = *Mixer::create(master({reverb({.decay = 2, .mix = 1})}), {});
    static_cast<void>(room->play(sine(440, 0.5F, 2.0F), {.bus = 0}));
    static_cast<void>(render(*room, 0.3F));
    RAWFRAME_EXPECT(room->setEffectParameter(0, 0, EffectParameter::Mix, 0).has_value());
    RAWFRAME_EXPECT(near(peakAtEnd(render(*room, 0.2F), 0.1F), decibels(0.5F), 0.1F));

    // A gain's level moves across one block, never in one step.
    auto gain = *Mixer::create(master({Effect{.type = EffectType::Gain}}), {});
    auto level = std::make_shared<Clip>();
    level->samples.assign(48'000, 0.5F);
    static_cast<void>(gain->play(level, {.bus = 0}));
    const std::vector<float> kBefore = render(*gain, 0.01F);
    RAWFRAME_EXPECT(gain->setEffectParameter(0, 0, EffectParameter::Level, -20).has_value());
    const std::vector<float> kRamp = render(*gain, 0.02F);
    float largestStep = std::abs(kRamp[0] - kBefore[kBefore.size() - 2]);
    for (std::size_t index = 2; index < kRamp.size(); index += 2) {
        largestStep = std::max(largestStep, std::abs(kRamp[index] - kRamp[index - 2]));
    }
    RAWFRAME_EXPECT(largestStep < 0.01F && near(kRamp.back(), 0.5F * 0.1F * std::numbers::sqrt2_v<float> / 2, 1e-3F));
}

RAWFRAME_TEST(NoWrittenParameterIsHeardAsAStep) {
    struct Written {
        Effect effect;
        EffectParameter parameter = EffectParameter::Mix;
        float to = 0;
    };
    const std::vector<Written> kWritten = {
        {eq({{.shape = BandShape::HighShelf, .frequency = 420, .q = 0.5F}}), EffectParameter::BandGain, -24},
        {{.type = EffectType::Filter, .cutoff = 18000}, EffectParameter::Cutoff, 600},
        {{.type = EffectType::Delay, .time = 0.01F, .feedback = 0, .mix = 0.5F}, EffectParameter::Feedback, 0.9F},
        {reverb({.decay = 2, .mix = 0}), EffectParameter::Mix, 1},
        {reverb({.decay = 0.2F, .early = -60, .late = -60, .mix = 1}), EffectParameter::Early, 0},
        {dynamics({.processor = Processor::Compressor, .threshold = 0, .ratio = 4}), EffectParameter::Makeup, 12},
        {dynamics({.processor = Processor::Compressor, .threshold = 0, .ratio = 4}), EffectParameter::Threshold, -40},
        {{.type = EffectType::Gain, .level = -20}, EffectParameter::Bypass, 1},
        {{.type = EffectType::Gain, .bypass = true, .level = -20}, EffectParameter::Bypass, 0},
        {{.type = EffectType::Dynamics, .bypass = true, .dynamics = {.processor = Processor::Limiter}},
         EffectParameter::Bypass,
         0},
    };
    auto level = std::make_shared<Clip>();
    level->samples.assign(48'000, 0.5F);
    for (const Written& kThis : kWritten) {
        auto mixer = *Mixer::create(master({kThis.effect}), {});
        static_cast<void>(mixer->play(level, {.bus = 0}));
        // Long enough for the delay's line and the reverb's to have the level.
        std::vector<float> out = render(*mixer, 0.3F);
        RAWFRAME_EXPECT(mixer->setEffectParameter(0, 0, kThis.parameter, kThis.to).has_value());
        const std::vector<float> kAfter = render(*mixer, 0.02F);
        const std::size_t kFrom = out.size() - 2;
        out.insert(out.end(), kAfter.begin(), kAfter.end());
        float largestStep = 0;
        for (std::size_t index = kFrom + 2; index < out.size(); index += 2) {
            largestStep = std::max(largestStep, std::abs(out[index] - out[index - 2]));
        }
        std::printf("parameter %d: at most %.4f a frame\n", static_cast<int>(kThis.parameter), largestStep);
        RAWFRAME_EXPECT(largestStep < 0.02F);
    }
}

RAWFRAME_TEST(ABypassedEffectForgetsWhatItHeard) {
    for (const Effect& kEffect : {Effect{.type = EffectType::Delay, .time = 0.1F, .feedback = 0.9F, .mix = 0.5F},
                                  reverb({.decay = 3, .preDelay = 0.05F, .mix = 1})}) {
        auto mixer = *Mixer::create(master({kEffect}), {});
        static_cast<void>(mixer->play(impulse(), {.bus = 0}));
        const float kRings = peakAtEnd(render(*mixer, 0.25F), 0.2F);
        RAWFRAME_EXPECT(mixer->setEffectParameter(0, 0, EffectParameter::Bypass, 1).has_value());
        static_cast<void>(render(*mixer, 0.02F));
        RAWFRAME_EXPECT(mixer->setEffectParameter(0, 0, EffectParameter::Bypass, 0).has_value());
        const float kAfter = peakAtEnd(render(*mixer, 0.3F), 0.3F);
        std::printf("it rings at %.1f dB, and once back at %.1f\n", kRings, kAfter);
        RAWFRAME_EXPECT(kRings > -60 && kAfter < -120);
    }
}

RAWFRAME_TEST(ACompressorComesBackFromABypassNoLouder) {
    // One that turns a tone down by 21 dB, makes it up by 18, and takes a tenth of a
    // second to hear how loud it is.
    const Effect kEffect =
        dynamics({.processor = Processor::Compressor, .threshold = -30, .ratio = 8, .attack = 0.1F, .makeup = 18});
    auto mixer = *Mixer::create(master({kEffect}), {});
    static_cast<void>(mixer->play(sine(1000, 0.5F, 3.0F), {.bus = 0}));
    const float kSettled = peakAtEnd(render(*mixer, 1.0F), 0.1F);
    RAWFRAME_EXPECT(mixer->setEffectParameter(0, 0, EffectParameter::Bypass, 1).has_value());
    static_cast<void>(render(*mixer, 0.2F));
    RAWFRAME_EXPECT(mixer->setEffectParameter(0, 0, EffectParameter::Bypass, 0).has_value());
    const float kBack = peakAtEnd(render(*mixer, 0.2F), 0.19F);
    std::printf("settled at %.1f dB, back at %.1f\n", kSettled, kBack);
    RAWFRAME_EXPECT(std::abs(kBack - kSettled) < 0.5F);
}

RAWFRAME_TEST(AGateComesBackFromABypassOpenToWhatIsLoud) {
    // Bypassed in a silence, and brought back in the midst of a tone.
    auto mixer = *Mixer::create(master({dynamics({.processor = Processor::Gate, .threshold = -30})}), {});
    static_cast<void>(render(*mixer, 0.1F));
    RAWFRAME_EXPECT(mixer->setEffectParameter(0, 0, EffectParameter::Bypass, 1).has_value());
    static_cast<void>(render(*mixer, 0.1F));
    static_cast<void>(mixer->play(sine(1000, 0.5F, 1.0F), {.bus = 0}));
    const float kLoud = peakAtEnd(render(*mixer, 0.2F), 0.05F);
    RAWFRAME_EXPECT(mixer->setEffectParameter(0, 0, EffectParameter::Bypass, 0).has_value());
    float least = 0;
    for (int each = 0; each < 20; ++each) {
        least = std::min(least, peakAtEnd(render(*mixer, 0.002F), 0.002F));
    }
    std::printf("the tone at %.1f dB, at least %.1f through the gate\n", kLoud, least);
    RAWFRAME_EXPECT(least > kLoud - 0.5F);
}

RAWFRAME_TEST(ParameterWritesAreRefusedOutsideWhatAnEffectHas) {
    Layout layout = master({Effect{.type = EffectType::Filter, .cutoff = 200},
                            eq({{.shape = BandShape::Notch, .frequency = 50}}),
                            dynamics({.processor = Processor::Limiter}),
                            reverb({})});
    auto mixer = *Mixer::create(layout, {});
    const auto kRefused =
        [&](std::size_t bus, std::size_t effect, EffectParameter parameter, float value, std::size_t band = 0) {
            const result::Status kWritten = mixer->setEffectParameter(bus, effect, parameter, value, band);
            return !kWritten.has_value() && kWritten.error().code() == code(AudioError::BadParameter);
        };
    RAWFRAME_EXPECT(kRefused(1, 0, EffectParameter::Cutoff, 1000));
    RAWFRAME_EXPECT(kRefused(0, 4, EffectParameter::Bypass, 1));
    RAWFRAME_EXPECT(kRefused(0, 0, EffectParameter::Decay, 1));
    RAWFRAME_EXPECT(kRefused(0, 0, EffectParameter::Cutoff, 5));
    RAWFRAME_EXPECT(kRefused(0, 0, EffectParameter::Cutoff, std::numeric_limits<float>::quiet_NaN()));
    RAWFRAME_EXPECT(kRefused(0, 1, EffectParameter::BandGain, 3));
    RAWFRAME_EXPECT(kRefused(0, 1, EffectParameter::BandQ, 2, 1));
    RAWFRAME_EXPECT(kRefused(0, 2, EffectParameter::Ratio, 4));
    RAWFRAME_EXPECT(kRefused(0, 3, EffectParameter::Mix, 1.5F));
    RAWFRAME_EXPECT(mixer->setEffectParameter(0, 1, EffectParameter::BandQ, 2).has_value());
    RAWFRAME_EXPECT(mixer->setEffectParameter(0, 3, EffectParameter::Decay, 4).has_value());
    RAWFRAME_EXPECT(mixer->setEffectParameter(0, 2, EffectParameter::Bypass, 1).has_value());
    // The ranges are the documents': a delay's feedback stops short of one.
    RAWFRAME_EXPECT(rangeOf(EffectType::Delay, EffectParameter::Feedback)->highest < 1);
    RAWFRAME_EXPECT(!rangeOf(EffectType::Reverb, EffectParameter::Cutoff).has_value());
}
