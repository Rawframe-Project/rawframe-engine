#include "rawframe/animation/sample.h"

#include "rawframe/animation/errors.h"
#include "rawframe/base/elementary.h"
#include "rig.h"
#include "rotation.h"
#include "samples.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <tuple>

namespace rawframe::animation {

namespace {

std::unexpected<result::Error> unbound(std::string_view why) {
    return result::fail(
        result::ErrorClass::InvalidArgument, kAnimationDomain, code(AnimationError::BindingInvalid), why);
}

/// A time in [0, duration).
double wrapped(double time, double duration) noexcept {
    double made = std::fmod(time, duration);
    if (made < 0.0) {
        made += duration;
    }
    // A sliver below nought can round up to the duration itself.
    return made < duration ? made : 0.0;
}

/// From `from` into `to` at `at` in [0, 1], over `span` seconds, as the
/// channel turns or moves.
std::array<double, 4> between(Channel channel, const Key& from, const Key& to, double at, double span) {
    switch (from.interpolation) {
    case Interpolation::Step:
        return from.value;
    case Interpolation::Linear:
        break;
    case Interpolation::Cubic: {
        // Hermite, with the tangents per second scaled by the span (glTF's
        // CUBICSPLINE).
        const double kSquare = at * at;
        const double kCube = kSquare * at;
        const double kFromValue = (2.0 * kCube) - (3.0 * kSquare) + 1.0;
        const double kFromTangent = kCube - (2.0 * kSquare) + at;
        const double kToValue = (-2.0 * kCube) + (3.0 * kSquare);
        const double kToTangent = kCube - kSquare;
        std::array<double, 4> made{};
        for (std::size_t each = 0; each < widthOf(channel); ++each) {
            made[each] = (kFromValue * from.value[each]) + (kFromTangent * span * from.out[each]) +
                         (kToValue * to.value[each]) + (kToTangent * span * to.in[each]);
        }
        return made;
    }
    }
    if (channel == Channel::Rotation) {
        return slerp(from.value, to.value, at);
    }
    std::array<double, 4> made{};
    for (std::size_t each = 0; each < widthOf(channel); ++each) {
        made[each] = from.value[each] + ((to.value[each] - from.value[each]) * at);
    }
    return made;
}

/// A looping track's first key where the wrap arrives: moved by the
/// track's drift, if it has one.
Key arrival(const Track& track) {
    Key made = track.keys.front();
    if (!track.drift.has_value()) {
        return made;
    }
    if (track.channel == Channel::Rotation) {
        made.value = normalized(multiplied(*track.drift, made.value));
    } else {
        for (std::size_t each = 0; each < 3; ++each) {
            made.value[each] += (*track.drift)[each];
        }
    }
    return made;
}

/// `time` where the clip wraps or holds it.
double placed(const Clip& clip, double time) noexcept {
    time = std::isfinite(time) ? time : 0.0;
    return clip.loop == Loop::Loop ? wrapped(time, clip.duration) : std::clamp(time, 0.0, clip.duration);
}

/// The track at `time`, one `placed` gives. `place` is how many keys the track read
/// before had up to `time`, and becomes how many this one has: tracks of one clip
/// are mostly keyed alike.
std::array<double, 4> sampledAt(const Clip& clip, const Track& track, double time, std::size_t& place) {
    const double kDuration = clip.duration;
    const std::vector<Key>& keys = track.keys;
    const Key& first = keys.front();
    const Key& last = keys.back();
    // The key at or before `time`.
    if (place == 0 || place >= keys.size() || !(keys[place - 1].time <= time) || !(time < keys[place].time)) {
        place = static_cast<std::size_t>(std::ranges::upper_bound(keys, time, {}, &Key::time) - keys.begin());
    }
    const auto kAfter = keys.begin() + static_cast<std::ptrdiff_t>(place);
    std::array<double, 4> made{};
    if ((keys.size() == 1 && !track.drift.has_value()) ||
        (clip.loop == Loop::Clamp && (kAfter == keys.begin() || kAfter == keys.end()))) {
        made = kAfter == keys.begin() ? first.value : (kAfter - 1)->value;
    } else if (kAfter == keys.end()) {
        // Across the wrap, from the last key to the first where the wrap
        // arrives.
        const double kSpan = kDuration - last.time + first.time;
        made = between(track.channel, last, arrival(track), (time - last.time) / kSpan, kSpan);
    } else if (kAfter == keys.begin()) {
        // Before the first key, still on the way from the last: where the
        // previous period's wrap was going, the first key as it is.
        const double kSpan = kDuration - last.time + first.time;
        Key from = last;
        if (track.drift.has_value()) {
            // The last key a period earlier, so the segment ends on the
            // first key as it is.
            if (track.channel == Channel::Rotation) {
                from.value = normalized(multiplied(inverted(*track.drift), from.value));
            } else {
                for (std::size_t each = 0; each < 3; ++each) {
                    from.value[each] -= (*track.drift)[each];
                }
            }
        }
        made = between(track.channel, from, first, (time + kDuration - last.time) / kSpan, kSpan);
    } else {
        const Key& from = *(kAfter - 1);
        const double kSpan = kAfter->time - from.time;
        made = between(track.channel, from, *kAfter, (time - from.time) / kSpan, kSpan);
    }
    return track.channel == Channel::Rotation ? normalized(made) : made;
}

/// Whether a bone's track steps from one value to another somewhere.
bool steps(const Track& track) {
    return !track.property.has_value() && std::ranges::contains(track.keys, Interpolation::Step, &Key::interpolation) &&
           (track.drift.has_value() || !std::ranges::all_of(track.keys, [&track](const Key& key) {
                return key.value == track.keys.front().value;
            }));
}

/// Whether all a track comes to, on its keys and between them, is a number in single
/// precision, as a pose has it. Of a track with samples the library asks it.
bool single(const Track& track, double duration) {
    // A curve adds two keys and their tangents over the time between them at the most.
    constexpr double kMost = std::numeric_limits<float>::max() / 8.0;
    return std::ranges::all_of(track.keys, [&](const Key& key) {
        for (std::size_t each = 0; each < widthOf(track.channel); ++each) {
            const double kDrift = track.drift.has_value() ? std::abs((*track.drift)[each]) : 0.0;
            if (!(std::abs(key.value[each]) + kDrift +
                      (duration * (std::abs(key.in[each]) + std::abs(key.out[each]))) <=
                  kMost)) {
                return false;
            }
        }
        return true;
    });
}

std::unexpected<result::Error> pastSingle() {
    return unbound("a clip's bones have places and turns that single precision holds");
}

/// The farthest a bone turns from one sample to the next. The straight way between two
/// turns this far apart leaves their arc by 0.005 degrees: a tenth of a millimeter, a
/// meter from the joint.
constexpr double kTurn = 16 * std::numbers::pi / 180;
/// The most samples a second, and what a curve is given at the least.
constexpr int kMostRate = 240;
constexpr int kCurvedRate = 120;
/// How near a sample a key is to lie, in seconds.
constexpr double kOnSample = 1e-4;
/// The most samples of all the clip's bones together, which compressing takes some seconds
/// for: a hundred bones at 30 a second for eleven minutes. A clip past it, such as one of
/// two keys a year apart, has fewer a second instead.
constexpr double kMostSamples = 1U << 21U;

/// How far compressing may move a point this far from a bone, through all the bones above
/// it, in meters both: the tip of what a hand holds, and no more than is lost between two
/// samples.
constexpr float kPrecision = 0.0001F;
constexpr float kReach = 1.0F;

/// When a clip is sampled: `rate` times a second from its beginning, and at its end.
std::vector<double> sampleTimes(const Clip& clip, double rate) {
    const double kWhole = clip.duration * rate;
    const double kNear = std::round(kWhole);
    // As the library counts them.
    const double kSteps = std::abs(kWhole - kNear) <= kNear * 0x1p-22 ? kNear : std::ceil(kWhole);
    std::vector<double> times;
    for (double step = 0; step < std::max(kSteps, 1.0); ++step) {
        times.push_back(step / rate);
    }
    times.push_back(clip.duration);
    return times;
}

/// A bone's track at each of `times`, the last of which is the clip's end.
std::vector<std::array<double, 4>> valuesAt(const Clip& clip, const Track& track, std::span<const double> times) {
    std::vector<std::array<double, 4>> made;
    made.reserve(times.size());
    std::size_t place = 0;
    for (const double kTime : times.first(times.size() - 1)) {
        made.push_back(sampledAt(clip, track, kTime, place));
    }
    made.push_back(sampleTrackAtEnd(clip, track));
    return made;
}

/// Whether the library plays the track, which takes samples of it.
bool sampled(const Track& track) {
    return !track.property.has_value() && !steps(track);
}

/// How often a second the clip's bones, `bones` of them, are sampled.
double rateOf(const Clip& clip, std::size_t bones) {
    const double kMost = std::min<double>(kMostRate, kMostSamples / static_cast<double>(bones + 1) / clip.duration);
    std::vector<double> keyed;
    bool curved = false;
    for (const Track& track : clip.tracks) {
        for (const Key& key : sampled(track) ? std::span{track.keys} : std::span<const Key>{}) {
            keyed.push_back(key.time);
            curved = curved || (key.interpolation == Interpolation::Cubic && track.keys.size() > 1);
        }
    }
    std::ranges::sort(keyed);
    const auto kRepeated = std::ranges::unique(keyed);
    keyed.erase(kRepeated.begin(), kRepeated.end());
    int rate = 1;
    while (rate < kMostRate && !std::ranges::all_of(
                                   keyed,
                                   [rate](double time) {
                                       return std::abs((time * rate) - std::round(time * rate)) <= kOnSample * rate;
                                   })) {
        ++rate;
    }
    if (rate == kMostRate || rate > kMost) {
        // Keys on no even rate, or too many samples: as fine as may be.
        return kMost;
    }
    double most = 0;
    const std::vector<double> kTimes = sampleTimes(clip, rate);
    for (const Track& track : clip.tracks) {
        if (!sampled(track) || track.channel != Channel::Rotation) {
            continue;
        }
        const std::vector<std::array<double, 4>> kTurned = valuesAt(clip, track, kTimes);
        for (std::size_t at = 1; at < kTurned.size(); ++at) {
            double along = 0;
            double apart = 0;
            for (std::size_t each = 0; each < 4; ++each) {
                along += (kTurned[at][each] + kTurned[at - 1][each]) * (kTurned[at][each] + kTurned[at - 1][each]);
                apart += (kTurned[at][each] - kTurned[at - 1][each]) * (kTurned[at][each] - kTurned[at - 1][each]);
            }
            // The turn between two unit rotations, by the nearer of their signs.
            most = std::max(most, 4 * base::atan(std::sqrt(std::min(along, apart) / std::max(along, apart))));
        }
    }
    int times = std::max(1, static_cast<int>(std::ceil(most / kTurn)));
    if (curved) {
        times = std::max(times, (kCurvedRate + rate - 1) / rate);
    }
    while (times > 1 && rate * times > kMost) {
        --times;
    }
    return rate * times;
}

} // namespace

Transform composed(const Transform& a, const Transform& b) noexcept {
    const std::array<double, 3> kMoved = rotated(a.rotation, b.translation);
    return Transform{
        .translation = {a.translation[0] + kMoved[0], a.translation[1] + kMoved[1], a.translation[2] + kMoved[2]},
        .rotation = normalized(multiplied(a.rotation, b.rotation))};
}

result::Result<std::vector<BoneIndex>> bonesOf(const Clip& clip, const Skeleton& skeleton, base::Bits128 skeletonId) {
    if (clip.skeleton.has_value() && *clip.skeleton != skeletonId) {
        return unbound("a clip binds to the skeleton it names");
    }
    std::vector<std::tuple<base::Bits128, std::uint32_t>> targets;
    for (std::size_t at = 0; at < skeleton.bones.size(); ++at) {
        targets.emplace_back(skeleton.bones[at].target, static_cast<std::uint32_t>(at));
    }
    std::ranges::sort(targets);
    std::vector<BoneIndex> bones;
    bones.reserve(clip.tracks.size());
    for (const Track& track : clip.tracks) {
        if (track.property.has_value()) {
            // Not a bone's: no bone of any skeleton.
            bones.push_back(BoneIndex{UINT32_MAX});
            continue;
        }
        const auto kFound = std::ranges::lower_bound(targets, track.bone, {}, [](const auto& target) {
            return std::get<0>(target);
        });
        if (kFound == targets.end() || std::get<0>(*kFound) != track.bone) {
            return unbound("a clip animates only bones its skeleton has");
        }
        if (track.drift.has_value() && std::get<1>(*kFound) != 0) {
            return unbound("only the skeleton's root drifts");
        }
        if (steps(track) && !single(track, clip.duration)) {
            return pastSingle();
        }
        bones.push_back(BoneIndex{std::get<1>(*kFound)});
    }
    return bones;
}

Clip playedFromKeys(const Clip& clip, std::vector<BoneIndex>& bones) {
    Clip kept{.skeleton = clip.skeleton,
              .duration = clip.duration,
              .loop = clip.loop,
              .additive = clip.additive,
              .tracks = {},
              .events = clip.events,
              .syncMarkers = clip.syncMarkers};
    std::vector<BoneIndex> keptBones;
    for (std::size_t at = 0; at < clip.tracks.size(); ++at) {
        if (!sampled(clip.tracks[at]) || bones[at].value == 0) {
            kept.tracks.push_back(clip.tracks[at]);
            keptBones.push_back(bones[at]);
        }
    }
    bones = std::move(keptBones);
    return kept;
}

result::Result<std::shared_ptr<const ClipSamples>>
samplesOf(const Clip& clip, std::span<const BoneIndex> bones, const Pose& rest) {
    const double kRate = rateOf(clip, rest.size());
    const std::vector<double> kTimes = sampleTimes(clip, kRate);
    std::vector<float> times;
    for (const double kTime : kTimes) {
        times.push_back(static_cast<float>(kTime));
    }
    std::vector<std::vector<float>> values(clip.tracks.size());
    std::vector<maniBoneTrackSource> tracks;
    std::vector<std::optional<std::size_t>> tracked(rest.size());
    for (std::size_t at = 0; at < clip.tracks.size(); ++at) {
        const Track& track = clip.tracks[at];
        if (!sampled(track)) {
            continue;
        }
        const std::uint32_t kBone = bones[at].value;
        if (!tracked[kBone].has_value()) {
            tracked[kBone] = tracks.size();
            tracks.push_back(
                {.bone = Posing::rig(rest)->places[kBone], .translation = {}, .rotation = {}, .scale = {}});
        }
        const Transform kRest = rest.bone(kBone);
        for (std::array<double, 4> value : valuesAt(clip, track, kTimes)) {
            if (clip.additive.has_value()) {
                // Its values are differences. The library takes poses, and the rest out of
                // them.
                if (track.channel == Channel::Rotation) {
                    value = multiplied(kRest.rotation, value);
                }
                for (std::size_t axis = 0; axis < 3 && track.channel != Channel::Rotation; ++axis) {
                    value[axis] = track.channel == Channel::Scale ? value[axis] * kRest.scale[axis]
                                                                  : value[axis] + kRest.translation[axis];
                }
            }
            for (std::size_t each = 0; each < widthOf(track.channel); ++each) {
                values[at].push_back(static_cast<float>(value[each]));
            }
        }
        const maniChannelSource kChannel{.times = times.data(),
                                         .values = values[at].data(),
                                         .keyCount = static_cast<std::uint32_t>(times.size()),
                                         .interpolation = maniInterpolationLinear};
        maniBoneTrackSource& bone = tracks[*tracked[kBone]];
        (track.channel == Channel::Rotation ? bone.rotation
         : track.channel == Channel::Scale  ? bone.scale
                                            : bone.translation) = kChannel;
    }
    const Builder kBuilder = builderOf();
    maniClipSource source{};
    source.skeleton = &Posing::rig(rest)->skeleton;
    source.boneTracks = tracks.data();
    source.boneTrackCount = static_cast<std::uint32_t>(tracks.size());
    source.loop = clip.loop == Loop::Loop ? maniLoopRepeat : maniLoopClamp;
    source.sampleRate = static_cast<float>(kRate);
    source.duration = static_cast<float>(clip.duration);
    source.additive = clip.additive.has_value() ? maniAdditiveRest : maniAdditiveNone;
    if (kBuilder == nullptr || maniBuildClip(kBuilder.get(), &source).result != mani_success) {
        return pastSingle();
    }
    const std::optional<Bytes> kWhole = built(kBuilder);
    maniClip whole{};
    if (!kWhole.has_value() || maniOpenClip(kWhole->data(), kWhole->size(), &whole).result != mani_success) {
        return pastSingle();
    }
    maniCompressOptions options = maniDefaultCompressOptions();
    options.precision = kPrecision;
    options.shellDistance = kReach;
    if (maniCompressClip(kBuilder.get(), &whole, source.skeleton, &options, nullptr) != mani_success) {
        return pastSingle();
    }
    auto samples = std::make_shared<ClipSamples>();
    std::optional<Bytes> file = built(kBuilder);
    if (!file.has_value()) {
        return pastSingle();
    }
    samples->file = std::move(*file);
    if (maniOpenClip(samples->file.data(), samples->file.size(), &samples->clip).result != mani_success) {
        return pastSingle();
    }
    return std::shared_ptr<const ClipSamples>{std::move(samples)};
}

bool matches(const ClipSamples& samples, const Clip& clip) noexcept {
    return maniClip_GetDuration(&samples.clip) == static_cast<float>(clip.duration) &&
           maniClip_GetLoopPolicy(&samples.clip) == (clip.loop == Loop::Loop ? maniLoopRepeat : maniLoopClamp) &&
           maniClip_GetAdditiveBasis(&samples.clip) ==
               (clip.additive.has_value() ? maniAdditiveRest : maniAdditiveNone);
}

result::Result<BoundClip> BoundClip::bind(std::shared_ptr<const Clip> clip,
                                          const Skeleton& skeleton,
                                          base::Bits128 skeletonId,
                                          const Pose& rest,
                                          std::shared_ptr<const ClipSamples> samples) {
    RAWFRAME_TRY_ASSIGN(std::vector<BoneIndex> bones, bonesOf(*clip, skeleton, skeletonId));
    BoundClip made;
    // None for a clip of nothing but properties and events.
    if (rest.size() != 0) {
        if (samples == nullptr) {
            RAWFRAME_TRY_ASSIGN(samples, samplesOf(*clip, bones, rest));
        } else if (maniClip_GetSkeletonIdentity(&samples->clip) !=
                       maniSkeleton_GetIdentity(&Posing::rig(rest)->skeleton) ||
                   !matches(*samples, *clip)) {
            return unbound("a cooked clip was made for another skeleton, or for this one before it changed: cook the "
                           "game again");
        } else if (samples->clip.skeletonBoneCount != rest.size()) {
            // The file says it beside the identity, and no cook writes two that disagree.
            return unbound("a cooked clip's samples are of as many bones as its skeleton");
        }
        made.samples_ = std::move(samples);
    }
    made.clip_ = std::make_shared<const Clip>(playedFromKeys(*clip, bones));
    made.bones_ = std::make_shared<const std::vector<BoneIndex>>(std::move(bones));
    std::vector<std::size_t> stepped;
    for (std::size_t at = 0; at < made.clip_->tracks.size(); ++at) {
        if (steps(made.clip_->tracks[at])) {
            stepped.push_back(at);
        }
    }
    if (!stepped.empty()) {
        made.steps_ = std::make_shared<const std::vector<std::size_t>>(std::move(stepped));
    }
    return made;
}

void BoundClip::sample(double time, Pose& pose, std::span<const std::uint32_t> only) const {
    if (samples_ == nullptr) {
        return;
    }
    const maniSkeleton* const kSkeleton = &Posing::rig(pose)->skeleton;
    maniPose* const kPose = Posing::theirs(pose);
    auto at = static_cast<float>(placed(*clip_, time));
    if (clip_->loop == Loop::Loop) {
        // Single precision may round up to the end, which is the beginning again.
        at = std::min(at, std::nextafter(static_cast<float>(clip_->duration), 0.0F));
    }
    const bool kAll = only.empty() || clip_->additive.has_value();
    if (kAll) {
        must(maniClip_Sample(&samples_->clip, kSkeleton, at, kPose));
    } else {
        must(maniPose_SetRest(kPose, kSkeleton));
        must(maniClip_SampleBones(
            &samples_->clip, kSkeleton, at, only.data(), static_cast<std::uint32_t>(only.size()), kPose));
    }
    if (steps_ == nullptr) {
        return;
    }
    const double kTime = placed(*clip_, time);
    std::size_t place = 0;
    for (const std::size_t kStep : *steps_) {
        const Track& track = clip_->tracks[kStep];
        const std::size_t kBone = (*bones_)[kStep].value;
        if (!kAll && !std::ranges::binary_search(only, Posing::rig(pose)->places[kBone])) {
            continue;
        }
        // An additive clip's values are the differences the library has.
        const std::array<double, 4> kValue = sampledAt(*clip_, track, kTime, place);
        Transform bone = pose.bone(kBone);
        if (track.channel == Channel::Rotation) {
            bone.rotation = kValue;
        } else {
            std::array<double, 3>& moved = track.channel == Channel::Scale ? bone.scale : bone.translation;
            moved = {kValue[0], kValue[1], kValue[2]};
        }
        pose.set(kBone, bone);
    }
}

std::array<double, 4> sampleTrack(const Clip& clip, const Track& track, double time) {
    std::size_t place = 0;
    return sampledAt(clip, track, placed(clip, time), place);
}

std::array<double, 4> sampleTrackAtEnd(const Clip& clip, const Track& track) {
    if (clip.loop == Loop::Clamp) {
        return sampleTrack(clip, track, clip.duration);
    }
    return arrival(track).value;
}

Advance advance(
    const Clip& clip, double time, double delta, std::vector<EventCrossing>& crossed, std::size_t maximumCrossings) {
    const double kDuration = clip.duration;
    const std::vector<ClipEvent>& events = clip.events;
    time = std::isfinite(time) ? time : 0.0;
    delta = std::isfinite(delta) ? delta : 0.0;
    Advance made;
    std::size_t reported = 0;
    const auto kReport = [&](std::size_t event, bool reverse) {
        if (reported == maximumCrossings) {
            made.overflowed = true;
            return;
        }
        crossed.push_back(EventCrossing{.event = event, .reverse = reverse});
        ++reported;
    };
    // Each event of one period whose moment, `base` on, is in the window:
    // forwards (from, to] in written order, backwards [to, from) latest
    // first, events of one time still in written order.
    const auto kPeriod = [&](double base, double from, double to, bool reverse) {
        if (!reverse) {
            for (std::size_t at = 0; at < events.size() && !made.overflowed; ++at) {
                const double kMoment = base + events[at].time;
                if (kMoment > from && kMoment <= to) {
                    kReport(at, false);
                }
            }
            return;
        }
        for (std::size_t end = events.size(); end > 0 && !made.overflowed;) {
            std::size_t start = end - 1;
            while (start > 0 && events[start - 1].time == events[end - 1].time) {
                --start;
            }
            const double kMoment = base + events[start].time;
            for (std::size_t at = start; at < end && kMoment >= to && kMoment < from && !made.overflowed; ++at) {
                kReport(at, true);
            }
            end = start;
        }
    };
    if (clip.loop == Loop::Clamp) {
        const double kFrom = std::clamp(time, 0.0, kDuration);
        const double kTo = std::clamp(kFrom + delta, 0.0, kDuration);
        if (kTo != kFrom) {
            kPeriod(0.0, kFrom, kTo, kTo < kFrom);
        }
        made.time = kTo;
        return made;
    }
    // Looping: the window in unwrapped time, one period of the clip at a
    // time. Every whole period crosses every event, so a long advance stops
    // at the limit long before it runs out of periods.
    const double kFrom = wrapped(time, kDuration);
    const double kTo = kFrom + delta;
    if (!events.empty() && delta > 0.0) {
        for (double period = 0.0; period * kDuration <= kTo && !made.overflowed; period += 1.0) {
            kPeriod(period * kDuration, kFrom, kTo, false);
        }
    } else if (!events.empty() && delta < 0.0) {
        for (double period = 0.0; (period + 1.0) * kDuration > kTo && !made.overflowed; period -= 1.0) {
            kPeriod(period * kDuration, kFrom, kTo, true);
        }
    }
    made.time = wrapped(kTo, kDuration);
    return made;
}

} // namespace rawframe::animation
