#include "rawframe/audio/layout.h"

#include "coloring.h"
#include "fields.h"
#include "rawframe/base/hex64.h"
#include "rawframe/document/errors.h"
#include "rawframe/document/json.h"
#include "rawframe/document/record.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <utility>

namespace rawframe::audio {

namespace {

using document::invalid;
using document::Record;
using document::Value;

constexpr std::array<std::string_view, 6> kDocumentFields = {
    "kind", "formatVersion", "master", "concurrency", "snapshots", "headphones"};
constexpr std::array<std::string_view, 4> kSnapshotFields = {"snapshotId", "name", "buses", "effects"};
constexpr std::array<std::string_view, 2> kSnapshotBusFields = {"bus", "volume"};
constexpr std::array<std::string_view, 5> kSnapshotEffectFields = {"bus", "effect", "band", "parameter", "value"};
constexpr std::array<std::string_view, 8> kBusFields = {
    "busId", "name", "role", "volume", "muted", "effects", "sends", "children"};
constexpr std::array<std::string_view, 3> kSendFields = {"target", "level", "position"};
constexpr std::array<std::string_view, 3> kGainFields = {"type", "bypass", "level"};
constexpr std::array<std::string_view, 6> kFilterFields = {"type", "bypass", "shape", "cutoff", "resonance", "slope"};
constexpr std::array<std::string_view, 6> kDelayFields = {"type", "bypass", "time", "feedback", "mix", "offset"};
constexpr std::array<std::string_view, 3> kEqFields = {"type", "bypass", "bands"};
constexpr std::array<std::string_view, 4> kBandFields = {"shape", "frequency", "gain", "q"};
constexpr std::array<std::string_view, 10> kDynamicsFields = {
    "type", "bypass", "processor", "threshold", "ratio", "attack", "release", "makeup", "knee", "key"};
constexpr std::array<std::string_view, 8> kReverbFields = {
    "type", "bypass", "decay", "preDelay", "early", "late", "damping", "mix"};
constexpr std::array<std::string_view, 3> kConcurrencyFields = {"name", "maximumInstances", "resolution"};

/// The longest delay an effect may hold, in seconds.
constexpr double kMaximumDelay = 2.0;

constexpr std::array<std::pair<std::string_view, Role>, 7> kRoles = {{
    {"none", Role::None},
    {"master", Role::Master},
    {"music", Role::Music},
    {"sfx", Role::Sfx},
    {"voice", Role::Voice},
    {"ui", Role::Ui},
    {"ambience", Role::Ambience},
}};

/// The parameters a snapshot may move, by the name its document gives
/// them: every one that may change while it plays but the bypass.
constexpr std::array<std::pair<std::string_view, EffectParameter>, 25> kSnapshotParameters = {{
    {"level", EffectParameter::Level},
    {"cutoff", EffectParameter::Cutoff},
    {"resonance", EffectParameter::Resonance},
    {"feedback", EffectParameter::Feedback},
    {"mix", EffectParameter::Mix},
    {"frequency", EffectParameter::BandFrequency},
    {"gain", EffectParameter::BandGain},
    {"q", EffectParameter::BandQ},
    {"threshold", EffectParameter::Threshold},
    {"ratio", EffectParameter::Ratio},
    {"attack", EffectParameter::Attack},
    {"release", EffectParameter::Release},
    {"makeup", EffectParameter::Makeup},
    {"knee", EffectParameter::Knee},
    {"decay", EffectParameter::Decay},
    {"early", EffectParameter::Early},
    {"late", EffectParameter::Late},
    {"damping", EffectParameter::Damping},
    {"rate", EffectParameter::Rate},
    {"depth", EffectParameter::Depth},
    {"center", EffectParameter::Center},
    {"drive", EffectParameter::Drive},
    {"bits", EffectParameter::Bits},
    {"sampleRate", EffectParameter::SampleRate},
    {"semitones", EffectParameter::Semitones},
}};

constexpr std::array<std::pair<std::string_view, Resolution>, 5> kResolutions = {{
    {"stop_farthest_then_oldest", Resolution::StopFarthestThenOldest},
    {"prevent_new", Resolution::PreventNew},
    {"stop_oldest", Resolution::StopOldest},
    {"stop_quietest", Resolution::StopQuietest},
    {"stop_lowest_priority_then_oldest", Resolution::StopLowestPriorityThenOldest},
}};

constexpr std::array<std::pair<std::string_view, BandShape>, 4> kBandShapes = {{
    {"low_shelf", BandShape::LowShelf},
    {"high_shelf", BandShape::HighShelf},
    {"peak", BandShape::Peak},
    {"notch", BandShape::Notch},
}};

constexpr std::array<std::pair<std::string_view, Processor>, 5> kProcessors = {{
    {"compressor", Processor::Compressor},
    {"limiter", Processor::Limiter},
    {"expander", Processor::Expander},
    {"gate", Processor::Gate},
    {"upwards_compressor", Processor::UpwardsCompressor},
}};

/// A required word from a closed set, which has no default.
template <typename Enum, std::size_t Count>
result::Result<Enum> requiredWord(const Record& record,
                                  std::string_view field,
                                  const std::array<std::pair<std::string_view, Enum>, Count>& words,
                                  std::string_view why) {
    RAWFRAME_TRY_ASSIGN(const std::string_view kWord, record.text(field));
    for (const auto& [kName, kValue] : words) {
        if (kName == kWord) {
            return kValue;
        }
    }
    return invalid(record.pathOf(field), why);
}

result::Result<Effect> readEq(const Record& record, const LayoutLimits& limits) {
    Effect effect;
    effect.type = EffectType::ParametricEq;
    RAWFRAME_TRY_ASSIGN(effect.bypass, record.truth("bypass", false));
    RAWFRAME_TRY_ASSIGN(const Value* bands, record.required("bands", Value::Kind::Array));
    if (bands->items().empty() || bands->items().size() > limits.maximumEqBands) {
        return invalid(record.pathOf("bands"), "an equalizer has one band or more, up to the limit");
    }
    for (std::size_t index = 0; index < bands->items().size(); ++index) {
        const std::string kPath = record.pathOf("bands") + "[" + std::to_string(index) + "]";
        RAWFRAME_TRY_ASSIGN(const Record kBand, Record::of(bands->items()[index], kBandFields, kPath));
        EqBand band;
        RAWFRAME_TRY_ASSIGN(
            band.shape, requiredWord(kBand, "shape", kBandShapes, "a band is low_shelf, high_shelf, peak, or notch"));
        RAWFRAME_TRY_ASSIGN(band.frequency,
                            within(kBand,
                                   "frequency",
                                   std::nullopt,
                                   EffectType::ParametricEq,
                                   EffectParameter::BandFrequency,
                                   "a frequency is 10 to 24000 hertz"));
        RAWFRAME_TRY_ASSIGN(band.gain,
                            within(kBand,
                                   "gain",
                                   0.0,
                                   EffectType::ParametricEq,
                                   EffectParameter::BandGain,
                                   "a band's gain is -24 to 24 decibels"));
        if (band.shape == BandShape::Notch && band.gain != 0) {
            return invalid(kBand.pathOf("gain"), "a notch has no gain");
        }
        RAWFRAME_TRY_ASSIGN(
            band.q, within(kBand, "q", 0.7071, EffectType::ParametricEq, EffectParameter::BandQ, "a Q is 0.1 to 20"));
        effect.bands.push_back(band);
    }
    return effect;
}

result::Result<Effect> readDynamics(const Record& record, std::optional<std::uint64_t>& key) {
    Effect effect;
    effect.type = EffectType::Dynamics;
    Dynamics& dynamics = effect.dynamics;
    RAWFRAME_TRY_ASSIGN(effect.bypass, record.truth("bypass", false));
    RAWFRAME_TRY_ASSIGN(dynamics.processor,
                        requiredWord(record,
                                     "processor",
                                     kProcessors,
                                     "a processor is compressor, limiter, expander, gate, or upwards_compressor"));
    RAWFRAME_TRY_ASSIGN(dynamics.threshold,
                        within(record,
                               "threshold",
                               std::nullopt,
                               EffectType::Dynamics,
                               EffectParameter::Threshold,
                               "a threshold is -80 to 0 decibels"));
    const bool kRatioless = dynamics.processor == Processor::Limiter || dynamics.processor == Processor::Gate;
    RAWFRAME_TRY_ASSIGN(const Value* ratio, record.optional("ratio", Value::Kind::Number));
    if (kRatioless && ratio != nullptr) {
        return invalid(record.pathOf("ratio"), "a limiter and a gate have no ratio");
    }
    RAWFRAME_TRY_ASSIGN(
        dynamics.ratio,
        within(record, "ratio", 4.0, EffectType::Dynamics, EffectParameter::Ratio, "a ratio is 1 to 50"));
    RAWFRAME_TRY_ASSIGN(dynamics.attack,
                        within(record,
                               "attack",
                               0.01,
                               EffectType::Dynamics,
                               EffectParameter::Attack,
                               "an attack is a tenth of a millisecond to a second"));
    RAWFRAME_TRY_ASSIGN(dynamics.release,
                        within(record,
                               "release",
                               0.1,
                               EffectType::Dynamics,
                               EffectParameter::Release,
                               "a release is a millisecond to five seconds"));
    RAWFRAME_TRY_ASSIGN(
        dynamics.makeup,
        within(record, "makeup", 0.0, EffectType::Dynamics, EffectParameter::Makeup, "makeup is -24 to 24 decibels"));
    RAWFRAME_TRY_ASSIGN(
        dynamics.knee,
        within(record, "knee", 0.0, EffectType::Dynamics, EffectParameter::Knee, "a knee is 0 to 24 decibels wide"));
    RAWFRAME_TRY_ASSIGN(const std::optional<std::string_view> kKey, record.optionalText("key"));
    if (kKey == "own_input") {
        return document::notCanonical(record.pathOf("key"), "a field at its default is omitted");
    }
    if (kKey.has_value()) {
        key = base::parseHex64(*kKey);
        if (!key.has_value()) {
            return invalid(record.pathOf("key"), "a key is own_input or a bus identity");
        }
    }
    return effect;
}

result::Result<Effect> readReverb(const Record& record) {
    Effect effect;
    effect.type = EffectType::Reverb;
    Reverb& reverb = effect.reverb;
    RAWFRAME_TRY_ASSIGN(effect.bypass, record.truth("bypass", false));
    RAWFRAME_TRY_ASSIGN(
        reverb.decay,
        within(
            record, "decay", std::nullopt, EffectType::Reverb, EffectParameter::Decay, "a decay is 0.1 to 20 seconds"));
    RAWFRAME_TRY_ASSIGN(reverb.preDelay,
                        fixed(record, "preDelay", 0.02, 0, 0.5, "a pre-delay is nought to half a second"));
    RAWFRAME_TRY_ASSIGN(
        reverb.early,
        within(record, "early", -6.0, EffectType::Reverb, EffectParameter::Early, "a level is -96 to 24 decibels"));
    RAWFRAME_TRY_ASSIGN(
        reverb.late,
        within(record, "late", 0.0, EffectType::Reverb, EffectParameter::Late, "a level is -96 to 24 decibels"));
    RAWFRAME_TRY_ASSIGN(
        reverb.damping,
        within(record, "damping", 0.5, EffectType::Reverb, EffectParameter::Damping, "damping is nought to one"));
    RAWFRAME_TRY_ASSIGN(reverb.mix,
                        within(record, "mix", 0.3, EffectType::Reverb, EffectParameter::Mix, "a mix is nought to one"));
    return effect;
}

/// Reads one effect; a dynamics effect keyed by another bus leaves that
/// bus's identity in `key`, to resolve once every bus is read.
result::Result<Effect>
readEffect(const Value& value, const std::string& path, const LayoutLimits& limits, std::optional<std::uint64_t>& key) {
    const Value* named = value.find("type");
    if (named == nullptr || named->kind() != Value::Kind::String) {
        return invalid(path + ".type", "an effect names its type");
    }
    const std::string_view kType = *named->text();
    Effect effect;
    if (kType == "rawframe/gain@1") {
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, kGainFields, path));
        RAWFRAME_TRY_ASSIGN(effect.bypass, kRecord.truth("bypass", false));
        RAWFRAME_TRY_ASSIGN(effect.level, decibels(kRecord, "level"));
        effect.type = EffectType::Gain;
        return effect;
    }
    if (kType == "rawframe/filter@1") {
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, kFilterFields, path));
        effect.type = EffectType::Filter;
        RAWFRAME_TRY_ASSIGN(effect.bypass, kRecord.truth("bypass", false));
        RAWFRAME_TRY_ASSIGN(const std::string_view kShape, kRecord.text("shape"));
        if (kShape == "low_pass") {
            effect.shape = FilterShape::LowPass;
        } else if (kShape == "high_pass") {
            effect.shape = FilterShape::HighPass;
        } else if (kShape == "band_pass") {
            effect.shape = FilterShape::BandPass;
        } else {
            return invalid(kRecord.pathOf("shape"), "a filter is low_pass, high_pass, or band_pass");
        }
        RAWFRAME_TRY_ASSIGN(effect.cutoff,
                            within(kRecord,
                                   "cutoff",
                                   std::nullopt,
                                   EffectType::Filter,
                                   EffectParameter::Cutoff,
                                   "a cutoff is 10 to 24000 hertz"));
        RAWFRAME_TRY_ASSIGN(effect.resonance,
                            within(kRecord,
                                   "resonance",
                                   0.7071,
                                   EffectType::Filter,
                                   EffectParameter::Resonance,
                                   "a resonance is a Q of 0.1 to 20"));
        RAWFRAME_TRY_ASSIGN(const std::int64_t kSlope, kRecord.integer("slope", 12));
        if (kSlope != 12 && kSlope != 24) {
            return invalid(kRecord.pathOf("slope"), "a slope is 12 or 24 decibels an octave");
        }
        effect.slope = static_cast<std::uint8_t>(kSlope);
        return effect;
    }
    if (kType == "rawframe/delay@1") {
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, kDelayFields, path));
        effect.type = EffectType::Delay;
        RAWFRAME_TRY_ASSIGN(effect.bypass, kRecord.truth("bypass", false));
        RAWFRAME_TRY_ASSIGN(const Value* time, kRecord.required("time", Value::Kind::Number));
        const double kTime = *time->real();
        RAWFRAME_TRY_ASSIGN(const double kFeedback, kRecord.real("feedback", 0.0));
        RAWFRAME_TRY_ASSIGN(const double kMix, kRecord.real("mix", 0.5));
        RAWFRAME_TRY_ASSIGN(const double kOffset, kRecord.real("offset", 0.0));
        if (!(kTime > 0 && kOffset >= 0 && kTime + kOffset <= kMaximumDelay)) {
            return invalid(path, "a delay's time is above nought and, with its offset, at most two seconds");
        }
        if (!inRange(EffectType::Delay, EffectParameter::Feedback, kFeedback) ||
            !inRange(EffectType::Delay, EffectParameter::Mix, kMix)) {
            return invalid(path, "a delay's feedback is below one and its mix within nought and one");
        }
        effect.time = static_cast<float>(kTime);
        effect.feedback = static_cast<float>(kFeedback);
        effect.mix = static_cast<float>(kMix);
        effect.offset = static_cast<float>(kOffset);
        return effect;
    }
    if (kType == "rawframe/parametric_eq@1") {
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, kEqFields, path));
        return readEq(kRecord, limits);
    }
    if (kType == "rawframe/dynamics@1") {
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, kDynamicsFields, path));
        return readDynamics(kRecord, key);
    }
    if (kType == "rawframe/reverb@1") {
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, kReverbFields, path));
        return readReverb(kRecord);
    }
    RAWFRAME_TRY_ASSIGN(std::optional<Effect> colored, readColoring(kType, value, path));
    if (colored.has_value()) {
        return std::move(*colored);
    }
    return invalid(path + ".type", "no effect of that type");
}

