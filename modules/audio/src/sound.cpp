#include "rawframe/audio/sound.h"

#include "fields.h"
#include "rawframe/base/hex64.h"
#include "rawframe/document/json.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace rawframe::audio {

namespace {

using document::invalid;
using document::Record;
using document::Value;

constexpr std::array<std::string_view, 16> kDocumentFields = {"kind",
                                                              "formatVersion",
                                                              "variants",
                                                              "selection",
                                                              "volume",
                                                              "pitch",
                                                              "parameters",
                                                              "drives",
                                                              "loop",
                                                              "bus",
                                                              "concurrency",
                                                              "priority",
                                                              "loading",
                                                              "attenuation",
                                                              "virtualization",
                                                              "despawn"};
constexpr std::array<std::string_view, 2> kVariantFields = {"resource", "weight"};
constexpr std::array<std::string_view, 2> kRangeFields = {"minimum", "maximum"};
constexpr std::array<std::string_view, 3> kDriveFields = {"parameter", "of", "curve"};
constexpr std::array<std::string_view, 2> kParameterFields = {"name", "value"};
constexpr std::array<std::string_view, 2> kDrivePointFields = {"value", "result"};
constexpr std::array<std::string_view, 3> kLoopFields = {"start", "end", "begin"};
constexpr std::array<std::string_view, 10> kAttenuationFields = {"minimumDistance",
                                                                 "maximumDistance",
                                                                 "falloff",
                                                                 "noListener",
                                                                 "curve",
                                                                 "cone",
                                                                 "doppler",
                                                                 "air",
                                                                 "occlusion",
                                                                 "occlusionRadius"};
constexpr std::array<std::string_view, 3> kConeFields = {"innerDegrees", "outerDegrees", "outerGain"};
constexpr std::array<std::string_view, 2> kCurvePointFields = {"distance", "gain"};

constexpr std::array<std::pair<std::string_view, Selection>, 3> kSelections = {{
    {"sequential", Selection::Sequential},
    {"random", Selection::Random},
    {"random_no_immediate_repeat", Selection::RandomNoImmediateRepeat},
}};
constexpr std::array<std::pair<std::string_view, LoopBegin>, 2> kLoopBegins = {{
    {"start", LoopBegin::Start},
    {"anywhere", LoopBegin::Anywhere},
}};
constexpr std::array<std::pair<std::string_view, Falloff>, 5> kFalloffs = {{
    {"inverse", Falloff::Inverse},
    {"inverse_square", Falloff::InverseSquare},
    {"linear", Falloff::Linear},
    {"logarithmic", Falloff::Logarithmic},
    {"curve", Falloff::Curve},
}};
constexpr std::array<std::pair<std::string_view, NoListener>, 2> kNoListeners = {{
    {"silent", NoListener::Silent},
    {"flat_fallback", NoListener::FlatFallback},
}};
constexpr std::array<std::pair<std::string_view, OcclusionMethod>, 3> kOcclusions = {{
    {"none", OcclusionMethod::None},
    {"ray", OcclusionMethod::Ray},
    {"volume", OcclusionMethod::Volume},
}};
constexpr std::array<std::pair<std::string_view, Virtualization>, 3> kVirtualizations = {{
    {"disabled", Virtualization::Disabled},
    {"track_position", Virtualization::TrackPosition},
    {"restart", Virtualization::Restart},
}};
constexpr std::array<std::pair<std::string_view, Despawn>, 3> kDespawns = {{
    {"stop", Despawn::Stop},
    {"fade_out", Despawn::FadeOut},
    {"detach_to_completion", Despawn::DetachToCompletion},
}};

/// The highest pitch ratio a play may draw: three octaves up.
constexpr double kMaximumPitch = 8.0;
/// The most a drive makes of a sound's gain: some twelve decibels.
constexpr double kMaximumDrivenGain = 4.0;

/// The result at `at` of a curve that runs straight from point to point,
/// holding its first and last results beyond them.
template <typename Point>
float along(const std::vector<Point>& curve, float Point::* place, float Point::* result, float at) noexcept {
    if (at <= curve.front().*place) {
        return curve.front().*result;
    }
    for (std::size_t next = 1; next < curve.size(); ++next) {
        const Point& kHigh = curve[next];
        if (at <= kHigh.*place) {
            const Point& kLow = curve[next - 1];
            // In doubles: two places may lie farther apart than a float holds.
            const double kFrom = kLow.*place;
            return static_cast<float>(
                std::lerp(double{kLow.*result}, double{kHigh.*result}, (at - kFrom) / (kHigh.*place - kFrom)));
        }
    }
    return curve.back().*result;
}

/// A `{minimum, maximum}` range; absent, both are `fallback`, and present at
/// that it is not canonical. `check` holds for each end.
template <typename Check>
result::Result<std::pair<float, float>>
range(const Record& record, std::string_view field, double fallback, Check check) {
    RAWFRAME_TRY_ASSIGN(const Value* value, record.optional(field, Value::Kind::Object));
    if (value == nullptr) {
        return std::pair{static_cast<float>(fallback), static_cast<float>(fallback)};
    }
    RAWFRAME_TRY_ASSIGN(const Record kRange, Record::of(*value, kRangeFields, record.pathOf(field)));
    RAWFRAME_TRY_ASSIGN(const Value* minimum, kRange.required("minimum", Value::Kind::Number));
    RAWFRAME_TRY_ASSIGN(const Value* maximum, kRange.required("maximum", Value::Kind::Number));
    const double kMinimum = *minimum->real();
    const double kMaximum = *maximum->real();
    if (kMinimum == fallback && kMaximum == fallback) {
        return document::notCanonical(record.pathOf(field), "a field at its default is omitted");
    }
    if (!check(kMinimum) || !check(kMaximum) || kMinimum > kMaximum) {
        return invalid(record.pathOf(field), "a range's ends are in bounds and its minimum at most its maximum");
    }
    return std::pair{static_cast<float>(kMinimum), static_cast<float>(kMaximum)};
}

result::Result<Drive>
readDrive(const Record& record, const std::vector<SoundParameter>& parameters, const SoundLimits& limits) {
    Drive drive;
    RAWFRAME_TRY_ASSIGN(const std::string_view kName, record.text("parameter"));
    const auto kParameter = std::ranges::find(parameters, kName, &SoundParameter::name);
    if (kParameter == parameters.end()) {
        return invalid(record.pathOf("parameter"), "the sound has no parameter of that name");
    }
    drive.parameter = static_cast<std::size_t>(kParameter - parameters.begin());
    RAWFRAME_TRY_ASSIGN(const std::string_view kOf, record.text("of"));
    if (kOf != "gain" && kOf != "pitch") {
        return invalid(record.pathOf("of"), "a drive moves the gain or the pitch");
    }
    drive.of = kOf == "gain" ? Driven::Gain : Driven::Pitch;
    RAWFRAME_TRY_ASSIGN(const Value* curve, record.required("curve", Value::Kind::Array));
    const std::string kCurvePath = record.pathOf("curve");
    if (curve->items().size() < 2 || curve->items().size() > limits.maximumCurvePoints) {
        return invalid(kCurvePath, "a curve has two points or more, within the limit");
    }
    for (std::size_t index = 0; index < curve->items().size(); ++index) {
        const std::string kPath = kCurvePath + "[" + std::to_string(index) + "]";
        RAWFRAME_TRY_ASSIGN(const Record kPoint, Record::of(curve->items()[index], kDrivePointFields, kPath));
        RAWFRAME_TRY_ASSIGN(const Value* value, kPoint.required("value", Value::Kind::Number));
        RAWFRAME_TRY_ASSIGN(const Value* result, kPoint.required("result", Value::Kind::Number));
        const auto kAt = static_cast<float>(*value->real());
        const double kResult = *result->real();
        if (!std::isfinite(kAt) || (!drive.curve.empty() && !(kAt > drive.curve.back().value))) {
            return invalid(kPoint.pathOf("value"), "a curve's values rise");
        }
        if (drive.of == Driven::Gain ? !(kResult >= 0 && kResult <= kMaximumDrivenGain)
                                     : !(kResult >= 1 / kMaximumPitch && kResult <= kMaximumPitch)) {
            return invalid(kPoint.pathOf("result"), "a driven gain is nought to 4, a driven pitch 0.125 to 8");
        }
        drive.curve.push_back({.value = kAt, .result = static_cast<float>(kResult)});
    }
    return drive;
}

} // namespace

