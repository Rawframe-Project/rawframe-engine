#include "layout_reading.h"

#include "fields.h"
#include "rawframe/base/bits128.h"
#include "rawframe/base/hex64.h"
#include "rawframe/document/errors.h"
#include "rawframe/document/json.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>

namespace rawframe::audio {

namespace {

using document::invalid;
using document::Record;
using document::Value;

constexpr std::array<std::string_view, 5> kControlFields = {"name", "value", "glide", "source", "drives"};
constexpr std::array<std::string_view, 2> kSourceFields = {"component", "field"};
constexpr std::array<std::string_view, 2> kDrivePointFields = {"value", "result"};
constexpr std::array<std::string_view, 5> kDriveFields = {"bus", "parameter", "effect", "band", "curve"};

/// The longest a control's glide is, in seconds.
constexpr double kLongestGlide = 10.0;
/// The longest path to a field of a component.
constexpr std::size_t kLongestField = 128;

/// The same effect value, wherever it is named.
bool samePlace(const SnapshotEffect& one, const SnapshotEffect& other) noexcept {
    return one.bus == other.bus && one.effect == other.effect && one.band == other.band &&
           one.parameter == other.parameter;
}

/// One value a control drives: a bus's volume or pitch, or an effect's
/// value no snapshot moves and no other drive drives.
result::Result<ControlDrive>
readDrive(const Record& record, const Control& control, const Layout& layout, const LayoutLimits& limits) {
    ControlDrive drive;
    RAWFRAME_TRY_ASSIGN(const std::string_view kParameter, record.text("parameter"));
    if (kParameter == "volume" || kParameter == "pitch") {
        drive.target = kParameter == "volume" ? DriveTarget::Volume : DriveTarget::Pitch;
        RAWFRAME_TRY_ASSIGN(drive.place.bus, busNamed(record, layout));
        for (const std::string_view kField : {std::string_view{"effect"}, std::string_view{"band"}}) {
            RAWFRAME_TRY_ASSIGN(const std::int64_t kPlace, record.integer(kField, 0));
            if (kPlace != 0) {
                return invalid(record.pathOf(kField), "only an effect's value names an effect or a band");
            }
        }
        const bool kTwice = std::ranges::any_of(control.drives, [&drive](const ControlDrive& other) {
            return other.target == drive.target && other.place.bus == drive.place.bus;
        });
        if (kTwice) {
            return invalid(record.pathOf("parameter"), "a control drives each bus's volume and pitch once");
        }
    } else {
        drive.target = DriveTarget::Effect;
        RAWFRAME_TRY_ASSIGN(drive.place, effectPlace(record, layout));
        const auto kDriven = [&drive](const ControlDrive& other) {
            return other.target == DriveTarget::Effect && samePlace(other.place, drive.place);
        };
        const bool kElsewhere = std::ranges::any_of(control.drives, kDriven) ||
                                std::ranges::any_of(layout.controls, [&kDriven](const Control& other) {
                                    return std::ranges::any_of(other.drives, kDriven);
                                });
        if (kElsewhere) {
            return invalid(record.pathOf("parameter"), "an effect's value is driven by one control");
        }
        const bool kSnapshot = std::ranges::any_of(layout.snapshots, [&drive](const Snapshot& snapshot) {
            return std::ranges::any_of(snapshot.effects, [&drive](const SnapshotEffect& moved) {
                return samePlace(moved, drive.place);
            });
        });
        if (kSnapshot) {
            return invalid(record.pathOf("parameter"), "a snapshot moves that value, so no control drives it");
        }
    }
    const auto kTaken = [&drive, &layout](double result) {
        switch (drive.target) {
        case DriveTarget::Volume:
            return std::isfinite(result) && result <= kMaximumDecibels;
        case DriveTarget::Pitch:
            return result >= kLowestDrivenPitch && result <= kHighestDrivenPitch;
        case DriveTarget::Effect:
            return inRange(
                layout.buses[drive.place.bus].effects[drive.place.effect].type, drive.place.parameter, result);
        }
        return false;
    };
    RAWFRAME_TRY_ASSIGN(
        drive.curve,
        readDriveCurve(record,
                       limits.maximumControlPoints,
                       kTaken,
                       drive.target == DriveTarget::Volume  ? "a volume is finite and at most 24 decibels"
                       : drive.target == DriveTarget::Pitch ? "a driven pitch is 0.125 to 8"
                                                            : "the value is outside the parameter's range"));
    return drive;
}

} // namespace

result::Result<std::size_t> busNamed(const Record& record, const Layout& layout) {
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

result::Result<SnapshotEffect> effectPlace(const Record& record, const Layout& layout) {
    SnapshotEffect made;
    RAWFRAME_TRY_ASSIGN(made.bus, busNamed(record, layout));
    RAWFRAME_TRY_ASSIGN(const std::int64_t kEffect, record.integer("effect", 0));
    const Bus& kBus = layout.buses[made.bus];
    if (kEffect < 0 || static_cast<std::uint64_t>(kEffect) >= kBus.effects.size()) {
        return invalid(record.pathOf("effect"), "the bus has no effect at that place");
    }
    made.effect = static_cast<std::size_t>(kEffect);
    const Effect& kWritten = kBus.effects[made.effect];
    RAWFRAME_TRY_ASSIGN(const std::string_view kName, record.text("parameter"));
    const auto kNamed = std::ranges::find(kParameterNames, kName, &std::pair<std::string_view, EffectParameter>::first);
    if (kNamed == kParameterNames.end() || !rangeOf(kWritten.type, kNamed->second).has_value()) {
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
    return made;
}

result::Result<std::vector<DrivePoint>>
readDriveCurve(const Record& record, std::size_t most, const std::function<bool(double)>& taken, std::string_view why) {
    RAWFRAME_TRY_ASSIGN(const Value* curve, record.required("curve", Value::Kind::Array));
    const std::string kCurvePath = record.pathOf("curve");
    if (curve->items().size() < 2 || curve->items().size() > most) {
        return invalid(kCurvePath, "a curve has two points or more, within the limit");
    }
    std::vector<DrivePoint> points;
    for (std::size_t index = 0; index < curve->items().size(); ++index) {
        const std::string kPath = kCurvePath + "[" + std::to_string(index) + "]";
        RAWFRAME_TRY_ASSIGN(const Record kPoint, Record::of(curve->items()[index], kDrivePointFields, kPath));
        RAWFRAME_TRY_ASSIGN(const Value* value, kPoint.required("value", Value::Kind::Number));
        RAWFRAME_TRY_ASSIGN(const Value* result, kPoint.required("result", Value::Kind::Number));
        const auto kAt = static_cast<float>(*value->real());
        const double kResult = *result->real();
        if (!std::isfinite(kAt) || (!points.empty() && !(kAt > points.back().value))) {
            return invalid(kPoint.pathOf("value"), "a curve's values rise");
        }
        if (!taken(kResult)) {
            return invalid(kPoint.pathOf("result"), why);
        }
        points.push_back({.value = kAt, .result = static_cast<float>(kResult)});
    }
    return points;
}

result::Status readControls(const Record& root, Layout& layout, const LayoutLimits& limits) {
    RAWFRAME_TRY_ASSIGN(const Value* list, root.optional("controls", Value::Kind::Array));
    if (list == nullptr) {
        return {};
    }
    if (list->items().empty()) {
        return document::notCanonical(root.pathOf("controls"), "a field at its default is omitted");
    }
    if (list->items().size() > limits.maximumControls) {
        return invalid(root.pathOf("controls"), "more controls than allowed");
    }
    for (std::size_t index = 0; index < list->items().size(); ++index) {
        const std::string kPath = root.pathOf("controls") + "[" + std::to_string(index) + "]";
        RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(list->items()[index], kControlFields, kPath));
        Control made;
        RAWFRAME_TRY_ASSIGN(const std::string_view kName, kRecord.text("name"));
        if (!machineName(kName, limits.maximumNameLength)) {
            return invalid(kRecord.pathOf("name"),
                           "a name is a lowercase letter, then letters, digits, or underscores");
        }
        if (std::ranges::contains(layout.controls, kName, &Control::name)) {
            return invalid(kRecord.pathOf("name"), "a control's name is used once");
        }
        made.name = std::string{kName};
        RAWFRAME_TRY_ASSIGN(const double kValue, kRecord.real("value", 0.0));
        made.value = static_cast<float>(kValue);
        if (!std::isfinite(made.value)) {
            return invalid(kRecord.pathOf("value"), "a control's value is a finite number");
        }
        RAWFRAME_TRY_ASSIGN(made.glide,
                            fixed(kRecord, "glide", 0.0, 0.0, kLongestGlide, "a control's glide is 0 to 10 seconds"));
        RAWFRAME_TRY_ASSIGN(const Value* source, kRecord.optional("source", Value::Kind::Object));
        if (source != nullptr) {
            RAWFRAME_TRY_ASSIGN(const Record kSource, Record::of(*source, kSourceFields, kRecord.pathOf("source")));
            RAWFRAME_TRY_ASSIGN(const std::string_view kComponent, kSource.text("component"));
            const base::Bits128Parse kParsed = base::parseBits128Hex(kComponent);
            if (!kParsed.parsed || kParsed.value == base::Bits128{}) {
                return invalid(kSource.pathOf("component"),
                               "a component is its type identity, 32 lowercase hexadecimal digits, not nought");
            }
            RAWFRAME_TRY_ASSIGN(const std::string_view kField, kSource.text("field"));
            if (kField.empty() || kField.size() > kLongestField) {
                return invalid(kSource.pathOf("field"), "a field is named as its component's type names it");
            }
            made.source = ControlSource{.component = kParsed.value, .field = std::string{kField}};
        }
        RAWFRAME_TRY_ASSIGN(const Value* drives, kRecord.required("drives", Value::Kind::Array));
        if (drives->items().empty() || drives->items().size() > limits.maximumControlDrives) {
            return invalid(kRecord.pathOf("drives"), "a control drives 1 to 16 values");
        }
        for (std::size_t at = 0; at < drives->items().size(); ++at) {
            const std::string kDrivePath = kRecord.pathOf("drives") + "[" + std::to_string(at) + "]";
            RAWFRAME_TRY_ASSIGN(const Record kDrive, Record::of(drives->items()[at], kDriveFields, kDrivePath));
            RAWFRAME_TRY_ASSIGN(ControlDrive drive, readDrive(kDrive, made, layout, limits));
            made.drives.push_back(std::move(drive));
        }
        layout.controls.push_back(std::move(made));
    }
    return {};
}

} // namespace rawframe::audio