/// A send as read, its target still an identity.
struct PendingSend {
    std::size_t bus = 0;
    std::uint64_t target = 0;
    Send send;
    std::string path;
};

/// A dynamics effect's key as read, still an identity.
struct PendingKey {
    std::size_t bus = 0;
    std::size_t effect = 0;
    std::uint64_t key = 0;
    std::string path;
};

class Reader {
public:
    explicit Reader(const LayoutLimits& limits) noexcept : limits_(limits) {
    }

    result::Status bus(const Value& value, const std::string& path, std::size_t parent, std::size_t depth) {
        if (depth >= limits_.maximumDepth) {
            return invalid(path, "the bus tree is deeper than allowed");
        }
        if (layout.buses.size() >= limits_.maximumBuses) {
            return invalid(path, "more buses than allowed");
        }
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(value, kBusFields, path));
        Bus made;
        RAWFRAME_TRY_ASSIGN(const std::string_view kId, kRecord.text("busId"));
        const auto kParsed = base::parseHex64(kId);
        if (!kParsed) {
            return invalid(kRecord.pathOf("busId"), "an identity is 16 lowercase hexadecimal digits");
        }
        made.id = *kParsed;
        if (layout.busWithId(made.id)) {
            return invalid(kRecord.pathOf("busId"), "a bus identity is used once");
        }
        RAWFRAME_TRY_ASSIGN(const std::string_view kName, kRecord.text("name"));
        if (!machineName(kName, limits_.maximumNameLength)) {
            return invalid(kRecord.pathOf("name"),
                           "a name is a lowercase letter, then letters, digits, or underscores");
        }
        if (std::ranges::contains(layout.buses, kName, &Bus::name)) {
            return invalid(kRecord.pathOf("name"), "a bus name is used once");
        }
        made.name = std::string{kName};
        RAWFRAME_TRY_ASSIGN(made.role, closedWord(kRecord, "role", kRoles));
        const bool kRoot = layout.buses.empty();
        if ((made.role == Role::Master) != kRoot) {
            return invalid(kRecord.pathOf("role"), "the root bus, and only it, is the master");
        }
        if (made.role != Role::None && layout.busWithRole(made.role)) {
            return invalid(kRecord.pathOf("role"), "a role is one bus's");
        }
        RAWFRAME_TRY_ASSIGN(made.volume, decibels(kRecord, "volume"));
        RAWFRAME_TRY_ASSIGN(made.muted, kRecord.truth("muted", false));
        RAWFRAME_TRY_ASSIGN(const Value* effects, kRecord.optional("effects", Value::Kind::Array));
        if (effects != nullptr) {
            if (effects->items().empty()) {
                return document::notCanonical(kRecord.pathOf("effects"), "a field at its default is omitted");
            }
            if (effects->items().size() > limits_.maximumEffectsPerBus) {
                return invalid(kRecord.pathOf("effects"), "more effects than allowed");
            }
            for (std::size_t index = 0; index < effects->items().size(); ++index) {
                const std::string kPath = kRecord.pathOf("effects") + "[" + std::to_string(index) + "]";
                std::optional<std::uint64_t> key;
                RAWFRAME_TRY_ASSIGN(Effect effect, readEffect(effects->items()[index], kPath, limits_, key));
                if (key.has_value()) {
                    keys_.push_back(
                        PendingKey{.bus = layout.buses.size(), .effect = index, .key = *key, .path = kPath + ".key"});
                }
                made.effects.push_back(std::move(effect));
            }
        }
        const std::size_t kIndex = layout.buses.size();
        made.parent = kRoot ? kIndex : parent;
        RAWFRAME_TRY_ASSIGN(const Value* sends, kRecord.optional("sends", Value::Kind::Array));
        if (sends != nullptr) {
            if (sends->items().empty()) {
                return document::notCanonical(kRecord.pathOf("sends"), "a field at its default is omitted");
            }
            if (sends->items().size() > limits_.maximumSendsPerBus) {
                return invalid(kRecord.pathOf("sends"), "more sends than allowed");
            }
            for (std::size_t index = 0; index < sends->items().size(); ++index) {
                const std::string kPath = kRecord.pathOf("sends") + "[" + std::to_string(index) + "]";
                RAWFRAME_TRY_ASSIGN(const Record kSend, Record::of(sends->items()[index], kSendFields, kPath));
                PendingSend pending{.bus = kIndex, .target = 0, .send = {}, .path = kPath};
                RAWFRAME_TRY_ASSIGN(const std::string_view kTarget, kSend.text("target"));
                const auto kTargetId = base::parseHex64(kTarget);
                if (!kTargetId) {
                    return invalid(kSend.pathOf("target"), "an identity is 16 lowercase hexadecimal digits");
                }
                pending.target = *kTargetId;
                RAWFRAME_TRY_ASSIGN(pending.send.level, decibels(kSend, "level"));
                RAWFRAME_TRY_ASSIGN(const std::optional<std::string_view> kPosition, kSend.optionalText("position"));
                if (kPosition == "post_fader") {
                    return document::notCanonical(kSend.pathOf("position"), "a field at its default is omitted");
                }
                if (kPosition && *kPosition != "pre_fader") {
                    return invalid(kSend.pathOf("position"), "a send is pre_fader or post_fader");
                }
                pending.send.position = kPosition ? SendPosition::PreFader : SendPosition::PostFader;
                pending_.push_back(std::move(pending));
            }
        }
        layout.buses.push_back(std::move(made));
        RAWFRAME_TRY_ASSIGN(const Value* children, kRecord.optional("children", Value::Kind::Array));
        if (children != nullptr) {
            if (children->items().empty()) {
                return document::notCanonical(kRecord.pathOf("children"), "a field at its default is omitted");
            }
            for (std::size_t index = 0; index < children->items().size(); ++index) {
                RAWFRAME_TRY(bus(children->items()[index],
                                 kRecord.pathOf("children") + "[" + std::to_string(index) + "]",
                                 kIndex,
                                 depth + 1));
            }
        }
        return {};
    }

    result::Status sends() {
        for (PendingSend& pending : pending_) {
            const auto kTarget = layout.busWithId(pending.target);
            if (!kTarget) {
                return invalid(pending.path + ".target", "no bus has that identity");
            }
            if (*kTarget == pending.bus) {
                return invalid(pending.path + ".target", "a bus does not send to itself");
            }
            pending.send.target = *kTarget;
            layout.buses[pending.bus].sends.push_back(pending.send);
        }
        for (const PendingKey& pending : keys_) {
            const auto kKey = layout.busWithId(pending.key);
            if (!kKey) {
                return invalid(pending.path, "no bus has that identity");
            }
            if (*kKey == pending.bus) {
                return invalid(pending.path, "a bus's own signal is own_input");
            }
            layout.buses[pending.bus].effects[pending.effect].dynamics.key = *kKey;
        }
        if (layout.mixOrder().size() != layout.buses.size()) {
            return invalid("$.master", "sends or keys make a loop: a bus would wait on itself");
        }
        return {};
    }

    /// A bus by the identity a snapshot names it with.
    result::Result<std::size_t> busNamed(const Record& record) const {
        RAWFRAME_TRY_ASSIGN(const std::string_view kText, record.text("bus"));
        const auto kId = base::parseHex64(kText);
        if (!kId) {
            return invalid(record.pathOf("bus"), "an identity is 16 lowercase hexadecimal digits");
        }
        const auto kBus = layout.busWithId(*kId);
        if (!kBus) {
            return invalid(record.pathOf("bus"), "no bus has that identity");
        }
        return *kBus;
    }

    /// One effect value of a snapshot: an effect the bus has, a parameter
    /// it may change while it plays, and a value in its range.
    result::Result<SnapshotEffect> snapshotEffect(const Record& record) const {
        SnapshotEffect made;
        RAWFRAME_TRY_ASSIGN(made.bus, busNamed(record));
        RAWFRAME_TRY_ASSIGN(const std::int64_t kEffect, record.integer("effect", 0));
        const Bus& kBus = layout.buses[made.bus];
        if (kEffect < 0 || static_cast<std::uint64_t>(kEffect) >= kBus.effects.size()) {
            return invalid(record.pathOf("effect"), "the bus has no effect at that place");
        }
        made.effect = static_cast<std::size_t>(kEffect);
        const Effect& kWritten = kBus.effects[made.effect];
        RAWFRAME_TRY_ASSIGN(const std::string_view kName, record.text("parameter"));
        const auto kNamed =
            std::ranges::find(kSnapshotParameters, kName, &std::pair<std::string_view, EffectParameter>::first);
        if (kNamed == kSnapshotParameters.end() || !rangeOf(kWritten.type, kNamed->second).has_value()) {
            return invalid(record.pathOf("parameter"), "the effect has no such parameter that moves while it plays");
        }
        made.parameter = kNamed->second;
        if (made.parameter == EffectParameter::Ratio &&
            (kWritten.dynamics.processor == Processor::Limiter || kWritten.dynamics.processor == Processor::Gate)) {
            return invalid(record.pathOf("parameter"), "a limiter and a gate have no ratio");
        }
        const bool kBand = made.parameter == EffectParameter::BandFrequency ||
                           made.parameter == EffectParameter::BandGain || made.parameter == EffectParameter::BandQ;
        RAWFRAME_TRY_ASSIGN(const std::int64_t kBandAt, record.integer("band", 0));
        if (kBandAt != 0 && !kBand) {
            return invalid(record.pathOf("band"), "only an equalizer's band parameters have a band");
        }
        if (kBand) {
            if (kBandAt < 0 || static_cast<std::uint64_t>(kBandAt) >= kWritten.bands.size()) {
                return invalid(record.pathOf("band"), "the equalizer has no band at that place");
            }
            made.band = static_cast<std::size_t>(kBandAt);
            if (made.parameter == EffectParameter::BandGain && kWritten.bands[made.band].shape == BandShape::Notch) {
                return invalid(record.pathOf("parameter"), "a notch has no gain");
            }
        }
        RAWFRAME_TRY_ASSIGN(made.value,
                            within(record,
                                   "value",
                                   std::nullopt,
                                   kWritten.type,
                                   made.parameter,
                                   "the value is outside the parameter's range"));
        return made;
    }

    /// The document's snapshots, read after every bus.
    result::Status snapshots(const Record& root) {
        RAWFRAME_TRY_ASSIGN(const Value* list, root.optional("snapshots", Value::Kind::Array));
        if (list == nullptr) {
            return {};
        }
        if (list->items().empty()) {
            return document::notCanonical(root.pathOf("snapshots"), "a field at its default is omitted");
        }
        if (list->items().size() > limits_.maximumSnapshots) {
            return invalid(root.pathOf("snapshots"), "more snapshots than allowed");
        }
        for (std::size_t index = 0; index < list->items().size(); ++index) {
            const std::string kPath = root.pathOf("snapshots") + "[" + std::to_string(index) + "]";
            RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(list->items()[index], kSnapshotFields, kPath));
            Snapshot made;
            RAWFRAME_TRY_ASSIGN(const std::optional<std::string_view> kId, kRecord.optionalText("snapshotId"));
            if (kId) {
                const auto kParsed = base::parseHex64(*kId);
                if (!kParsed || *kParsed == 0) {
                    return invalid(kRecord.pathOf("snapshotId"),
                                   "an identity is 16 lowercase hexadecimal digits, not all nought");
                }
                if (std::ranges::contains(layout.snapshots, *kParsed, &Snapshot::id)) {
                    return invalid(kRecord.pathOf("snapshotId"), "a snapshot identity is used once");
                }
                made.id = *kParsed;
            }
            RAWFRAME_TRY_ASSIGN(const std::string_view kName, kRecord.text("name"));
            if (!machineName(kName, limits_.maximumNameLength)) {
                return invalid(kRecord.pathOf("name"),
                               "a name is a lowercase letter, then letters, digits, or underscores");
            }
            if (std::ranges::contains(layout.snapshots, kName, &Snapshot::name)) {
                return invalid(kRecord.pathOf("name"), "a snapshot's name is used once");
            }
            made.name = std::string{kName};
            RAWFRAME_TRY_ASSIGN(const Value* buses, kRecord.optional("buses", Value::Kind::Array));
            if (buses != nullptr) {
                if (buses->items().empty()) {
                    return document::notCanonical(kRecord.pathOf("buses"), "a field at its default is omitted");
                }
                if (buses->items().size() > layout.buses.size()) {
                    return invalid(kRecord.pathOf("buses"), "a snapshot moves each bus's fader once");
                }
                for (std::size_t at = 0; at < buses->items().size(); ++at) {
                    const std::string kBusPath = kRecord.pathOf("buses") + "[" + std::to_string(at) + "]";
                    RAWFRAME_TRY_ASSIGN(const Record kBus,
                                        Record::of(buses->items()[at], kSnapshotBusFields, kBusPath));
                    SnapshotBus bus;
                    RAWFRAME_TRY_ASSIGN(bus.bus, busNamed(kBus));
                    if (std::ranges::contains(made.buses, bus.bus, &SnapshotBus::bus)) {
                        return invalid(kBus.pathOf("bus"), "a snapshot moves each bus's fader once");
                    }
                    RAWFRAME_TRY_ASSIGN(bus.volume, decibels(kBus, "volume"));
                    made.buses.push_back(bus);
                }
            }
            RAWFRAME_TRY_ASSIGN(const Value* effects, kRecord.optional("effects", Value::Kind::Array));
            if (effects != nullptr) {
                if (effects->items().empty()) {
                    return document::notCanonical(kRecord.pathOf("effects"), "a field at its default is omitted");
                }
                if (effects->items().size() > limits_.maximumSnapshotEffects) {
                    return invalid(kRecord.pathOf("effects"), "more effect values than allowed");
                }
                for (std::size_t at = 0; at < effects->items().size(); ++at) {
                    const std::string kEffectPath = kRecord.pathOf("effects") + "[" + std::to_string(at) + "]";
                    RAWFRAME_TRY_ASSIGN(const Record kEffect,
                                        Record::of(effects->items()[at], kSnapshotEffectFields, kEffectPath));
                    RAWFRAME_TRY_ASSIGN(const SnapshotEffect kMade, snapshotEffect(kEffect));
                    const bool kTwice = std::ranges::any_of(made.effects, [&kMade](const SnapshotEffect& other) {
                        return other.bus == kMade.bus && other.effect == kMade.effect && other.band == kMade.band &&
                               other.parameter == kMade.parameter;
                    });
                    if (kTwice) {
                        return invalid(kEffect.pathOf("parameter"), "a snapshot moves each value once");
                    }
                    made.effects.push_back(kMade);
                }
            }
            if (made.buses.empty() && made.effects.empty()) {
                return invalid(kPath, "a snapshot moves a fader or an effect's value");
            }
            layout.snapshots.push_back(std::move(made));
        }
        return {};
    }

    Layout layout;