result::Result<SoundDeclaration> readSound(std::string_view text, const Layout& layout, const SoundLimits& limits) {
    RAWFRAME_TRY_ASSIGN(const Value kRoot, document::parseCanonical(text));
    const Value* version = kRoot.find("formatVersion");
    if (version == nullptr || version->integer() != 1) {
        return invalid("formatVersion", "the format version is 1");
    }
    RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(kRoot, kDocumentFields, "$"));
    RAWFRAME_TRY_ASSIGN(const std::string_view kKind, kRecord.text("kind"));
    if (kKind != "audio.sound") {
        return invalid(kRecord.pathOf("kind"), "the kind is audio.sound");
    }
    SoundDeclaration sound;

    RAWFRAME_TRY_ASSIGN(const Value* variants, kRecord.required("variants", Value::Kind::Array));
    if (variants->items().empty() || variants->items().size() > limits.maximumVariants) {
        return invalid(kRecord.pathOf("variants"), "a sound has one variant or more, within the limit");
    }
    for (std::size_t index = 0; index < variants->items().size(); ++index) {
        const std::string kPath = kRecord.pathOf("variants") + "[" + std::to_string(index) + "]";
        RAWFRAME_TRY_ASSIGN(const Record kVariant, Record::of(variants->items()[index], kVariantFields, kPath));
        Variant variant;
        RAWFRAME_TRY_ASSIGN(const std::string_view kResource, kVariant.text("resource"));
        const base::Bits128Parse kParsed = base::parseBits128Hex(kResource);
        if (!kParsed.parsed || kParsed.value == base::Bits128{}) {
            return invalid(kVariant.pathOf("resource"),
                           "a variant is a resource identity of 32 lowercase hexadecimal digits, not nought");
        }
        variant.resource = kParsed.value;
        RAWFRAME_TRY_ASSIGN(const std::int64_t kWeight, kVariant.integer("weight", 1));
        if (kWeight < 1 || kWeight > 1'000'000) {
            return invalid(kVariant.pathOf("weight"), "a weight is 1 to 1000000");
        }
        variant.weight = static_cast<std::uint32_t>(kWeight);
        sound.variants.push_back(std::move(variant));
    }
    RAWFRAME_TRY_ASSIGN(sound.selection, closedWord(kRecord, "selection", kSelections));

    RAWFRAME_TRY_ASSIGN(const auto kVolume, range(kRecord, "volume", 0.0, [](double level) {
                            return std::isfinite(level) && level <= kMaximumDecibels;
                        }));
    sound.volumeMinimum = kVolume.first;
    sound.volumeMaximum = kVolume.second;
    RAWFRAME_TRY_ASSIGN(const auto kPitch, range(kRecord, "pitch", 1.0, [](double pitch) {
                            return pitch > 0 && pitch <= kMaximumPitch;
                        }));
    sound.pitchMinimum = kPitch.first;
    sound.pitchMaximum = kPitch.second;

    RAWFRAME_TRY_ASSIGN(const Value* parameters, kRecord.optional("parameters", Value::Kind::Array));
    if (parameters != nullptr) {
        if (parameters->items().empty() || parameters->items().size() > kMaximumSoundParameters) {
            return invalid(kRecord.pathOf("parameters"), "a sound's parameters are one to four");
        }
        for (std::size_t index = 0; index < parameters->items().size(); ++index) {
            const std::string kPath = kRecord.pathOf("parameters") + "[" + std::to_string(index) + "]";
            RAWFRAME_TRY_ASSIGN(const Record kParameter,
                                Record::of(parameters->items()[index], kParameterFields, kPath));
            RAWFRAME_TRY_ASSIGN(const std::string_view kName, kParameter.text("name"));
            RAWFRAME_TRY_ASSIGN(const Value* value, kParameter.required("value", Value::Kind::Number));
            const auto kValue = static_cast<float>(*value->real());
            if (kName.empty() || std::ranges::contains(sound.parameters, kName, &SoundParameter::name)) {
                return invalid(kParameter.pathOf("name"), "a sound's parameters have names of their own");
            }
            if (!std::isfinite(kValue)) {
                return invalid(kParameter.pathOf("value"), "a parameter's value is a number a float holds");
            }
            sound.parameters.push_back({.name = std::string{kName}, .value = kValue});
        }
    }
    RAWFRAME_TRY_ASSIGN(const Value* drives, kRecord.optional("drives", Value::Kind::Array));
    if (drives != nullptr) {
        if (drives->items().empty() || drives->items().size() > limits.maximumDrives) {
            return invalid(kRecord.pathOf("drives"), "a sound's drives are one or more, within the limit");
        }
        for (std::size_t index = 0; index < drives->items().size(); ++index) {
            const std::string kPath = kRecord.pathOf("drives") + "[" + std::to_string(index) + "]";
            RAWFRAME_TRY_ASSIGN(const Record kDrive, Record::of(drives->items()[index], kDriveFields, kPath));
            RAWFRAME_TRY_ASSIGN(Drive drive, readDrive(kDrive, sound.parameters, limits));
            sound.drives.push_back(std::move(drive));
        }
    }

    RAWFRAME_TRY_ASSIGN(const Value* loop, kRecord.optional("loop", Value::Kind::Object));
    if (loop != nullptr) {
        sound.loop = true;
        RAWFRAME_TRY_ASSIGN(const Record kLoop, Record::of(*loop, kLoopFields, kRecord.pathOf("loop")));
        RAWFRAME_TRY_ASSIGN(const Value* start, kLoop.optional("start", Value::Kind::Number));
        RAWFRAME_TRY_ASSIGN(const Value* end, kLoop.optional("end", Value::Kind::Number));
        if ((start == nullptr) != (end == nullptr)) {
            return invalid(kRecord.pathOf("loop"), "loop points come together");
        }
        if (start != nullptr) {
            const double kStart = *start->real();
            const double kEnd = *end->real();
            if (!(kStart >= 0 && kStart < kEnd && std::isfinite(kEnd))) {
                return invalid(kRecord.pathOf("loop"), "a loop starts at nought or later and ends after it starts");
            }
            sound.loopStart = static_cast<float>(kStart);
            sound.loopEnd = static_cast<float>(kEnd);
        }
        RAWFRAME_TRY_ASSIGN(sound.loopBegin, closedWord(kLoop, "begin", kLoopBegins));
    }

    RAWFRAME_TRY_ASSIGN(const std::string_view kBus, kRecord.text("bus"));
    const auto kBusId = base::parseHex64(kBus);
    const auto kBusIndex = kBusId ? layout.busWithId(*kBusId) : std::nullopt;
    if (!kBusIndex) {
        return invalid(kRecord.pathOf("bus"), "the layout has no bus of that identity");
    }
    sound.bus = *kBusIndex;
    RAWFRAME_TRY_ASSIGN(const std::optional<std::string_view> kSet, kRecord.optionalText("concurrency"));
    if (kSet) {
        const auto kFound = std::ranges::find(layout.concurrency, *kSet, &ConcurrencySet::name);
        if (kFound == layout.concurrency.end()) {
            return invalid(kRecord.pathOf("concurrency"), "the layout has no concurrency set of that name");
        }
        sound.concurrency = static_cast<std::size_t>(kFound - layout.concurrency.begin());
    }
    RAWFRAME_TRY_ASSIGN(const std::int64_t kPriority, kRecord.integer("priority", 0));
    if (kPriority < -limits.maximumPriority || kPriority > limits.maximumPriority) {
        return invalid(kRecord.pathOf("priority"), "a priority is within the limit either way");
    }
    sound.priority = static_cast<std::int32_t>(kPriority);
    RAWFRAME_TRY_ASSIGN(const std::optional<std::string_view> kLoading, kRecord.optionalText("loading"));
    if (kLoading == "preload") {
        return document::notCanonical(kRecord.pathOf("loading"), "a field at its default is omitted");
    }
    if (kLoading == "on_demand") {
        sound.loading = Loading::OnDemand;
    } else if (kLoading && kLoading != "stream") {
        return invalid(kRecord.pathOf("loading"), "loading is preload, stream, or on_demand");
    } else if (kLoading) {
        // A stream loops whole: it has one decoder, which starts over.
        if (sound.loopStart) {
            return invalid(kRecord.pathOf("loading"), "a streamed sound loops whole, without loop points");
        }
        sound.loading = Loading::Stream;
    }

    RAWFRAME_TRY_ASSIGN(const Value* attenuation, kRecord.optional("attenuation", Value::Kind::Object));
    if (attenuation != nullptr) {
        RAWFRAME_TRY_ASSIGN(const Record kBlock,
                            Record::of(*attenuation, kAttenuationFields, kRecord.pathOf("attenuation")));
        Attenuation made;
        RAWFRAME_TRY_ASSIGN(const Value* minimum, kBlock.required("minimumDistance", Value::Kind::Number));
        RAWFRAME_TRY_ASSIGN(const Value* maximum, kBlock.required("maximumDistance", Value::Kind::Number));
        const double kMinimum = *minimum->real();
        const double kMaximum = *maximum->real();
        if (!(kMinimum > 0 && kMinimum < kMaximum && std::isfinite(kMaximum))) {
            return invalid(kRecord.pathOf("attenuation"), "distances are above nought, the minimum below the maximum");
        }
        made.minimumDistance = static_cast<float>(kMinimum);
        made.maximumDistance = static_cast<float>(kMaximum);
        RAWFRAME_TRY_ASSIGN(made.falloff, closedWord(kBlock, "falloff", kFalloffs));
        RAWFRAME_TRY_ASSIGN(made.noListener, closedWord(kBlock, "noListener", kNoListeners));
        // A curve's points, given with a curve falloff and only then.
        RAWFRAME_TRY_ASSIGN(const Value* curve, kBlock.optional("curve", Value::Kind::Array));
        const std::string kCurvePath = kBlock.pathOf("curve");
        if ((curve != nullptr) != (made.falloff == Falloff::Curve)) {
            return invalid(kCurvePath, "a curve falloff has its points, and only it");
        }
        if (curve != nullptr) {
            if (curve->items().size() < 2 || curve->items().size() > limits.maximumCurvePoints) {
                return invalid(kCurvePath, "a curve has two points or more, within the limit");
            }
            for (std::size_t index = 0; index < curve->items().size(); ++index) {
                const std::string kPath = kCurvePath + "[" + std::to_string(index) + "]";
                RAWFRAME_TRY_ASSIGN(const Record kPoint, Record::of(curve->items()[index], kCurvePointFields, kPath));
                RAWFRAME_TRY_ASSIGN(const Value* distance, kPoint.required("distance", Value::Kind::Number));
                RAWFRAME_TRY_ASSIGN(const Value* gain, kPoint.required("gain", Value::Kind::Number));
                const double kDistance = *distance->real();
                const double kGain = *gain->real();
                const double kAfter = made.curve.empty() ? kMinimum : made.curve.back().distance;
                if (!(kDistance >= kMinimum && kDistance <= kMaximum) ||
                    (!made.curve.empty() && !(kDistance > kAfter)) || !(kGain >= 0 && kGain <= 1)) {
                    return invalid(kPath,
                                   "a curve's distances rise within the minimum and maximum, each gain nought to one");
                }
                made.curve.push_back(
                    CurvePoint{.distance = static_cast<float>(kDistance), .gain = static_cast<float>(kGain)});
            }
        }
        // An emission cone, its inner angle within its outer.
        RAWFRAME_TRY_ASSIGN(const Value* cone, kBlock.optional("cone", Value::Kind::Object));
        if (cone != nullptr) {
            const std::string kConePath = kBlock.pathOf("cone");
            RAWFRAME_TRY_ASSIGN(const Record kCone, Record::of(*cone, kConeFields, kConePath));
            RAWFRAME_TRY_ASSIGN(const Value* inner, kCone.required("innerDegrees", Value::Kind::Number));
            RAWFRAME_TRY_ASSIGN(const Value* outer, kCone.required("outerDegrees", Value::Kind::Number));
            RAWFRAME_TRY_ASSIGN(const Value* outerGain, kCone.required("outerGain", Value::Kind::Number));
            const double kInner = *inner->real();
            const double kOuter = *outer->real();
            const double kOuterGain = *outerGain->real();
            if (!(kInner >= 0 && kInner <= kOuter && kOuter <= 360) || !(kOuterGain >= 0 && kOuterGain <= 1)) {
                return invalid(kConePath,
                               "a cone's inner angle is within its outer, both 0 to 360, its outer gain 0 to 1");
            }
            made.cone = Cone{.innerDegrees = static_cast<float>(kInner),
                             .outerDegrees = static_cast<float>(kOuter),
                             .outerGain = static_cast<float>(kOuterGain)};
        }
        RAWFRAME_TRY_ASSIGN(const Value* doppler, kBlock.optional("doppler", Value::Kind::Number));
        if (doppler != nullptr) {
            const double kDoppler = *doppler->real();
            if (!(kDoppler >= 0 && kDoppler <= 4)) {
                return invalid(kBlock.pathOf("doppler"), "doppler is nought to four");
            }
            made.doppler = static_cast<float>(kDoppler);
        }
        RAWFRAME_TRY_ASSIGN(const Value* air, kBlock.optional("air", Value::Kind::Number));
        if (air != nullptr) {
            const double kAir = *air->real();
            if (!(kAir >= 0 && kAir <= 4)) {
                return invalid(kBlock.pathOf("air"), "air is nought to four");
            }
            made.air = static_cast<float>(kAir);
        }
        // A volume's radius, given with volume occlusion and only then.
        RAWFRAME_TRY_ASSIGN(made.occlusion, closedWord(kBlock, "occlusion", kOcclusions));
        RAWFRAME_TRY_ASSIGN(const Value* radius, kBlock.optional("occlusionRadius", Value::Kind::Number));
        if ((radius != nullptr) != (made.occlusion == OcclusionMethod::Volume)) {
            return invalid(kBlock.pathOf("occlusionRadius"), "volume occlusion has its radius, and only it");
        }
        if (radius != nullptr) {
            const double kRadius = *radius->real();
            if (!(kRadius >= 0.01 && kRadius <= 100)) {
                return invalid(kBlock.pathOf("occlusionRadius"), "an occlusion radius is 0.01 to 100 meters");
            }
            made.occlusionRadius = static_cast<float>(kRadius);
        }
        sound.attenuation = made;
    }
    RAWFRAME_TRY_ASSIGN(sound.virtualization, closedWord(kRecord, "virtualization", kVirtualizations));
    RAWFRAME_TRY_ASSIGN(sound.despawn, closedWord(kRecord, "despawn", kDespawns));
    return sound;
}

