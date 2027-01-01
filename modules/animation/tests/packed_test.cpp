// A cooked clip: the same bytes on every machine, the same poses as its source, and
// nothing read that is not in its form.

#include "rawframe/animation/errors.h"
#include "rawframe/animation/instance.h"
#include "rawframe/animation/packed.h"
#include "rawframe/base/sha256.h"
#include "rawframe/test/test.h"
#include "sealed.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

using namespace rawframe;
using namespace rawframe::animation;

namespace {

constexpr base::Bits128 kSkeletonId{7, 7};
constexpr base::Bits128 kClipId{2, 1};

Skeleton rig(double reach = 1) {
    return Skeleton{
        .bones = {
            Bone{.target = {1, 1}, .name = "root", .parent = std::nullopt, .bind = {}},
            Bone{.target = {1, 2}, .name = "arm", .parent = BoneIndex{0}, .bind = {.translation = {reach, 0, 0}}}}};
}

/// Two seconds of an arm that turns while the root goes along, and a blow.
Clip swing() {
    Clip made{.skeleton = kSkeletonId, .duration = 2.0, .loop = Loop::Loop};
    Track turns{.bone = {1, 2}, .channel = Channel::Rotation};
    for (int key = 0; key < 24; ++key) {
        const double kAngle = 0.7 * std::sin(key * 0.5235987755982988);
        turns.keys.push_back(Key{.time = key / 12.0, .value = {0, 0, std::sin(kAngle / 2), std::cos(kAngle / 2)}});
    }
    made.tracks = {
        Track{.bone = {1, 1}, .channel = Channel::Translation, .keys = {Key{}, Key{.time = 1, .value = {1, 0, 0}}}},
        std::move(turns)};
    made.events = {ClipEvent{.event = 31, .name = "blow", .time = 0.5}};
    return made;
}

bool refused(const std::vector<std::byte>& bytes, std::string_view why) {
    const auto kRead = readPackedClip(bytes);
    return !kRead.has_value() && kRead.error().code() == code(AnimationError::PackedInvalid) &&
           kRead.error().description() == why;
}

/// A graph that plays `clip`, by `loop`.
result::Result<std::shared_ptr<const CompiledGraph>> playing(NamedClip clip, Loop loop, const Skeleton& skeleton) {
    const Graph kGraph{.nodes = {GraphNode{.id = 1, .node = ClipNode{.clip = kClipId, .loop = loop}},
                                 GraphNode{.id = 2, .node = OutputNode{.pose = {.node = 1}}}}};
    clip.id = kClipId;
    const std::vector<NamedClip> kClips{std::move(clip)};
    return CompiledGraph::compile(kGraph, skeleton, kSkeletonId, kClips);
}

} // namespace

RAWFRAME_TEST(ACookedClipPlaysAsItsSourceDoes) {
    const Skeleton kRig = rig();
    const auto kBytes = packClip(swing(), &kRig, kSkeletonId);
    RAWFRAME_EXPECT(kBytes.has_value());
    const auto kRead = readPackedClip(kBytes.value_or(std::vector<std::byte>{}));
    RAWFRAME_EXPECT(kRead.has_value());
    if (!kRead.has_value()) {
        return;
    }
    // The arm's keys are gone, and the root's stay for its motion.
    RAWFRAME_EXPECT(kRead->clip.tracks.size() == 1 && kRead->clip.events.size() == 1 && kRead->samples != nullptr);
    for (const Loop kLoop : {Loop::Loop, Loop::Clamp}) {
        const NamedClip kCooked{
            .clip = std::make_shared<const Clip>(kRead->clip), .samples = kRead->samples, .otherSamples = kRead->other};
        const auto kFromCooked = playing(kCooked, kLoop, kRig);
        const auto kFromSource = playing({.clip = std::make_shared<const Clip>(swing())}, kLoop, kRig);
        RAWFRAME_EXPECT(kFromCooked.has_value() && kFromSource.has_value());
        if (!kFromCooked.has_value() || !kFromSource.has_value()) {
            return;
        }
        GraphInstance cooked{*kFromCooked};
        GraphInstance source{*kFromSource};
        std::vector<GraphEvent> events;
        PoseEvaluator evaluator;
        Pose one;
        Pose other;
        bool same = true;
        for (int tick = 0; tick < 150; ++tick) {
            RAWFRAME_EXPECT(cooked.advance(1.0 / 60, events) && source.advance(1.0 / 60, events));
            evaluator.evaluate(cooked, one);
            evaluator.evaluate(source, other);
            same = same && one.bone(0) == other.bone(0) && one.bone(1) == other.bone(1);
        }
        RAWFRAME_EXPECT(same);
    }
    // A bone of the skeleton moved after the cook.
    const auto kMoved =
        playing({.clip = std::make_shared<const Clip>(kRead->clip), .samples = kRead->samples}, Loop::Loop, rig(1.5));
    RAWFRAME_EXPECT(!kMoved.has_value() && kMoved.error().code() == code(AnimationError::BindingInvalid));
}