private:
    LayoutLimits limits_;
    std::vector<PendingSend> pending_;
    std::vector<PendingKey> keys_;
};

} // namespace

std::optional<std::size_t> Layout::busWithId(std::uint64_t id) const noexcept {
    const auto kFound = std::ranges::find(buses, id, &Bus::id);
    return kFound == buses.end() ? std::nullopt : std::optional{static_cast<std::size_t>(kFound - buses.begin())};
}

std::optional<std::size_t> Layout::busWithRole(Role role) const noexcept {
    const auto kFound = std::ranges::find(buses, role, &Bus::role);
    return kFound == buses.end() ? std::nullopt : std::optional{static_cast<std::size_t>(kFound - buses.begin())};
}

std::vector<std::size_t> Layout::mixOrder() const {
    // Feeds: a child feeds its parent, a sender its target, a key the bus
    // it keys. Kahn's order, lowest index first among the ready, so the
    // order is always the same.
    std::vector<std::size_t> waiting(buses.size(), 0);
    std::vector<std::vector<std::size_t>> keyed(buses.size());
    for (std::size_t index = 0; index < buses.size(); ++index) {
        if (buses[index].parent != index) {
            ++waiting[buses[index].parent];
        }
        for (const Send& send : buses[index].sends) {
            ++waiting[send.target];
        }
        for (const Effect& effect : buses[index].effects) {
            if (effect.type == EffectType::Dynamics && effect.dynamics.key.has_value()) {
                ++waiting[index];
                keyed[*effect.dynamics.key].push_back(index);
            }
        }
    }
    std::set<std::size_t> ready;
    for (std::size_t index = 0; index < buses.size(); ++index) {
        if (waiting[index] == 0) {
            ready.insert(index);
        }
    }
    std::vector<std::size_t> order;
    while (!ready.empty()) {
        const std::size_t kBus = *ready.begin();
        ready.erase(ready.begin());
        order.push_back(kBus);
        const auto kFed = [&](std::size_t fed) {
            if (--waiting[fed] == 0) {
                ready.insert(fed);
            }
        };
        if (buses[kBus].parent != kBus) {
            kFed(buses[kBus].parent);
        }
        for (const Send& send : buses[kBus].sends) {
            kFed(send.target);
        }
        for (const std::size_t kKeyed : keyed[kBus]) {
            kFed(kKeyed);
        }
    }
    return order;
}

