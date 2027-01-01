// Evaluation: keys interpolated as their kind says, rotations turned by a
// slerp that is the same bits on every machine, clips bound only to their
// skeleton, and events fired exactly once per crossing.

#include "rawframe/animation/errors.h"
#include "rawframe/animation/sample.h"
#include "rawframe/base/sha256.h"
#include "rawframe/test/test.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <memory>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

using namespace rawframe;
using namespace rawframe::animation;

namespace {

bool refusedWith(const auto& outcome, AnimationError error) {
    return !outcome.has_value() && outcome.error().domain() == kAnimationDomain &&
           outcome.error().code() == code(error);
}

bool near(double a, double b, double tolerance = 1e-12) {
    return std::abs(a - b) <= tolerance;
}

constexpr base::Bits128 kSkeletonId{7, 7};
constexpr base::Bits128 kRoot{1, 1};
constexpr base::Bits128 kArm{1, 2};

Skeleton rig() {
    return Skeleton{
        .bones = {Bone{.target = kRoot, .name = "root", .parent = std::nullopt, .bind = {}},
                  Bone{.target = kArm, .name = "arm", .parent = BoneIndex{0}, .bind = {.translation = {1, 0, 0}}}}};
}

/// About z by `angle` radians.
std::array<double, 4> aboutZ(double angle) {
    return {0.0, 0.0, std::sin(angle / 2.0), std::cos(angle / 2.0)};
}

Track moving(std::vector<Key> keys) {
    return Track{.bone = kRoot, .channel = Channel::Translation, .keys = std::move(keys)};
}

Clip clipOf(Loop loop, std::vector<Track> tracks, std::vector<ClipEvent> events = {}) {
    return Clip{.skeleton = kSkeletonId,
                .duration = 2.0,
                .loop = loop,
                .tracks = std::move(tracks),
                .events = std::move(events),
                .syncMarkers = {}};
}

double yAt(const Clip& clip, double time) {
    return sampleTrack(clip, clip.tracks[0], time)[1];
}

} // namespace

RAWFRAME_TEST(KeysInterpolateAsTheirKindSays) {
    const Clip kClamped =
        clipOf(Loop::Clamp,
               {moving({Key{.time = 0.5, .value = {0, 1, 0, 0}},
                        Key{.time = 1.0, .value = {0, 3, 0, 0}, .interpolation = Interpolation::Step},
                        Key{.time = 1.5, .value = {0, 5, 0, 0}, .interpolation = Interpolation::Cubic},
                        Key{.time = 2.0, .value = {0, 9, 0, 0}, .interpolation = Interpolation::Cubic}})});
    RAWFRAME_EXPECT(yAt(kClamped, 0.0) == 1.0);
    RAWFRAME_EXPECT(yAt(kClamped, 0.75) == 2.0);
    RAWFRAME_EXPECT(yAt(kClamped, 1.0) == 3.0);
    RAWFRAME_EXPECT(yAt(kClamped, 1.25) == 3.0);
    // No tangents: smoothstep, a quarter of the way is 5 + 4 * 5/32.
    RAWFRAME_EXPECT(yAt(kClamped, 1.625) == 5.625);
    RAWFRAME_EXPECT(yAt(kClamped, 2.0) == 9.0);
    RAWFRAME_EXPECT(yAt(kClamped, 7.0) == 9.0);
    RAWFRAME_EXPECT(yAt(kClamped, -1.0) == 1.0);
    // Tangents per second, scaled by the span: a rise of 2 per second over
    // half a second is 1 by the midpoint's derivative terms.
    const Clip kTangent = clipOf(Loop::Clamp,
                                 {moving({Key{.time = 0.0, .interpolation = Interpolation::Cubic, .out = {0, 2, 0, 0}},
                                          Key{.time = 0.5, .interpolation = Interpolation::Step, .in = {}}})});
    RAWFRAME_EXPECT(near(yAt(kTangent, 0.25), 0.125));
    // Looping, the last key eases into the first across the wrap.
    const Clip kLooped = clipOf(
        Loop::Loop, {moving({Key{.time = 0.5, .value = {0, 2, 0, 0}}, Key{.time = 1.5, .value = {0, 4, 0, 0}}})});
    RAWFRAME_EXPECT(yAt(kLooped, 1.0) == 3.0);
    RAWFRAME_EXPECT(yAt(kLooped, 1.75) == 3.5);
    RAWFRAME_EXPECT(yAt(kLooped, 0.0) == 3.0);
    RAWFRAME_EXPECT(yAt(kLooped, 0.25) == 2.5);
    RAWFRAME_EXPECT(yAt(kLooped, 2.25) == 2.5);
    RAWFRAME_EXPECT(yAt(kLooped, -1.75) == 2.5);
}