RAWFRAME_TEST(ACookedClipIsTheSameBytesOnEveryMachine) {
    const Skeleton kRig = rig();
    const auto kBytes = packClip(swing(), &kRig, kSkeletonId);
    RAWFRAME_EXPECT(kBytes.has_value());
    if (!kBytes.has_value()) {
        return;
    }
    std::string hex;
    for (const std::byte kByte : base::sha256(*kBytes)) {
        hex.push_back("0123456789abcdef"[std::to_integer<std::size_t>(kByte) >> 4U]);
        hex.push_back("0123456789abcdef"[std::to_integer<std::size_t>(kByte) & 0xFU]);
    }
    // Its samples' header names the version of Maul Anim, which changes this alone.
    constexpr std::string_view kPinned = "f5d799da6ce77f79e38db005727876292e037fcee804f27e87afb048058c903b";
    if (hex != kPinned) {
        std::printf("clip digest %s of %zu bytes\n", hex.c_str(), kBytes->size());
    }
    RAWFRAME_EXPECT(hex == kPinned);
}

RAWFRAME_TEST(ACookedClipOutOfItsFormIsRefused) {
    const Skeleton kRig = rig();
    const std::vector<std::byte> kWhole = *packClip(swing(), &kRig, kSkeletonId);
    const auto kWith = [&kWhole](std::size_t at, int value) {
        std::vector<std::byte> made = kWhole;
        made[at] = static_cast<std::byte>(value);
        return made;
    };
    // As it was cooked before it had samples: the source's text.
    const std::string kText = *writeClip(swing());
    const auto* const kFrom = reinterpret_cast<const std::byte*>(kText.data());
    RAWFRAME_EXPECT(
        refused({kFrom, kFrom + kText.size()}, "a clip cooked by an earlier version of Rawframe: cook the game again"));
    RAWFRAME_EXPECT(refused(kWith(4, 2), "a clip cooked by another version of Rawframe: cook the game again"));
    RAWFRAME_EXPECT(refused(kWith(0, 'X'), "bytes that are no cooked clip"));
    RAWFRAME_EXPECT(refused({kWhole.begin(), kWhole.begin() + 19}, "bytes that are no cooked clip"));
    RAWFRAME_EXPECT(refused({kWhole.begin(), kWhole.end() - 1}, "a cooked clip is as long as it says"));
    // Lengths whose sum wraps in 32 bits.
    RAWFRAME_EXPECT(refused(kWith(15, 0xFF), "a cooked clip is as long as it says"));
    // The last byte is of the samples by the other loop.
    std::vector<std::byte> torn = kWhole;
    for (std::size_t at = torn.size() - 64; at < torn.size(); ++at) {
        torn[at] ^= std::byte{0x5A};
    }
    RAWFRAME_EXPECT(refused(torn, "a cooked clip's samples are whole, and as long as the clip"));
    // Samples of a later form of the library's.
    const std::size_t kSamples = 20 + numberIn<std::uint32_t>(kWhole, 8);
    RAWFRAME_EXPECT(
        refused(kWith(kSamples + 6, 99), "a clip cooked by another version of Rawframe: cook the game again"));
    // Samples that name its skeleton, and say that it has three bones: whole by their hash.
    const auto kCount = static_cast<std::size_t>(numberIn<std::uint64_t>(kWhole, kSamples + 48 + 8)) + 8;
    RAWFRAME_EXPECT(numberIn<std::uint32_t>(kWhole, kSamples + kCount) == 2);
    std::vector<std::byte> hostile = kWith(kSamples + kCount, 3);
    sealSamples(hostile);
    const auto kHostile = readPackedClip(hostile);
    RAWFRAME_EXPECT(kHostile.has_value());
    if (kHostile.has_value()) {
        const auto kPlayed = playing(
            {.clip = std::make_shared<const Clip>(kHostile->clip), .samples = kHostile->samples}, Loop::Loop, kRig);
        RAWFRAME_EXPECT(!kPlayed.has_value() && kPlayed.error().description() ==
                                                    "a cooked clip's samples are of as many bones as its skeleton");
    }
    // A track that steps keeps its keys, which the library never sees.
    Clip flips = swing();
    flips.tracks[1] = Track{.bone = {1, 2},
                            .channel = Channel::Scale,
                            .keys = {Key{.value = {1, 1, 1}, .interpolation = Interpolation::Step},
                                     Key{.time = 1, .value = {1e39, 1, 1}, .interpolation = Interpolation::Step}}};
    RAWFRAME_EXPECT(!packClip(flips, &kRig, kSkeletonId).has_value());
    // Without its skeleton it keeps its keys.
    const auto kAlone = readPackedClip(*packClip(swing(), nullptr, {}));
    RAWFRAME_EXPECT(kAlone.has_value() && kAlone->clip == swing() && kAlone->samples == nullptr);
}