result::Result<Layout> readLayout(std::string_view text, const LayoutLimits& limits) {
    RAWFRAME_TRY_ASSIGN(const Value kRoot, document::parseCanonical(text));
    const Value* version = kRoot.find("formatVersion");
    if (version == nullptr || version->integer() != 1) {
        return invalid("formatVersion", "the format version is 1");
    }
    RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(kRoot, kDocumentFields, "$"));
    RAWFRAME_TRY_ASSIGN(const std::string_view kKind, kRecord.text("kind"));
    if (kKind != "audio.mixer") {
        return invalid(kRecord.pathOf("kind"), "the kind is audio.mixer");
    }
    Reader reader{limits};
    RAWFRAME_TRY_ASSIGN(const Value* master, kRecord.required("master", Value::Kind::Object));
    RAWFRAME_TRY(reader.bus(*master, kRecord.pathOf("master"), 0, 0));
    RAWFRAME_TRY(reader.sends());

    RAWFRAME_TRY_ASSIGN(const Value* sets, kRecord.optional("concurrency", Value::Kind::Array));
    if (sets != nullptr) {
        if (sets->items().empty()) {
            return document::notCanonical(kRecord.pathOf("concurrency"), "a field at its default is omitted");
        }
        if (sets->items().size() > limits.maximumConcurrencySets) {
            return invalid(kRecord.pathOf("concurrency"), "more concurrency sets than allowed");
        }
        for (std::size_t index = 0; index < sets->items().size(); ++index) {
            const std::string kPath = kRecord.pathOf("concurrency") + "[" + std::to_string(index) + "]";
            RAWFRAME_TRY_ASSIGN(const Record kSet, Record::of(sets->items()[index], kConcurrencyFields, kPath));
            ConcurrencySet set;
            RAWFRAME_TRY_ASSIGN(const std::string_view kName, kSet.text("name"));
            if (!machineName(kName, limits.maximumNameLength)) {
                return invalid(kSet.pathOf("name"),
                               "a name is a lowercase letter, then letters, digits, or underscores");
            }
            if (std::ranges::contains(reader.layout.concurrency, kName, &ConcurrencySet::name)) {
                return invalid(kSet.pathOf("name"), "a concurrency set's name is used once");
            }
            set.name = std::string{kName};
            RAWFRAME_TRY_ASSIGN(const std::int64_t kMaximum, kSet.integer("maximumInstances"));
            if (kMaximum < 1 || kMaximum > 1024) {
                return invalid(kSet.pathOf("maximumInstances"), "a set holds 1 to 1024 instances");
            }
            set.maximumInstances = static_cast<std::size_t>(kMaximum);
            RAWFRAME_TRY_ASSIGN(set.resolution, closedWord(kSet, "resolution", kResolutions));
            reader.layout.concurrency.push_back(std::move(set));
        }
    }
    RAWFRAME_TRY(reader.snapshots(kRecord));
    RAWFRAME_TRY_ASSIGN(const std::optional<std::string_view> kHeadphones, kRecord.optionalText("headphones"));
    if (kHeadphones.has_value()) {
        const base::Bits128Parse kParsed = base::parseBits128Hex(*kHeadphones);
        if (!kParsed.parsed || kParsed.value == base::Bits128{}) {
            return invalid(kRecord.pathOf("headphones"),
                           "an HRTF set is a resource identity of 32 lowercase hexadecimal digits, not nought");
        }
        reader.layout.headphones = kParsed.value;
    }
    return std::move(reader.layout);
}