RAWFRAME_TEST(ADriftCarriesTheWrapOnward) {
    // Two meters up a period: the wrap runs from the last key to the first
    // moved by it, and the time before the first key comes from the last
    // key a period back.
    Clip climbing = clipOf(
        Loop::Loop, {moving({Key{.time = 0.5, .value = {0, 2, 0, 0}}, Key{.time = 1.5, .value = {0, 4, 0, 0}}})});
    climbing.tracks[0].drift = std::array<double, 4>{0, 4, 0, 0};
    RAWFRAME_EXPECT(yAt(climbing, 1.0) == 3.0);
    RAWFRAME_EXPECT(yAt(climbing, 1.75) == 4.5);
    RAWFRAME_EXPECT(yAt(climbing, 0.25) == 1.5);
    RAWFRAME_EXPECT(sampleTrackAtEnd(climbing, climbing.tracks[0])[1] == 6.0);
    // Undrifted, the end is the start again.
    Clip still = climbing;
    still.tracks[0].drift.reset();
    RAWFRAME_EXPECT(sampleTrackAtEnd(still, still.tracks[0])[1] == 2.0);
    // One key drifts across the whole period.
    Clip strolling = clipOf(Loop::Loop, {moving({Key{.time = 0.0, .value = {0, 0, 0, 0}}})});
    strolling.tracks[0].drift = std::array<double, 4>{0, 2, 0, 0};
    RAWFRAME_EXPECT(yAt(strolling, 1.0) == 1.0 && sampleTrackAtEnd(strolling, strolling.tracks[0])[1] == 2.0);
    // A turn drifts onto the first key.
    Clip turning =
        clipOf(Loop::Loop,
               {Track{.bone = kRoot, .channel = Channel::Rotation, .keys = {Key{.time = 0.0, .value = aboutZ(0)}}}});
    turning.tracks[0].drift = aboutZ(std::numbers::pi / 2.0);
    const std::array<double, 4> kHalfway = sampleTrack(turning, turning.tracks[0], 1.0);
    RAWFRAME_EXPECT(near(kHalfway[2], aboutZ(std::numbers::pi / 4.0)[2]) &&
                    near(kHalfway[3], aboutZ(std::numbers::pi / 4.0)[3]));
    // Only the root drifts.
    Clip reaching = strolling;
    reaching.tracks[0].bone = kArm;
    RAWFRAME_EXPECT(
        refusedWith(BoundClip::bind(std::make_shared<const Clip>(reaching), rig(), kSkeletonId, *bindPose(rig())),
                    AnimationError::BindingInvalid));
    RAWFRAME_EXPECT(
        BoundClip::bind(std::make_shared<const Clip>(strolling), rig(), kSkeletonId, *bindPose(rig())).has_value());
}

