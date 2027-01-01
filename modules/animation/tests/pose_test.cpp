// A pose whole, from its clips to where its bones stand: the same bits on every machine,
// since a server's simulation and a client's prediction read them, and its bones in the
// skeleton's order, whatever order they are worked out in.

#include "rawframe/animation/instance.h"
#include "rawframe/base/sha256.h"
#include "rawframe/test/test.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

using namespace rawframe;
using namespace rawframe::animation;

namespace {

constexpr base::Bits128 kSkeletonId{7, 7};
constexpr base::Bits128 kHips{1, 1};
constexpr base::Bits128 kSpine{1, 2};
constexpr base::Bits128 kThigh{1, 3};
constexpr base::Bits128 kHead{1, 4};
constexpr base::Bits128 kShin{1, 5};
constexpr base::Bits128 kFoot{1, 6};
constexpr base::Bits128 kWalkId{2, 1};
constexpr base::Bits128 kWaveId{2, 2};
constexpr base::Bits128 kLeanId{2, 3};
constexpr base::Bits128 kUpperId{3, 1};
constexpr std::uint64_t kAhead = 0x6a00000000000001ULL;

/// A body, its bones each before those below it: level by level as a hand writes them, or
/// limb by limb.
Skeleton body(bool byLimb) {
    const Bone kHipsBone{
        .target = kHips, .name = "hips", .parent = std::nullopt, .bind = {.translation = {0, 0.9, 0.1}}};
    Bone spine{.target = kSpine,
               .name = "spine",
               .parent = BoneIndex{0},
               .bind = {.translation = {0, 0.2, 0}, .rotation = {0.6, 0, 0, 0.8}, .scale = {1, 1.1, 1}}};
    Bone thigh{.target = kThigh, .name = "thigh", .parent = BoneIndex{0}, .bind = {.translation = {0.1, -0.1, 0}}};
    Bone head{.target = kHead, .name = "head", .parent = BoneIndex{1}, .bind = {.translation = {0, 0.5, 0}}};
    Bone shin{.target = kShin, .name = "shin", .parent = BoneIndex{2}, .bind = {.translation = {0, -0.4, 0.05}}};
    Bone foot{.target = kFoot, .name = "foot", .parent = BoneIndex{4}, .bind = {.translation = {0, -0.4, 0}}};
    if (!byLimb) {
        return {.bones = {kHipsBone, spine, thigh, head, shin, foot}, .rootMotion = std::nullopt};
    }
    shin.parent = BoneIndex{3};
    return {.bones = {kHipsBone, spine, head, thigh, shin, foot}, .rootMotion = std::nullopt};
}

Track turning(base::Bits128 bone, std::array<double, 4> to) {
    return {.bone = bone,
            .channel = Channel::Rotation,
            .keys = {Key{.time = 0.0, .value = {0, 0, 0, 1}}, Key{.time = 0.5, .value = to}}};
}

std::shared_ptr<const Clip> clip(std::vector<Track> tracks, std::optional<AdditiveBasis> additive = std::nullopt) {
    return std::make_shared<const Clip>(Clip{.skeleton = kSkeletonId,
                                             .duration = 1.0,
                                             .loop = Loop::Loop,
                                             .additive = additive,
                                             .tracks = std::move(tracks)});
}

/// A walk and a wave blended, the wave alone above the hips, a lean added on, then a foot
/// put down and a head turned to what is ahead.
std::shared_ptr<const CompiledGraph> figure(const Skeleton& skeleton) {
    const std::vector<NamedClip> kClips{
        {kWalkId,
         clip({turning(kThigh, {0.28, 0, 0, 0.96}),
               turning(kShin, {-0.6, 0, 0, 0.8}),
               turning(kSpine, {0, 0.28, 0, 0.96}),
               Track{.bone = kHips,
                     .channel = Channel::Translation,
                     .keys = {Key{.time = 0.0, .value = {0, 0.9, 0}}, Key{.time = 0.7, .value = {0, 0.95, 0.3}}}}})},
        {kWaveId, clip({turning(kHead, {0, 0, 0.6, 0.8}), turning(kSpine, {0, -0.6, 0, 0.8})})},
        {kLeanId, clip({turning(kSpine, {0.28, 0, 0, 0.96})}, AdditiveBasis::Bind)}};
    const std::vector<NamedMask> kMasks{
        {kUpperId,
         std::make_shared<const Mask>(Mask{
             .skeleton = kSkeletonId, .chains = {MaskChain{.root = kSpine, .descendants = true, .weight = 0.75}}})}};
    const Graph kGraph{
        .parameters = {Parameter{.name = "ahead", .id = kAhead, .initial = {0.0, 0.0}}},
        .nodes = {GraphNode{.id = 1, .node = ClipNode{.clip = kWalkId}},
                  GraphNode{.id = 2, .node = ClipNode{.clip = kWaveId}},
                  GraphNode{.id = 3, .node = ClipNode{.clip = kLeanId}},
                  GraphNode{.id = 4,
                            .node = BlendNode{.inputs = {BlendInput{.name = "a", .from = {.node = 1}, .weight = 0.7},
                                                         BlendInput{.name = "b", .from = {.node = 2}, .weight = 0.3}}}},
                  GraphNode{.id = 5, .node = MaskNode{.mask = kUpperId, .inside = {.node = 2}, .outside = {.node = 4}}},
                  GraphNode{
                      .id = 6,
                      .node = AdditiveNode{.base = {.node = 5},
                                           .layers = {BlendInput{.name = "lean", .from = {.node = 3}, .weight = 0.4}}}},
                  GraphNode{.id = 7, .node = OutputNode{.pose = {.node = 6}}}},
        .modifiers = {Modifier{.stage = TwoBoneIk{.tip = kFoot,
                                                  .goal = {0.1, 0.05, ParameterRef{kAhead}},
                                                  .pole = Triple{0.1, 0.5, 2.0}},
                               .weight = 0.8,
                               .relevance = Relevance::Simulation},
                      Modifier{.stage = LookAt{.bone = kHead, .goal = {0.5, 1.5, ParameterRef{kAhead}}},
                               .weight = 0.6,
                               .relevance = Relevance::Simulation}},
        .presentation = {}};
    return *CompiledGraph::compile(kGraph, skeleton, kSkeletonId, kClips, kMasks);
}

/// The figure's poses over two seconds, each told.
void play(const std::shared_ptr<const CompiledGraph>& graph, const auto& told) {
    GraphInstance instance{graph};
    PoseEvaluator evaluator;
    std::vector<GraphEvent> events;
    Pose pose;
    for (int tick = 0; tick < 120; ++tick) {
        RAWFRAME_EXPECT(instance.set(ParameterIndex{0}, {std::abs(tick - 60) / 100.0, 0.0}).has_value());
        RAWFRAME_EXPECT(instance.advance(1.0 / 60, events));
        evaluator.evaluate(instance, pose);
        RAWFRAME_EXPECT(evaluator.modify(instance, pose) == 2);
        pose.stand();
        told(pose);
    }
}

} // namespace

