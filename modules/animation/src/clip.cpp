#include "rawframe/animation/clip.h"

#include "rawframe/animation/errors.h"
#include "rawframe/document/json.h"
#include "text.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <span>
#include <tuple>

namespace rawframe::animation {

namespace {

using document::Value;

std::unexpected<result::Error> invalid(std::string_view why) {
    return result::fail(result::ErrorClass::InvalidArgument, kAnimationDomain, code(AnimationError::ClipInvalid), why);
}

std::unexpected<result::Error> overLimit(std::string_view why) {
    return result::fail(result::ErrorClass::InvalidArgument, kAnimationDomain, code(AnimationError::OverLimit), why);
}

constexpr std::array<std::string_view, 5> kChannels{"translation", "rotation", "scale", "float", "discrete"};
/// A discrete key's greatest value: a u32's.
constexpr double kDiscreteLimit = 4294967295.0;
constexpr std::array<std::string_view, 3> kInterpolations{"linear", "step", "cubic"};
constexpr std::array<std::string_view, 2> kLoops{"clamp", "loop"};
constexpr std::array<std::string_view, 2> kBases{"bind", "first_frame"};
constexpr std::array<std::string_view, 2> kRelevances{"presentation", "simulation"};

/// Within the clip: up to its duration, short of it when it loops.
bool within(const Clip& clip, double time) {
    return time >= 0.0 && (clip.loop == Loop::Loop ? time < clip.duration : time <= clip.duration);
}

result::Status keysInForm(const Clip& clip, const Track& track, const ClipLimits& limits) {
    if (track.keys.size() > limits.maximumTrackKeys) {
        return overLimit("a track has more keys than its limit");
    }
    if (track.keys.empty()) {
        return invalid("a track has a key");
    }
    const std::size_t kWidth = widthOf(track.channel);
    for (std::size_t at = 0; at < track.keys.size(); ++at) {
        const Key& key = track.keys[at];
        if (!within(clip, key.time) || (at > 0 && !(track.keys[at - 1].time < key.time))) {
            return invalid("a track's keys are in strictly increasing time within the clip, short of its duration "
                           "when it loops");
        }
        // What a key does not use is nought, so one key has one form.
        const std::span<const double> kValue{key.value};
        const bool kCubic = key.interpolation == Interpolation::Cubic;
        const bool kUnused = std::ranges::all_of(kValue.subspan(kWidth),
                                                 [](double each) {
                                                     return each == 0.0;
                                                 }) &&
                             (kCubic ? std::ranges::all_of(std::span{key.in}.subspan(kWidth),
                                                           [](double each) {
                                                               return each == 0.0;
                                                           }) &&
                                           std::ranges::all_of(std::span{key.out}.subspan(kWidth),
                                                               [](double each) {
                                                                   return each == 0.0;
                                                               })
                                     : key.in == std::array<double, 4>{} && key.out == std::array<double, 4>{});
        if (!finite(key.value) || !finite(key.in) || !finite(key.out) || !kUnused) {
            return invalid("a key's value and tangents are finite numbers, as many as its channel has");
        }
        if (track.channel == Channel::Rotation && (kCubic || !unit(key.value))) {
            return invalid("a rotation's keys are unit quaternions, stepped or turned by slerp");
        }
        if (track.channel == Channel::Discrete &&
            (key.interpolation != Interpolation::Step || key.value[0] != std::trunc(key.value[0]) ||
             key.value[0] < 0.0 || key.value[0] > kDiscreteLimit)) {
            return invalid("a discrete track's keys are stepped whole numbers from nought to 4294967295");
        }
    }
    return {};
}

result::Status eventsInForm(const Clip& clip) {
    std::map<std::uint64_t, std::string_view> names;
    std::map<std::string_view, std::uint64_t> events;
    for (std::size_t at = 0; at < clip.events.size(); ++at) {
        const ClipEvent& event = clip.events[at];
        if (!within(clip, event.time) || (at > 0 && clip.events[at - 1].time > event.time)) {
            return invalid("a clip's events are in time order within it");
        }
        if (event.until.has_value() && (!within(clip, *event.until) || *event.until == event.time ||
                                        (*event.until < event.time && clip.loop != Loop::Loop))) {
            return invalid(
                "an event that lasts ends within its clip and after its time, or before it over a loop's wrap");
        }
        if (event.event == 0 || !machineName(event.name)) {
            return invalid("an event is its identity and a machine name");
        }
        const auto [kName, kNewName] = names.emplace(event.event, event.name);
        const auto [kEvent, kNewEvent] = events.emplace(event.name, event.event);
        if ((!kNewName && kName->second != event.name) || (!kNewEvent && kEvent->second != event.event)) {
            return invalid("an event's identity and name are one to each other within a clip");
        }
    }
    for (std::size_t at = 0; at < clip.syncMarkers.size(); ++at) {
        const SyncMarker& marker = clip.syncMarkers[at];
        if (!within(clip, marker.time) || !machineName(marker.name) ||
            (at > 0 && clip.syncMarkers[at - 1].time > marker.time)) {
            return invalid("a clip's sync markers are machine names in time order within it");
        }
    }
    return {};
}

Value keyOf(const Key& key, std::size_t width) {
    Value made = Value::object();
    made.add("time", Value::real(key.time));
    made.add("value", arrayOf(key.value, width));
    if (key.interpolation != Interpolation::Linear) {
        made.add("interpolation",
                 Value::string(std::string{kInterpolations[static_cast<std::size_t>(key.interpolation)]}));
    }
    if (key.interpolation == Interpolation::Cubic) {
        made.add("in", arrayOf(key.in, width));
        made.add("out", arrayOf(key.out, width));
    }
    return made;
}

result::Result<Key> readKey(const Value& each, std::size_t width) {
    const Value* interpolation = each.find("interpolation");
    const std::optional<std::size_t> kInterpolation =
        interpolation != nullptr ? placeOf(kInterpolations, interpolation) : std::optional<std::size_t>{0};
    const bool kCubic = kInterpolation == static_cast<std::size_t>(Interpolation::Cubic);
    const bool kShape = kCubic                     ? hasMembers(each, {"time", "value", "interpolation", "in", "out"})
                        : interpolation != nullptr ? hasMembers(each, {"time", "value", "interpolation"})
                                                   : hasMembers(each, {"time", "value"});
    const std::optional<double> kTime = kShape ? numberOf(each.find("time")) : std::nullopt;
    const auto kValue = kShape ? numbersOf(each.find("value"), width) : std::nullopt;
    const auto kIn = kShape && kCubic ? numbersOf(each.find("in"), width) : std::optional<std::array<double, 4>>{};
    const auto kOut = kShape && kCubic ? numbersOf(each.find("out"), width) : std::optional<std::array<double, 4>>{};
    if (!kInterpolation.has_value() || !kTime.has_value() || !kValue.has_value() ||
        (kCubic && (!kIn.has_value() || !kOut.has_value()))) {
        return invalid("a key is a time, a value, and optionally an interpolation, with tangents when cubic");
    }
    return Key{.time = *kTime,
               .value = *kValue,
               .interpolation = static_cast<Interpolation>(*kInterpolation),
               .in = kIn.value_or(std::array<double, 4>{}),
               .out = kOut.value_or(std::array<double, 4>{})};
}

/// A track whose keys are at most `room`, what is left of the clip's.
result::Result<Track> readTrack(const Value& each, const ClipLimits& limits, std::size_t room) {
    const bool kDrifts = each.find("drift") != nullptr;
    const bool kProperty = each.find("component") != nullptr;
    std::optional<PropertyBinding> property;
    std::optional<base::Bits128> kBone;
    if (kProperty && hasMembers(each, {"component", "field", "channel", "keys"})) {
        const std::optional<base::Bits128> kComponent = bits128Of(each.find("component"));
        if (kComponent.has_value() && each.find("field")->kind() == Value::Kind::String) {
            property = PropertyBinding{.component = *kComponent, .field = *each.find("field")->text()};
            kBone = base::Bits128{};
        }
    } else if (!kProperty && (kDrifts ? hasMembers(each, {"bone", "channel", "keys", "drift"})
                                      : hasMembers(each, {"bone", "channel", "keys"}))) {
        kBone = bits128Of(each.find("bone"));
    }
    const std::optional<std::size_t> kChannel =
        kBone.has_value() ? placeOf(kChannels, each.find("channel")) : std::nullopt;
    if (!kChannel.has_value() || each.find("keys")->kind() != Value::Kind::Array) {
        return invalid("a track is a bone or a component's field, a channel, keys, and a bone's optional drift");
    }
    const Value& keys = *each.find("keys");
    if (keys.items().size() > limits.maximumTrackKeys) {
        return overLimit("a track has more keys than its limit");
    }
    if (keys.items().size() > room) {
        return overLimit("a clip has more keys than its limit");
    }
    Track track{.bone = *kBone,
                .channel = static_cast<Channel>(*kChannel),
                .keys = {},
                .drift = std::nullopt,
                .property = std::move(property)};
    if (kDrifts) {
        track.drift = numbersOf(each.find("drift"), widthOf(track.channel));
        if (!track.drift.has_value()) {
            return invalid("a track's drift is as many numbers as its channel has");
        }
    }
    for (const Value& key : keys.items()) {
        RAWFRAME_TRY_ASSIGN(Key made, readKey(key, widthOf(track.channel)));
        track.keys.push_back(made);
    }
    return track;
}

} // namespace

result::Status validate(const Clip& clip, const ClipLimits& limits) {
    if (clip.tracks.size() > limits.maximumTracks) {
        return overLimit("a clip has more tracks than its limit");
    }
    std::size_t keys = 0;
    for (const Track& track : clip.tracks) {
        keys += track.keys.size();
        if (keys > limits.maximumClipKeys) {
            return overLimit("a clip has more keys than its limit");
        }
    }
    if (clip.events.size() + clip.syncMarkers.size() > limits.maximumEvents) {
        return overLimit("a clip has more events and sync markers than its limit");
    }
    if (!(clip.duration > 0.0) || !finite(std::span{&clip.duration, 1})) {
        return invalid("a clip's duration is a finite number of seconds past nought");
    }
    const bool kBones = std::ranges::any_of(clip.tracks, [](const Track& track) {
        return !track.property.has_value();
    });
    if (clip.skeleton == base::Bits128{} || (kBones && !clip.skeleton.has_value())) {
        return invalid("a clip with a bone's track names its skeleton");
    }
    std::vector<std::tuple<base::Bits128, Channel>> bindings;
    std::vector<PropertyBinding> properties;
    for (const Track& track : clip.tracks) {
        if (track.property.has_value()) {
            if (track.bone != base::Bits128{} || !propertyChannel(track.channel) ||
                track.property->component == base::Bits128{} || !machineName(track.property->field) ||
                track.drift.has_value() || clip.additive.has_value()) {
                return invalid("a property track names a component and a field, is float or discrete, and is in a "
                               "clip of poses");
            }
            RAWFRAME_TRY(keysInForm(clip, track, limits));
            properties.push_back(*track.property);
            continue;
        }
        if (track.bone == base::Bits128{} || propertyChannel(track.channel)) {
            return invalid("a bone track names its bone and a bone's channel");
        }
        RAWFRAME_TRY(keysInForm(clip, track, limits));
        if (track.drift.has_value()) {
            const bool kUnused = track.channel == Channel::Rotation || (*track.drift)[3] == 0.0;
            if (clip.loop != Loop::Loop || clip.additive.has_value() || track.channel == Channel::Scale ||
                !finite(*track.drift) || !kUnused || (track.channel == Channel::Rotation && !unit(*track.drift))) {
                return invalid("a drift is a looping clip's of poses, on a translation or a unit rotation");
            }
        }
        bindings.emplace_back(track.bone, track.channel);
    }
    std::ranges::sort(bindings);
    std::ranges::sort(properties);
    if (std::ranges::adjacent_find(bindings) != bindings.end() ||
        std::ranges::adjacent_find(properties) != properties.end()) {
        return invalid("a clip has one track for a bone's channel, and one for a field");
    }
    return eventsInForm(clip);
}

result::Result<std::string> writeClip(const Clip& clip, const ClipLimits& limits) {
    RAWFRAME_TRY(validate(clip, limits));
    Value tracks = Value::array();
    for (const Track& track : clip.tracks) {
        Value keys = Value::array();
        for (const Key& key : track.keys) {
            keys.push(keyOf(key, widthOf(track.channel)));
        }
        Value made = Value::object();
        if (track.property.has_value()) {
            made.add("component", Value::string(hexOf(track.property->component)));
            made.add("field", Value::string(track.property->field));
        } else {
            made.add("bone", Value::string(hexOf(track.bone)));
        }
        made.add("channel", Value::string(std::string{kChannels[static_cast<std::size_t>(track.channel)]}));
        made.add("keys", std::move(keys));
        if (track.drift.has_value()) {
            made.add("drift", arrayOf(*track.drift, widthOf(track.channel)));
        }
        tracks.push(std::move(made));
    }
    Value events = Value::array();
    for (const ClipEvent& event : clip.events) {
        Value made = Value::object();
        made.add("event", Value::string(hexOf(event.event)));
        made.add("name", Value::string(event.name));
        made.add("time", Value::real(event.time));
        if (event.until.has_value()) {
            made.add("until", Value::real(*event.until));
        }
        made.add("relevance", Value::string(std::string{kRelevances[static_cast<std::size_t>(event.relevance)]}));
        events.push(std::move(made));
    }
    Value markers = Value::array();
    for (const SyncMarker& marker : clip.syncMarkers) {
        Value made = Value::object();
        made.add("name", Value::string(marker.name));
        made.add("time", Value::real(marker.time));
        markers.push(std::move(made));
    }
    Value made = Value::object();
    made.add("formatVersion", Value::integer(1));
    made.add("kind", Value::string("animation.clip"));
    if (clip.skeleton.has_value()) {
        made.add("skeleton", Value::string(hexOf(*clip.skeleton)));
    }
    made.add("duration", Value::real(clip.duration));
    made.add("loop", Value::string(std::string{kLoops[static_cast<std::size_t>(clip.loop)]}));
    if (clip.additive.has_value()) {
        made.add("additive", Value::string(std::string{kBases[static_cast<std::size_t>(*clip.additive)]}));
    }
    made.add("tracks", std::move(tracks));
    made.add("events", std::move(events));
    made.add("syncMarkers", std::move(markers));
    return document::write(made);
}

result::Result<Clip> readClip(std::string_view text, const ClipLimits& limits) {
    auto parsed = document::parse(text);
    if (!parsed.has_value()) {
        return std::unexpected<result::Error>{std::move(parsed).error()};
    }
    const Value* kind = parsed->find("kind");
    const bool kBound = parsed->find("skeleton") != nullptr;
    const Value* additive = parsed->find("additive");
    // Every member it must have, and those it may, each once.
    const std::size_t kMembers = 7 + (kBound ? 1U : 0U) + (additive != nullptr ? 1U : 0U);
    const bool kShape = parsed->kind() == Value::Kind::Object && parsed->names().size() == kMembers &&
                        std::ranges::all_of(
                            std::array<std::string_view, 7>{
                                "formatVersion", "kind", "duration", "loop", "tracks", "events", "syncMarkers"},
                            [&parsed](std::string_view name) {
                                return parsed->find(name) != nullptr;
                            });
    if (!kShape || kind->text() == nullptr || *kind->text() != "animation.clip" ||
        parsed->find("formatVersion")->integer() != 1) {
        return invalid("a clip is format version 1, kind animation.clip, an optional skeleton, a duration, a loop, "
                       "an optional additive basis, tracks, events, and sync markers");
    }
    const std::optional<std::size_t> kBasis = additive != nullptr ? placeOf(kBases, additive) : std::nullopt;
    if (additive != nullptr && !kBasis.has_value()) {
        return invalid("an additive clip's basis is bind or first_frame");
    }
    const std::optional<base::Bits128> kSkeleton = kBound ? bits128Of(parsed->find("skeleton")) : std::nullopt;
    const std::optional<double> kDuration = numberOf(parsed->find("duration"));
    const std::optional<std::size_t> kLoop = placeOf(kLoops, parsed->find("loop"));
    const Value& tracks = *parsed->find("tracks");
    const Value& events = *parsed->find("events");
    const Value& markers = *parsed->find("syncMarkers");
    if ((kBound && !kSkeleton.has_value()) || !kDuration.has_value() || !kLoop.has_value() ||
        tracks.kind() != Value::Kind::Array || events.kind() != Value::Kind::Array ||
        markers.kind() != Value::Kind::Array) {
        return invalid("a clip's skeleton is 32 hex digits, its duration a number, its loop clamp or loop, and its "
                       "tracks, events, and sync markers arrays");
    }
    if (tracks.items().size() > limits.maximumTracks ||
        events.items().size() + markers.items().size() > limits.maximumEvents) {
        return overLimit("a clip has more tracks, or events and sync markers, than its limits");
    }
    Clip clip{.skeleton = kSkeleton, .duration = *kDuration, .loop = static_cast<Loop>(*kLoop)};
    if (kBasis.has_value()) {
        clip.additive = static_cast<AdditiveBasis>(*kBasis);
    }
    // Each track is refused before its keys are read when they would take
    // the clip's past the limit.
    std::size_t keys = 0;
    for (const Value& each : tracks.items()) {
        RAWFRAME_TRY_ASSIGN(Track track, readTrack(each, limits, limits.maximumClipKeys - keys));
        keys += track.keys.size();
        clip.tracks.push_back(std::move(track));
    }
    for (const Value& each : events.items()) {
        const bool kLasts = hasMembers(each, {"event", "name", "time", "until", "relevance"});
        const std::optional<std::uint64_t> kEvent = kLasts || hasMembers(each, {"event", "name", "time", "relevance"})
                                                        ? bits64Of(each.find("event"))
                                                        : std::nullopt;
        const std::optional<double> kTime = kEvent.has_value() ? numberOf(each.find("time")) : std::nullopt;
        const std::optional<std::size_t> kRelevance =
            kEvent.has_value() ? placeOf(kRelevances, each.find("relevance")) : std::nullopt;
        const std::optional<double> kUntil = kLasts ? numberOf(each.find("until")) : std::nullopt;
        if (!kTime.has_value() || !kRelevance.has_value() || kUntil.has_value() != kLasts ||
            each.find("name")->kind() != Value::Kind::String) {
            return invalid("an event is its identity, a name, a time, its end where it lasts, and a relevance");
        }
        clip.events.push_back(ClipEvent{.event = *kEvent,
                                        .name = *each.find("name")->text(),
                                        .time = *kTime,
                                        .until = kUntil,
                                        .relevance = static_cast<Relevance>(*kRelevance)});
    }
    for (const Value& each : markers.items()) {
        const std::optional<double> kTime =
            hasMembers(each, {"name", "time"}) ? numberOf(each.find("time")) : std::nullopt;
        if (!kTime.has_value() || each.find("name")->kind() != Value::Kind::String) {
            return invalid("a sync marker is a name and a time");
        }
        clip.syncMarkers.push_back(SyncMarker{.name = *each.find("name")->text(), .time = *kTime});
    }
    // What the writer makes of it is the text, byte for byte, or the text
    // was not in the one form.
    RAWFRAME_TRY_ASSIGN(const std::string kWritten, writeClip(clip, limits));
    if (kWritten != text) {
        return invalid("a clip is not in its canonical form");
    }
    return clip;
}

} // namespace rawframe::animation