RAWFRAME_TEST(RotationsTurnBySlerpAlongTheShorterArc) {
    const auto kTurned = [](std::array<double, 4> to, double at) {
        const Clip kClip =
            clipOf(Loop::Clamp,
                   {Track{.bone = kRoot,
                          .channel = Channel::Rotation,
                          .keys = {Key{.time = 0.0, .value = aboutZ(0.0)}, Key{.time = 1.0, .value = to}}}});
        return sampleTrack(kClip, kClip.tracks[0], at);
    };
    // A constant rate of turn, where lerping components would bunch up.
    for (const double kAngle : {0.001, 0.5, std::numbers::pi / 2.0, 3.0}) {
        for (const double kAt : {0.0, 0.1, 0.25, 0.5, 0.9, 1.0}) {
            const std::array<double, 4> kMade = kTurned(aboutZ(kAngle), kAt);
            const std::array<double, 4> kWanted = aboutZ(kAngle * kAt);
            for (std::size_t each = 0; each < 4; ++each) {
                RAWFRAME_EXPECT(near(kMade[each], kWanted[each], 1e-14));
            }
        }
    }
    // -q is q: the negated end still turns the short way, and lands on q.
    const std::array<double, 4> kFar = aboutZ(1.0);
    const std::array<double, 4> kNegated{-kFar[0], -kFar[1], -kFar[2], -kFar[3]};
    const std::array<double, 4> kHalfway = kTurned(kNegated, 0.5);
    RAWFRAME_EXPECT(near(kHalfway[2], aboutZ(0.5)[2], 1e-14) && near(kHalfway[3], aboutZ(0.5)[3], 1e-14));
}

RAWFRAME_TEST(EvaluationIsTheSameBitsEverywhere) {
    // Poses along a looping clip of every interpolation, hashed bit for
    // bit: a machine or compiler that turns or eases differently moves it.
    const double kHalf = std::sqrt(0.5);
    const Clip kClip = clipOf(
        Loop::Loop,
        {moving(
             {Key{.time = 0.0, .value = {0, 1, 0, 0}, .interpolation = Interpolation::Cubic, .out = {1, 0, 2, 0}},
              Key{.time = 0.7, .value = {0.5, 1.5, -1, 0}, .interpolation = Interpolation::Cubic, .in = {0, 1, 0, 0}},
              Key{.time = 1.3, .value = {0, 2, 0, 0}}}),
         Track{.bone = kArm,
               .channel = Channel::Rotation,
               .keys = {Key{.time = 0.25, .value = {0, 0, 0, 1}},
                        Key{.time = 1.0, .value = {kHalf, 0, 0, kHalf}},
                        Key{.time = 1.5, .value = {0, 0.6, 0, 0.8}}}}});
    const auto kBound = BoundClip::bind(std::make_shared<const Clip>(kClip), rig(), kSkeletonId, *bindPose(rig()));
    RAWFRAME_EXPECT(kBound.has_value());
    if (!kBound.has_value()) {
        return;
    }
    base::Sha256 digest;
    Pose pose = *bindPose(rig());
    for (int step = 0; step < 240; ++step) {
        kBound->sample(step / 60.0, pose);
        for (std::size_t bone = 0; bone < pose.size(); ++bone) {
            const Transform kBone = pose.bone(bone);
            for (const std::span<const double> kNumbers : {std::span<const double>{kBone.translation},
                                                           std::span<const double>{kBone.rotation},
                                                           std::span<const double>{kBone.scale}}) {
                for (const double kNumber : kNumbers) {
                    const auto kBits = std::bit_cast<std::array<std::byte, 8>>(kNumber);
                    digest.update(kBits);
                }
            }
        }
    }
    const base::Sha256Digest kDigest = digest.finish();
    std::string hex;
    for (const std::byte kByte : kDigest) {
        hex.push_back("0123456789abcdef"[std::to_integer<std::size_t>(kByte) >> 4U]);
        hex.push_back("0123456789abcdef"[std::to_integer<std::size_t>(kByte) & 0xFU]);
    }
    constexpr std::string_view kPinned = "b0a81b481b7f8523af4e80ac9551e4a89ac77452e92f8391e778466fa733e5de";
    if (hex != kPinned) {
        std::fprintf(stderr, "pose digest %s\n", hex.c_str());
    }
    RAWFRAME_EXPECT(hex == kPinned);
}

