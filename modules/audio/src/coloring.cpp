#include "coloring.h"

#include "fields.h"
#include "rawframe/document/errors.h"
#include "rawframe/document/record.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

namespace rawframe::audio {

namespace {

using document::invalid;
using document::Record;
using document::Value;

constexpr std::array<std::string_view, 7> kSweepFields = {
    "type", "bypass", "rate", "depth", "delay", "feedback", "mix"};
constexpr std::array<std::string_view, 8> kPhaserFields = {
    "type", "bypass", "rate", "depth", "center", "stages", "feedback", "mix"};
constexpr std::array<std::string_view, 4> kTremoloFields = {"type", "bypass", "rate", "depth"};
constexpr std::array<std::string_view, 6> kDistortionFields = {"type", "bypass", "shape", "drive", "level", "mix"};
constexpr std::array<std::string_view, 6> kWaveshaperFields = {"type", "bypass", "curve", "drive", "level", "mix"};
constexpr std::array<std::string_view, 5> kBitcrusherFields = {"type", "bypass", "bits", "sampleRate", "mix"};
constexpr std::array<std::string_view, 5> kPitchFields = {"type", "bypass", "semitones", "window", "mix"};
/// The most points a waveshaper's curve has.
constexpr std::size_t kMostCurvePoints = 64;

constexpr std::array<std::pair<std::string_view, Saturation>, 3> kSaturations = {{
    {"soft", Saturation::Soft},
    {"hard", Saturation::Hard},
    {"fold", Saturation::Fold},
}};

/// An oscillator's rate and depth.
result::Status readOscillator(const Record& record, Effect& effect) {
    RAWFRAME_TRY_ASSIGN(effect.bypass, record.truth("bypass", false));
    RAWFRAME_TRY_ASSIGN(effect.rate,
                        within(record, "rate", 1.0, effect.type, EffectParameter::Rate, "a rate is 0.01 to 20 hertz"));
    RAWFRAME_TRY_ASSIGN(effect.depth,
                        within(record, "depth", 0.5, effect.type, EffectParameter::Depth, "a depth is nought to one"));
    return {};
}

/// Feedback and the wet share, of the effects that have both.
result::Status readFeedbackAndMix(const Record& record, Effect& effect) {
    RAWFRAME_TRY_ASSIGN(
        effect.feedback,
        within(record, "feedback", 0.0, effect.type, EffectParameter::Feedback, "feedback is -0.95 to 0.95"));
    RAWFRAME_TRY_ASSIGN(effect.mix,
                        within(record, "mix", 0.5, effect.type, EffectParameter::Mix, "a mix is nought to one"));
    return {};
}

/// A chorus or a flanger: a delay its oscillator moves round `delay`
/// seconds, which falls within `shortest` and `longest`.
result::Result<Effect> readSweep(
    const Record& record, EffectType type, double fallback, double shortest, double longest, std::string_view why) {
    Effect effect;
    effect.type = type;
    RAWFRAME_TRY(readOscillator(record, effect));
    RAWFRAME_TRY_ASSIGN(effect.time, fixed(record, "delay", fallback, shortest, longest, why));
    RAWFRAME_TRY(readFeedbackAndMix(record, effect));
    return effect;
}

result::Result<Effect> readPhaser(const Record& record) {
    Effect effect;
    effect.type = EffectType::Phaser;
    RAWFRAME_TRY(readOscillator(record, effect));
    RAWFRAME_TRY_ASSIGN(
        effect.center,
        within(record, "center", 800.0, EffectType::Phaser, EffectParameter::Center, "a center is 50 to 10000 hertz"));
    RAWFRAME_TRY_ASSIGN(const std::int64_t kStages, record.integer("stages", 4));
    if (kStages < 2 || kStages > 12 || kStages % 2 != 0) {
        return invalid(record.pathOf("stages"), "a phaser has 2, 4, 6, 8, 10, or 12 stages");
    }
    effect.stages = static_cast<std::uint8_t>(kStages);
    RAWFRAME_TRY(readFeedbackAndMix(record, effect));
    return effect;
}

/// A distortion's or a waveshaper's drive, level, and mix.
result::Status readShaping(const Record& record, Effect& effect) {
    RAWFRAME_TRY_ASSIGN(effect.bypass, record.truth("bypass", false));
    RAWFRAME_TRY_ASSIGN(
        effect.drive,
        within(record, "drive", 0.0, effect.type, EffectParameter::Drive, "a drive is nought to 48 decibels"));
    RAWFRAME_TRY_ASSIGN(
        effect.level,
        within(record, "level", 0.0, effect.type, EffectParameter::Level, "a level is -48 to 24 decibels"));
    RAWFRAME_TRY_ASSIGN(effect.mix,
                        within(record, "mix", 1.0, effect.type, EffectParameter::Mix, "a mix is nought to one"));
    return {};
}

result::Result<Effect> readWaveshaper(const Record& record) {
    Effect effect;
    effect.type = EffectType::Waveshaper;
    RAWFRAME_TRY_ASSIGN(const Value* curve, record.required("curve", Value::Kind::Array));
    if (curve->items().size() < 2 || curve->items().size() > kMostCurvePoints) {
        return invalid(record.pathOf("curve"), "a curve is 2 to 64 points");
    }
    for (std::size_t at = 0; at < curve->items().size(); ++at) {
        const Value& point = curve->items()[at];
        const std::optional<double> kPoint =
            point.kind() == Value::Kind::Number ? point.real() : std::optional<double>{};
        if (!kPoint.has_value() || !(*kPoint >= -1 && *kPoint <= 1)) {
            return invalid(record.pathOf("curve") + "[" + std::to_string(at) + "]", "a curve's point is -1 to 1");
        }
        effect.curve.push_back(static_cast<float>(*kPoint));
    }
    RAWFRAME_TRY(readShaping(record, effect));
    return effect;
}

result::Result<Effect> readBitcrusher(const Record& record) {
    Effect effect;
    effect.type = EffectType::Bitcrusher;
    RAWFRAME_TRY_ASSIGN(effect.bypass, record.truth("bypass", false));
    RAWFRAME_TRY_ASSIGN(effect.bits,
                        within(record, "bits", 8.0, EffectType::Bitcrusher, EffectParameter::Bits, "bits are 1 to 24"));
    RAWFRAME_TRY_ASSIGN(effect.sampleRate,
                        within(record,
                               "sampleRate",
                               48000.0,
                               EffectType::Bitcrusher,
                               EffectParameter::SampleRate,
                               "a sample rate is 500 to 48000 hertz"));
    RAWFRAME_TRY_ASSIGN(
        effect.mix, within(record, "mix", 1.0, EffectType::Bitcrusher, EffectParameter::Mix, "a mix is nought to one"));
    return effect;
}

result::Result<Effect> readPitchShift(const Record& record) {
    Effect effect;
    effect.type = EffectType::PitchShift;
    RAWFRAME_TRY_ASSIGN(effect.bypass, record.truth("bypass", false));
    RAWFRAME_TRY_ASSIGN(effect.semitones,
                        within(record,
                               "semitones",
                               std::nullopt,
                               EffectType::PitchShift,
                               EffectParameter::Semitones,
                               "a shift is -24 to 24 semitones"));
    RAWFRAME_TRY_ASSIGN(const std::int64_t kWindow, record.integer("window", 2048));
    if (kWindow < 256 || kWindow > 8192 || (kWindow & (kWindow - 1)) != 0) {
        return invalid(record.pathOf("window"), "a window is a power of two from 256 to 8192 frames");
    }
    effect.window = static_cast<std::uint32_t>(kWindow);
    RAWFRAME_TRY_ASSIGN(
        effect.mix, within(record, "mix", 1.0, EffectType::PitchShift, EffectParameter::Mix, "a mix is nought to one"));
    return effect;
}

} // namespace

result::Result<std::optional<Effect>>
readColoring(std::string_view type, const document::Value& value, const std::string& path) {
    Effect effect;
    if (type == "rawframe/chorus@1") {
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, kSweepFields, path));
        RAWFRAME_TRY_ASSIGN(
            effect,
            readSweep(kRecord, EffectType::Chorus, 0.02, 0.005, 0.05, "a chorus's delay is 5 to 50 milliseconds"));
    } else if (type == "rawframe/flanger@1") {
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, kSweepFields, path));
        RAWFRAME_TRY_ASSIGN(
            effect,
            readSweep(
                kRecord, EffectType::Flanger, 0.002, 0.0005, 0.01, "a flanger's delay is 0.5 to 10 milliseconds"));
    } else if (type == "rawframe/phaser@1") {
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, kPhaserFields, path));
        RAWFRAME_TRY_ASSIGN(effect, readPhaser(kRecord));
    } else if (type == "rawframe/tremolo@1") {
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, kTremoloFields, path));
        effect.type = EffectType::Tremolo;
        RAWFRAME_TRY(readOscillator(kRecord, effect));
    } else if (type == "rawframe/distortion@1") {
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, kDistortionFields, path));
        effect.type = EffectType::Distortion;
        RAWFRAME_TRY_ASSIGN(effect.saturation, closedWord(kRecord, "shape", kSaturations));
        RAWFRAME_TRY(readShaping(kRecord, effect));
    } else if (type == "rawframe/waveshaper@1") {
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, kWaveshaperFields, path));
        RAWFRAME_TRY_ASSIGN(effect, readWaveshaper(kRecord));
    } else if (type == "rawframe/bitcrusher@1") {
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, kBitcrusherFields, path));
        RAWFRAME_TRY_ASSIGN(effect, readBitcrusher(kRecord));
    } else if (type == "rawframe/pitch_shift@1") {
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, kPitchFields, path));
        RAWFRAME_TRY_ASSIGN(effect, readPitchShift(kRecord));
    } else {
        return std::optional<Effect>{};
    }
    return std::optional{std::move(effect)};
}

} // namespace rawframe::audio