std::optional<ParameterRange> rangeOf(EffectType type, EffectParameter parameter) noexcept {
    using enum EffectParameter;
    // Just below one: a feedback of one would ring forever.
    constexpr float kBelowOne = 0.99999994F;
    if (parameter == Bypass) {
        return ParameterRange{0, 1};
    }
    switch (type) {
    case EffectType::Gain:
        return parameter == Level ? std::optional{ParameterRange{-std::numeric_limits<float>::max(),
                                                                 static_cast<float>(kMaximumDecibels)}}
                                  : std::nullopt;
    case EffectType::Filter:
        return parameter == Cutoff      ? std::optional{ParameterRange{10, 24000}}
               : parameter == Resonance ? std::optional{ParameterRange{0.1F, 20}}
                                        : std::nullopt;
    case EffectType::Delay:
        return parameter == Feedback ? std::optional{ParameterRange{0, kBelowOne}}
               : parameter == Mix    ? std::optional{ParameterRange{0, 1}}
                                     : std::nullopt;
    case EffectType::ParametricEq:
        return parameter == BandFrequency ? std::optional{ParameterRange{10, 24000}}
               : parameter == BandGain    ? std::optional{ParameterRange{-24, 24}}
               : parameter == BandQ       ? std::optional{ParameterRange{0.1F, 20}}
                                          : std::nullopt;
    case EffectType::Dynamics:
        switch (parameter) {
        case Threshold:
            return ParameterRange{-80, 0};
        case Ratio:
            return ParameterRange{1, 50};
        case Attack:
            return ParameterRange{0.0001F, 1};
        case Release:
            return ParameterRange{0.001F, 5};
        case Makeup:
            return ParameterRange{-24, 24};
        case Knee:
            return ParameterRange{0, 24};
        default:
            return std::nullopt;
        }
    case EffectType::Reverb:
        switch (parameter) {
        case Decay:
            return ParameterRange{0.1F, 20};
        case Early:
        case Late:
            return ParameterRange{-96, 24};
        case Damping:
        case Mix:
            return ParameterRange{0, 1};
        default:
            return std::nullopt;
        }
    case EffectType::Chorus:
    case EffectType::Flanger:
    case EffectType::Phaser:
    case EffectType::Tremolo:
        switch (parameter) {
        case Rate:
            return ParameterRange{0.01F, 20};
        case Depth:
            return ParameterRange{0, 1};
        case Center:
            return type == EffectType::Phaser ? std::optional{ParameterRange{50, 10000}} : std::nullopt;
        case Feedback:
            return type != EffectType::Tremolo ? std::optional{ParameterRange{-0.95F, 0.95F}} : std::nullopt;
        case Mix:
            return type != EffectType::Tremolo ? std::optional{ParameterRange{0, 1}} : std::nullopt;
        default:
            return std::nullopt;
        }
    case EffectType::Distortion:
    case EffectType::Waveshaper:
        return parameter == Drive   ? std::optional{ParameterRange{0, 48}}
               : parameter == Level ? std::optional{ParameterRange{-48, 24}}
               : parameter == Mix   ? std::optional{ParameterRange{0, 1}}
                                    : std::nullopt;
    case EffectType::Bitcrusher:
        return parameter == Bits         ? std::optional{ParameterRange{1, 24}}
               : parameter == SampleRate ? std::optional{ParameterRange{500, 48000}}
               : parameter == Mix        ? std::optional{ParameterRange{0, 1}}
                                         : std::nullopt;
    case EffectType::PitchShift:
        return parameter == Semitones ? std::optional{ParameterRange{-24, 24}}
               : parameter == Mix     ? std::optional{ParameterRange{0, 1}}
                                      : std::nullopt;
    }
    return std::nullopt;
}

float gainOf(float decibels) noexcept {
    return std::pow(10.0F, decibels / 20.0F);
}

} // namespace rawframe::audio