RAWFRAME_TEST(ABoneThatStepsIsNeverOnTheWay) {
    // A hand that flips, and comes back at the wrap, at no even rate's time.
    constexpr double kPi = 3.14159265358979323846;
    Clip clip = clipOf(Loop::Loop,
                       {Track{.bone = kArm,
                              .channel = Channel::Rotation,
                              .keys = {Key{.time = 0.0, .value = aboutZ(0), .interpolation = Interpolation::Step},
                                       Key{.time = 0.503, .value = aboutZ(kPi), .interpolation = Interpolation::Step}}},
                        Track{.bone = kArm,
                              .channel = Channel::Translation,
                              .keys = {Key{.time = 0.0, .value = {1, 0, 0, 0}},
                                       Key{.time = 1.0, .value = {1, 1, 0, 0}},
                                       Key{.time = 2.0, .value = {1, 0, 0, 0}}}}});
    const auto kHas = [&clip](double time, double angle, std::span<const std::uint32_t> only = {}) {
        const auto kBound = BoundClip::bind(std::make_shared<const Clip>(clip), rig(), kSkeletonId, *bindPose(rig()));
        Pose pose = *bindPose(rig());
        kBound->sample(time, pose, only);
        const Transform kSeen = pose.bone(1);
        return near(kSeen.rotation[2], aboutZ(angle)[2], 1e-6) && near(kSeen.rotation[3], aboutZ(angle)[3], 1e-6) &&
               (!only.empty() || near(kSeen.translation[1], 1 - std::abs(1 - std::fmod(time, 2.0)), 1e-3));
    };
    RAWFRAME_EXPECT(kHas(0.5029, 0) && kHas(0.503, kPi) && kHas(1.9999, kPi) && kHas(2.0, 0));
    constexpr std::array<std::uint32_t, 1> kOnlyRoot{0};
    constexpr std::array<std::uint32_t, 1> kOnlyArm{1};
    RAWFRAME_EXPECT(kHas(1.0, kPi, kOnlyArm) && kHas(1.0, 0, kOnlyRoot));
    // Of an additive clip, as a difference.
    clip.additive = AdditiveBasis::Bind;
    RAWFRAME_EXPECT(kHas(0.5029, 0) && kHas(0.503, kPi));
}

RAWFRAME_TEST(AClipPastSinglePrecisionDoesNotBind) {
    // Whether it has samples or is played from its keys, which step.
    for (const Interpolation kKind : {Interpolation::Linear, Interpolation::Step, Interpolation::Cubic}) {
        for (const Channel kChannel : {Channel::Translation, Channel::Scale}) {
            const auto kBinds = [&](double far, double steep) {
                const Clip kClip = clipOf(
                    Loop::Loop,
                    {Track{.bone = kArm,
                           .channel = kChannel,
                           .keys = {Key{.time = 0.0, .value = {1, 1, 1, 0}, .interpolation = Interpolation::Step},
                                    Key{.time = 0.5, .value = {far, 1, 1, 0}, .interpolation = kKind, .out = {steep}},
                                    Key{.time = 1.0, .value = {2, 1, 1, 0}, .interpolation = kKind}}}});
                return BoundClip::bind(std::make_shared<const Clip>(kClip), rig(), kSkeletonId, *bindPose(rig()));
            };
            RAWFRAME_EXPECT(kBinds(3, 0).has_value());
            RAWFRAME_EXPECT(refusedWith(kBinds(1e39, 0), AnimationError::BindingInvalid));
            RAWFRAME_EXPECT(kKind != Interpolation::Cubic ||
                            refusedWith(kBinds(3, 1e41), AnimationError::BindingInvalid));
        }
    }
    const Clip kSampled =
        clipOf(Loop::Loop,
               {Track{.bone = kArm,
                      .channel = Channel::Translation,
                      .keys = {Key{.time = 0.0, .value = {1, 1, 1, 0}}, Key{.time = 0.5, .value = {1e39, 1, 1, 0}}}}});
    RAWFRAME_EXPECT(
        refusedWith(BoundClip::bind(std::make_shared<const Clip>(kSampled), rig(), kSkeletonId, *bindPose(rig())),
                    AnimationError::BindingInvalid));
}