float attenuate(const Attenuation& attenuation, float distance) noexcept {
    const float kMinimum = attenuation.minimumDistance;
    const float kMaximum = attenuation.maximumDistance;
    // A distance that is not a number is nowhere to be heard.
    if (std::isnan(distance)) {
        return 0;
    }
    if (distance <= kMinimum) {
        return 1;
    }
    if (distance >= kMaximum) {
        return 0;
    }
    switch (attenuation.falloff) {
    case Falloff::Inverse:
        return kMinimum / distance;
    case Falloff::InverseSquare:
        return (kMinimum * kMinimum) / (distance * distance);
    case Falloff::Linear:
        return 1.0F - ((distance - kMinimum) / (kMaximum - kMinimum));
    case Falloff::Logarithmic:
        return 1.0F - (std::log(distance / kMinimum) / std::log(kMaximum / kMinimum));
    case Falloff::Curve:
        return attenuation.curve.empty() ? 0
                                         : along(attenuation.curve, &CurvePoint::distance, &CurvePoint::gain, distance);
    }
    return 0;
}

float driven(const SoundDeclaration& sound, Driven of, const GivenParameters& given) noexcept {
    double product = 1;
    for (const Drive& kDrive : sound.drives) {
        if (kDrive.of != of) {
            continue;
        }
        float value = sound.parameters[kDrive.parameter].value;
        if (kDrive.parameter < std::min(std::size_t{given.given}, given.values.size()) &&
            std::isfinite(given.values.at(kDrive.parameter))) {
            value = given.values.at(kDrive.parameter);
        }
        product *= along(kDrive.curve, &DrivePoint::value, &DrivePoint::result, value);
    }
    // Eight drives together are held to what one is.
    return static_cast<float>(of == Driven::Gain ? std::min(product, kMaximumDrivenGain)
                                                 : std::clamp(product, 1 / kMaximumPitch, kMaximumPitch));
}