RAWFRAME_TEST(APoseHasTheSameBitsOnEveryMachine) {
    base::Sha256 digest;
    play(figure(body(false)), [&](const Pose& pose) {
        for (std::size_t bone = 0; bone < pose.size(); ++bone) {
            for (const Transform& kAt : {pose.bone(bone), pose.standing(bone)}) {
                digest.update(std::as_bytes(std::span{kAt.translation}));
                digest.update(std::as_bytes(std::span{kAt.rotation}));
                digest.update(std::as_bytes(std::span{kAt.scale}));
            }
        }
    });
    std::string hex;
    for (const std::byte kByte : digest.finish()) {
        hex.push_back("0123456789abcdef"[std::to_integer<std::size_t>(kByte) >> 4U]);
        hex.push_back("0123456789abcdef"[std::to_integer<std::size_t>(kByte) & 0xFU]);
    }
    constexpr std::string_view kPinned = "c44d0c4f8d2ef838fd4000384b9040d30e00efe45958b4d42504250b1abcd3cc";
    if (hex != kPinned) {
        std::fprintf(stderr, "pose digest %s\n", hex.c_str());
    }
    RAWFRAME_EXPECT(hex == kPinned);
}

RAWFRAME_TEST(APoseHasItsBonesInTheSkeletonsOrder) {
    // The library works limb by limb. Written level by level, each bone is where it is in
    // the same body written so.
    std::vector<Transform> stands;
    play(figure(body(true)), [&](const Pose& pose) {
        for (const std::size_t kBone : {0, 1, 3, 2, 4, 5}) {
            stands.push_back(pose.standing(kBone));
        }
    });
    std::size_t at = 0;
    play(figure(body(false)), [&](const Pose& pose) {
        for (std::size_t bone = 0; bone < pose.size(); ++bone) {
            RAWFRAME_EXPECT(pose.standing(bone) == stands[at]);
            ++at;
        }
    });
}