RAWFRAME_TEST(AClipBindsOnlyToItsSkeleton) {
    const Clip kClip =
        clipOf(Loop::Clamp,
               {Track{.bone = kArm, .channel = Channel::Scale, .keys = {Key{.time = 0.0, .value = {2, 2, 2, 0}}}}});
    const auto kClipped = std::make_shared<const Clip>(kClip);
    RAWFRAME_EXPECT(refusedWith(BoundClip::bind(kClipped, rig(), base::Bits128{7, 8}, *bindPose(rig())),
                                AnimationError::BindingInvalid));
    Skeleton armless = rig();
    armless.bones.pop_back();
    RAWFRAME_EXPECT(refusedWith(BoundClip::bind(kClipped, armless, kSkeletonId, *bindPose(armless)),
                                AnimationError::BindingInvalid));
    const auto kBound = BoundClip::bind(kClipped, rig(), kSkeletonId, *bindPose(rig()));
    RAWFRAME_EXPECT(kBound.has_value());
    if (!kBound.has_value()) {
        return;
    }
    // Only what the clip animates changes.
    Pose pose = *bindPose(rig());
    kBound->sample(0.5, pose);
    RAWFRAME_EXPECT(pose.bone(1).scale == (std::array<double, 3>{2, 2, 2}));
    RAWFRAME_EXPECT(pose.bone(1).translation == bindPose(rig())->bone(1).translation);
    RAWFRAME_EXPECT(pose.bone(0) == bindPose(rig())->bone(0));
}

RAWFRAME_TEST(EventsFireOncePerCrossing) {
    const std::vector<ClipEvent> kEvents{ClipEvent{.event = 1, .name = "start", .time = 0.0},
                                         ClipEvent{.event = 2, .name = "left", .time = 0.5},
                                         ClipEvent{.event = 3, .name = "dust", .time = 0.5},
                                         ClipEvent{.event = 4, .name = "right", .time = 1.5}};
    const auto kCrossed = [](const Clip& clip, double time, double delta, std::size_t limit = 256) {
        std::vector<EventCrossing> crossed;
        const Advance kMade = advance(clip, time, delta, crossed, limit);
        std::vector<std::size_t> events;
        for (const EventCrossing& kEach : crossed) {
            events.push_back(kEach.event);
            RAWFRAME_EXPECT(kEach.reverse == (delta < 0.0));
        }
        return std::tuple{kMade.time, events, kMade.overflowed};
    };
    using Events = std::vector<std::size_t>;
    const Clip kLooped = clipOf(Loop::Loop, {}, kEvents);
    // (from, to]: the start of a window is not in it, its end is.
    RAWFRAME_EXPECT((kCrossed(kLooped, 0.0, 0.5) == std::tuple{0.5, Events{1, 2}, false}));
    RAWFRAME_EXPECT((kCrossed(kLooped, 0.5, 1.0) == std::tuple{1.5, Events{3}, false}));
    // Split into steps, the same events as in one.
    RAWFRAME_EXPECT((kCrossed(kLooped, 1.5, 1.0) == std::tuple{0.5, Events{0, 1, 2}, false}));
    RAWFRAME_EXPECT((kCrossed(kLooped, 1.5, 0.5) == std::tuple{0.0, Events{0}, false}));
    RAWFRAME_EXPECT((kCrossed(kLooped, 0.0, 0.5) == std::tuple{0.5, Events{1, 2}, false}));
    // Two whole loops and a little: each event once a loop.
    RAWFRAME_EXPECT((kCrossed(kLooped, 1.0, 4.75) == std::tuple{1.75, Events{3, 0, 1, 2, 3, 0, 1, 2, 3}, false}));
    // Backwards, [to, from), latest first, events of one time as written.
    RAWFRAME_EXPECT((kCrossed(kLooped, 1.0, -1.0) == std::tuple{0.0, Events{1, 2, 0}, false}));
    RAWFRAME_EXPECT((kCrossed(kLooped, 0.25, -0.5) == std::tuple{1.75, Events{0}, false}));
    RAWFRAME_EXPECT((kCrossed(kLooped, 0.25, -1.0) == std::tuple{1.25, Events{0, 3}, false}));
    RAWFRAME_EXPECT((kCrossed(kLooped, 0.5, 0.0) == std::tuple{0.5, Events{}, false}));
    // Past the limit, the advance says so instead of dropping them unseen.
    RAWFRAME_EXPECT(
        (kCrossed(kLooped, 0.0, 1e300, 5) == std::tuple{std::fmod(1e300, 2.0), Events{1, 2, 3, 0, 1}, true}));
    // Clamped, it stops at the ends and fires nothing past them.
    const Clip kClamped = clipOf(Loop::Clamp, {}, kEvents);
    RAWFRAME_EXPECT((kCrossed(kClamped, 0.0, 9.0) == std::tuple{2.0, Events{1, 2, 3}, false}));
    RAWFRAME_EXPECT((kCrossed(kClamped, 2.0, 1.0) == std::tuple{2.0, Events{}, false}));
    RAWFRAME_EXPECT((kCrossed(kClamped, 2.0, -9.0) == std::tuple{0.0, Events{3, 1, 2, 0}, false}));
    // What is not a number moves nothing.
    RAWFRAME_EXPECT((kCrossed(kLooped, 0.25, std::nan("")) == std::tuple{0.25, Events{}, false}));
}