float coneGain(const Cone& cone, float degrees) noexcept {
    // Each angle is the whole cone's: a listener is off its axis by half.
    const float kInner = cone.innerDegrees / 2;
    const float kOuter = cone.outerDegrees / 2;
    if (std::isnan(degrees) || degrees <= kInner) {
        return 1;
    }
    if (degrees >= kOuter) {
        return cone.outerGain;
    }
    const float kAlong = (degrees - kInner) / (kOuter - kInner);
    return 1.0F + ((cone.outerGain - 1.0F) * kAlong);
}

float dopplerPitch(float doppler, float listenerToward, float sourceToward) noexcept {
    if (!(doppler > 0)) {
        return 1;
    }
    // Neither may close at sound's speed or more: the pitch is held instead.
    const float kListener = std::clamp(listenerToward * doppler, -kSpeedOfSound * 0.9F, kSpeedOfSound * 0.9F);
    const float kSource = std::clamp(sourceToward * doppler, -kSpeedOfSound * 0.9F, kSpeedOfSound * 0.9F);
    const float kPitch = (kSpeedOfSound + kListener) / (kSpeedOfSound - kSource);
    return std::isfinite(kPitch) ? std::clamp(kPitch, 0.5F, 2.0F) : 1.0F;
}

} // namespace rawframe::audio