RAWFRAME_TEST(AClipLiesOnItsCurvesBetweenItsSamples) {
    // Bones keyed at times of their own, up to 143 degrees apart: a fixed rate, or one that
    // misses a key, leaves the curve by degrees.
    const auto kTurning = [](base::Bits128 bone, std::size_t keys, double until) {
        Track made{.bone = bone, .channel = Channel::Rotation};
        for (std::size_t key = 0; key < keys; ++key) {
            const double kShare = static_cast<double>(key + 1) / static_cast<double>(keys);
            // Some arcs the long way round, some of no length.
            made.keys.push_back(Key{.time = kShare * until, .value = aboutZ(static_cast<double>(key / 2) * 2.5)});
        }
        return made;
    };
    const Track kSlides{.bone = kArm,
                        .channel = Channel::Translation,
                        .keys = {Key{.time = 0.25, .value = {1, 0, 0}}, Key{.time = 1.5, .value = {3, 0, 0}}}};
    for (const Loop kLoop : {Loop::Loop, Loop::Clamp}) {
        const auto kClip =
            std::make_shared<const Clip>(clipOf(kLoop, {kTurning(kRoot, 7, 1.75), kTurning(kArm, 3, 1.0), kSlides}));
        const BoundClip kBound = *BoundClip::bind(kClip, rig(), kSkeletonId, *bindPose(rig()));
        Pose pose = *bindPose(rig());
        for (int at = -9; at <= 40; ++at) {
            const double kTime = at / 16.0;
            kBound.sample(kTime, pose);
            const auto kAlone = [&](std::size_t track) {
                return sampleTrack(*kClip, kClip->tracks[track], kTime);
            };
            // A half turn's two signs are one.
            const auto kOff = [&](std::size_t bone) {
                const std::array<double, 4> kIs = pose.bone(bone).rotation;
                const std::array<double, 4> kWanted = kAlone(bone);
                double plus = 0;
                double less = 0;
                for (std::size_t each = 0; each < 4; ++each) {
                    plus += (kIs[each] + kWanted[each]) * (kIs[each] + kWanted[each]);
                    less += (kIs[each] - kWanted[each]) * (kIs[each] - kWanted[each]);
                }
                return 2 * std::sqrt(std::min(plus, less));
            };
            RAWFRAME_EXPECT(kOff(0) < 1e-4 && kOff(1) < 1e-4 &&
                            std::abs(pose.bone(1).translation[0] - kAlone(2)[0]) < 1e-4);
        }
    }
}

RAWFRAME_TEST(AClipOfAYearHasSamplesItCanHold) {
    Clip year = clipOf(Loop::Clamp,
                       {Track{.bone = kArm,
                              .channel = Channel::Translation,
                              .keys = {Key{.time = 0.0, .value = {0, 0, 0}},
                                       Key{.time = 0.123456789, .value = {1, 0, 0}},
                                       Key{.time = 31536000.0, .value = {3, 0, 0}}}}});
    year.duration = 31536000.0;
    const auto kBound = BoundClip::bind(std::make_shared<const Clip>(year), rig(), kSkeletonId, *bindPose(rig()));
    RAWFRAME_EXPECT(kBound.has_value());
    if (kBound.has_value()) {
        Pose pose = *bindPose(rig());
        kBound->sample(15768000.0, pose);
        RAWFRAME_EXPECT(std::abs(pose.bone(1).translation[0] - 2.0) < 1e-3);
    }
}
