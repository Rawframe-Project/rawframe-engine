// glTF animation import: a skin's joints become a skeleton, parents first,
// with the placement above its root folded in; each animation a clip whose
// keys play in the skeleton's frame, looped or held; channels that are not
// on joints skipped; and rigs a skeleton cannot hold refused.

#include "rawframe/animation/errors.h"
#include "rawframe/animation/sample.h"
#include "rawframe/animation_import/import.h"
#include "rawframe/test/test.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

using namespace rawframe;
using namespace rawframe::animation_import;
using animation::AnimationError;

namespace {

bool refusedWith(const auto& outcome, AnimationError error) {
    return !outcome.has_value() && outcome.error().domain() == animation::kAnimationDomain &&
           outcome.error().code() == animation::code(error);
}

bool near(double a, double b) {
    return std::abs(a - b) < 1e-6;
}

void putFloats(std::vector<std::byte>& out, std::initializer_list<float> values) {
    for (const float kValue : values) {
        const auto kBits = std::bit_cast<std::uint32_t>(kValue);
        for (std::uint32_t shift = 0; shift < 32; shift += 8) {
            out.push_back(static_cast<std::byte>((kBits >> shift) & 0xFFU));
        }
    }
}

std::string base64(std::span<const std::byte> bytes) {
    constexpr std::string_view kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        std::uint32_t group = std::to_integer<std::uint32_t>(bytes[i]) << 16U;
        if (i + 1 < bytes.size()) {
            group |= std::to_integer<std::uint32_t>(bytes[i + 1]) << 8U;
        }
        if (i + 2 < bytes.size()) {
            group |= std::to_integer<std::uint32_t>(bytes[i + 2]);
        }
        out.push_back(kAlphabet[(group >> 18U) & 63U]);
        out.push_back(kAlphabet[(group >> 12U) & 63U]);
        out.push_back(i + 1 < bytes.size() ? kAlphabet[(group >> 6U) & 63U] : '=');
        out.push_back(i + 2 < bytes.size() ? kAlphabet[group & 63U] : '=');
    }
    return out;
}

/// An arm: an armature node, turned a quarter about y and scaled by two, over
/// a two-joint skin, the shoulder and the elbow a meter out along x from it.
/// One animation raises the shoulder a meter and moves it a meter along x
/// over a second (the key at the end repeating the first, as a loop does,
/// or `stride` meters on along x for a walk), turns the elbow a quarter
/// about z, and moves the armature itself, which is no joint. Buffer: times
/// (0, 0.5, 1), shoulder translations, elbow rotations (x, y, z, w).
std::string arm(std::string_view skins = "", std::string_view required = "", float stride = 0.0F) {
    std::vector<std::byte> buffer;
    putFloats(buffer, {0.0F, 0.5F, 1.0F});
    putFloats(buffer, {0.0F, 0.0F, 0.0F, 1.0F, 1.0F, 0.0F, stride, 0.0F, 0.0F});
    const float kHalf = std::sqrt(0.5F);
    putFloats(buffer, {0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, kHalf, kHalf, 0.0F, 0.0F, 0.0F, 1.0F});
    const std::string kSkins = skins.empty() ? std::string{R"("skins": [{"joints": [2, 1]}],)"} : std::string{skins};
    return std::string{R"({"asset": {"version": "2.0"},)"} + std::string{required} +
           R"("scene": 0, "scenes": [{"nodes": [0]}],
  "nodes": [
    {"name": "Armature", "rotation": [0, 0.7071067811865476, 0, 0.7071067811865476], "scale": [2, 2, 2], "children": [1]},
    {"name": "shoulder", "children": [2]},
    {"name": "elbow", "translation": [1, 0, 0]}
  ],
  )" + kSkins +
           R"(
  "buffers": [{"byteLength": 96, "uri": "data:application/octet-stream;base64,)" +
           base64(buffer) + R"("}],
  "bufferViews": [
    {"buffer": 0, "byteOffset": 0, "byteLength": 12},
    {"buffer": 0, "byteOffset": 12, "byteLength": 36},
    {"buffer": 0, "byteOffset": 48, "byteLength": 48}
  ],
  "accessors": [
    {"bufferView": 0, "componentType": 5126, "count": 3, "type": "SCALAR", "min": [0], "max": [1]},
    {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3"},
    {"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC4"}
  ],
  "animations": [{"name": "raise", "samplers": [
      {"input": 0, "output": 1},
      {"input": 0, "output": 2, "interpolation": "STEP"}
    ], "channels": [
      {"sampler": 0, "target": {"node": 1, "path": "translation"}},
      {"sampler": 1, "target": {"node": 2, "path": "rotation"}},
      {"sampler": 0, "target": {"node": 0, "path": "translation"}}
    ]}]
})";
}

result::Result<ImportedAnimation>
imported(const std::string& text, bool loop = false, std::optional<animation::AdditiveBasis> additive = std::nullopt) {
    const ReadFile kNothing = [](std::string_view) -> result::Result<std::span<const std::byte>> {
        return std::unexpected<result::Error>{
            result::fail(result::ErrorClass::NotFound, animation::kAnimationDomain, {}, "no file").error()};
    };
    return importGltf(std::as_bytes(std::span{text.data(), text.size()}),
                      kNothing,
                      ImportSettings{.skeleton = base::Bits128{0, 0x5c}, .loop = loop, .additive = additive});
}

} // namespace

RAWFRAME_TEST(ASkinBecomesASkeletonWithItsPlacementFolded) {
    const auto kImported = imported(arm());
    RAWFRAME_EXPECT(kImported.has_value());
    if (!kImported.has_value()) {
        return;
    }
    const animation::Skeleton& skeleton = kImported->skeleton;
    RAWFRAME_EXPECT(skeleton.bones.size() == 2 && skeleton.bones[0].name == "shoulder" &&
                    skeleton.bones[1].name == "elbow" && !skeleton.bones[0].parent.has_value() &&
                    skeleton.bones[1].parent == animation::BoneIndex{0});
    // Targets come from name paths.
    const std::array<std::string_view, 2> kElbowPath = {"shoulder", "elbow"};
    RAWFRAME_EXPECT(skeleton.bones[1].target == animation::targetIdOf(kElbowPath));
    // The armature's quarter turn and doubling are the shoulder's now; the
    // elbow stays as authored, relative to it.
    const animation::Transform& root = skeleton.bones[0].bind;
    RAWFRAME_EXPECT(near(root.rotation[1], std::sqrt(0.5)) && near(root.rotation[3], std::sqrt(0.5)) &&
                    near(root.scale[0], 2.0) && near(root.translation[0], 0.0));
    RAWFRAME_EXPECT(near(skeleton.bones[1].bind.translation[0], 1.0));
    RAWFRAME_EXPECT(animation::writeSkeleton(skeleton).has_value());
}

RAWFRAME_TEST(AnAnimationBecomesAClipInTheSkeletonsFrame) {
    const auto kImported = imported(arm());
    RAWFRAME_EXPECT(kImported.has_value() && kImported->clips.size() == 1);
    if (!kImported.has_value() || kImported->clips.size() != 1) {
        return;
    }
    const animation::Clip& clip = kImported->clips[0].clip;
    RAWFRAME_EXPECT(kImported->clips[0].name == "raise" && clip.skeleton == base::Bits128(0, 0x5c) &&
                    clip.duration == 1.0 && clip.loop == animation::Loop::Clamp && clip.tracks.size() == 2);
    // The armature's own channel is skipped.
    RAWFRAME_EXPECT(kImported->channelsSkipped == 1 && kImported->rotationsFlattened == 0);
    // The shoulder's rise and reach, a meter along the armature's y and x,
    // are two meters up and two back along -z in the skeleton's frame: the
    // armature's doubling, and its quarter turn about y.
    const animation::Track& rise = clip.tracks[0];
    RAWFRAME_EXPECT(rise.channel == animation::Channel::Translation && rise.keys.size() == 3 &&
                    near(rise.keys[1].value[0], 0.0) && near(rise.keys[1].value[1], 2.0) &&
                    near(rise.keys[1].value[2], -2.0));
    const animation::Track& turn = clip.tracks[1];
    RAWFRAME_EXPECT(turn.channel == animation::Channel::Rotation &&
                    turn.keys[1].interpolation == animation::Interpolation::Step &&
                    near(turn.keys[1].value[2], std::sqrt(0.5)));
    RAWFRAME_EXPECT(animation::writeClip(clip).has_value());
    // The same clip where only the times and places that are not nought are
    // there, each with its index.
    std::string sparse = arm();
    const auto kPut = [&sparse](std::string_view before, std::string_view after) {
        const std::size_t kAt = sparse.find(before);
        RAWFRAME_EXPECT(kAt != std::string::npos);
        sparse.replace(kAt, before.size(), after);
    };
    kPut(R"("}],
  "bufferViews": [)",
         R"("}, {"byteLength": 2, "uri": "data:application/octet-stream;base64,AQI="}],
  "bufferViews": [{"buffer": 1, "byteOffset": 0, "byteLength": 2},)");
    kPut(R"({"bufferView": 0, "componentType": 5126, "count": 3, "type": "SCALAR",)",
         R"({"sparse": {"count": 2, "indices": {"bufferView": 0, "componentType": 5121},
     "values": {"bufferView": 1, "byteOffset": 4}}, "componentType": 5126, "count": 3, "type": "SCALAR",)");
    kPut(R"({"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3"})",
         R"({"sparse": {"count": 2, "indices": {"bufferView": 0, "componentType": 5121},
     "values": {"bufferView": 2, "byteOffset": 12}}, "componentType": 5126, "count": 3, "type": "VEC3"})");
    kPut(R"("bufferView": 2, "componentType")", R"("bufferView": 3, "componentType")");
    const auto kSparse = imported(sparse);
    RAWFRAME_EXPECT(kSparse.has_value() && kSparse->clips.size() == 1 &&
                    animation::writeClip(kSparse->clips[0].clip).value_or("sparse") ==
                        animation::writeClip(clip).value_or("dense"));
    // Indices that fall, and turns that are of three numbers each.
    kPut("AQI=", "AgE=");
    RAWFRAME_EXPECT(refusedWith(imported(sparse), AnimationError::BadSource));
    kPut("AgE=", "AQI=");
    kPut("VEC4", "VEC3");
    RAWFRAME_EXPECT(refusedWith(imported(sparse), AnimationError::BadSource));
    // Looped, the key at the end is the start's and goes.
    const auto kLooped = imported(arm(), true);
    RAWFRAME_EXPECT(kLooped.has_value() && kLooped->clips[0].clip.loop == animation::Loop::Loop &&
                    kLooped->clips[0].clip.tracks[0].keys.size() == 2 &&
                    !kLooped->clips[0].clip.tracks[0].drift.has_value());
    // Times in no order, or under nought, are refused, also where the keys
    // they came with would have been let go: past a loop's end (0, 2, 1), and
    // after an instant (0, 1, 0 and -1, -0.5, 0).
    for (const std::string_view kTimes : {"AAAAAAAAAEAAAIA/", "AAAAAAAAgD8AAAAA", "AACAvwAAAL8AAAAA"}) {
        std::string text = arm();
        text.replace(text.find("AAAAAAAAAD8AAIA/"), kTimes.size(), kTimes);
        RAWFRAME_EXPECT(refusedWith(imported(text, true), AnimationError::BadSource));
    }
    // And a single key at a time that is no number, which would be an instant.
    std::string single = arm();
    single.replace(single.find("AAAAAAAAAD8AAIA/"), 16, "AADAfwAAAD8AAIA/");
    for (std::size_t at = 0; (at = single.find(R"("count": 3)", at)) != std::string::npos; ++at) {
        single.replace(at, 10, R"("count": 1)");
    }
    RAWFRAME_EXPECT(refusedWith(imported(single), AnimationError::BadSource));
    // A root that ends a meter on drifts that meter a period, in the
    // skeleton's frame: two back along -z.
    const auto kWalked = imported(arm("", "", 1.0F), true);
    RAWFRAME_EXPECT(kWalked.has_value());
    if (kWalked.has_value()) {
        const animation::Track& walked = kWalked->clips[0].clip.tracks[0];
        RAWFRAME_EXPECT(walked.keys.size() == 2 && walked.drift.has_value() && near((*walked.drift)[0], 0.0) &&
                        near((*walked.drift)[1], 0.0) && near((*walked.drift)[2], -2.0));
        RAWFRAME_EXPECT(!kWalked->clips[0].clip.tracks[1].drift.has_value());
        RAWFRAME_EXPECT(animation::writeClip(kWalked->clips[0].clip).has_value());
    }
}

RAWFRAME_TEST(AnAdditiveImportHoldsDifferences) {
    // From the first frame: the shoulder starts at no difference and rises
    // by what it rose, two up and two along -z, however the armature placed
    // it; the elbow's first turn is none, so its turns stay.
    const auto kFirst = imported(arm(), false, animation::AdditiveBasis::FirstFrame);
    RAWFRAME_EXPECT(kFirst.has_value());
    if (kFirst.has_value()) {
        const animation::Clip& clip = kFirst->clips[0].clip;
        RAWFRAME_EXPECT(clip.additive == animation::AdditiveBasis::FirstFrame);
        RAWFRAME_EXPECT(clip.tracks[0].keys[0].value == (std::array<double, 4>{}));
        RAWFRAME_EXPECT(near(clip.tracks[0].keys[1].value[1], 2.0) && near(clip.tracks[0].keys[1].value[2], -2.0));
        RAWFRAME_EXPECT(near(clip.tracks[1].keys[1].value[2], std::sqrt(0.5)));
        RAWFRAME_EXPECT(animation::writeClip(clip).has_value());
    }
    // From the bind, looped, a walk keeps no drift: differences carry no
    // root motion.
    const auto kBind = imported(arm("", "", 1.0F), true, animation::AdditiveBasis::Bind);
    RAWFRAME_EXPECT(kBind.has_value() && kBind->clips[0].clip.additive == animation::AdditiveBasis::Bind &&
                    !kBind->clips[0].clip.tracks[0].drift.has_value());
}

RAWFRAME_TEST(RigsASkeletonCannotHoldAreRefused) {
    // No skin; two roots; a required extension unknown; not glTF at all.
    RAWFRAME_EXPECT(refusedWith(imported(arm(R"("skins": [],)")), AnimationError::BadSource));
    RAWFRAME_EXPECT(refusedWith(imported(arm(R"("skins": [{"joints": [2, 0]}],)")), AnimationError::BadSource));
    RAWFRAME_EXPECT(refusedWith(
        imported(arm(
            "", R"("extensionsRequired": ["KHR_animation_pointer"], "extensionsUsed": ["KHR_animation_pointer"],)")),
        AnimationError::UnsupportedExtension));
    RAWFRAME_EXPECT(refusedWith(imported("{\"asset\": 1"), AnimationError::BadSource));
    // Key times off a float's four bytes, which would be read misaligned.
    std::string misaligned = arm();
    constexpr std::string_view kTimes = R"({"bufferView": 0, "componentType": 5126)";
    misaligned.replace(
        misaligned.find(kTimes), kTimes.size(), R"({"bufferView": 0, "byteOffset": 2, "componentType": 5126)");
    const auto kMisaligned = imported(misaligned);
    RAWFRAME_EXPECT(refusedWith(kMisaligned, AnimationError::BadSource) &&
                    kMisaligned.error().description().find("aligned") != std::string_view::npos);
    // So many key times that their bytes, counted in 64 bits, come to nought.
    std::string wrapping = arm();
    constexpr std::string_view kCount = R"({"bufferView": 0, "componentType": 5126, "count": 3)";
    wrapping.replace(wrapping.find(kCount),
                     kCount.size(),
                     R"({"bufferView": 0, "componentType": 5126, "count": 4611686018427387904)");
    const auto kWrapping = imported(wrapping);
    RAWFRAME_EXPECT(refusedWith(kWrapping, AnimationError::BadSource) &&
                    kWrapping.error().description().find("holds") != std::string_view::npos);
    // Nodes and text too deep, and more joints than a skeleton may have.
    std::string deep = arm();
    std::string chain = R"({"name": "elbow", "translation": [1, 0, 0]})";
    const std::size_t kElbow = deep.find(chain);
    for (int each = 4; each < 1028; ++each) {
        chain += R"(, {"children": [)" + std::to_string(each) + "]}";
    }
    deep.replace(kElbow, chain.find("}") + 1, chain + ", {}");
    RAWFRAME_EXPECT(refusedWith(imported(deep), AnimationError::BadSource));
    RAWFRAME_EXPECT(
        refusedWith(imported(arm("", R"("extras": )" + std::string(128, '[') + std::string(128, ']') + ",")),
                    AnimationError::BadSource));
    const std::string kTwo = arm();
    const auto kMany = importGltf(
        std::as_bytes(std::span{kTwo.data(), kTwo.size()}),
        [](std::string_view) -> result::Result<std::span<const std::byte>> {
            return std::span<const std::byte>{};
        },
        ImportSettings{.skeletonLimits = {.maximumBones = 1}});
    RAWFRAME_EXPECT(refusedWith(kMany, AnimationError::OverLimit) &&
                    kMany.error().description().starts_with("a skin holds"));
    // A joint's name that is not UTF-8: no skeleton document holds it.
    std::string text = arm();
    text.replace(text.find("shoulder"), std::string_view{"shoulder"}.size(), "s\x91oulder");
    RAWFRAME_EXPECT(refusedWith(imported(text), AnimationError::SkeletonInvalid));
}

RAWFRAME_TEST(AJointsTargetIsItsBonesInTheSkinsOrder) {
    // The arm's skin lists the elbow first; each joint names the bone the
    // skeleton imported from it has, so a mesh skinned to it finds it.
    const auto kImported = imported(arm());
    RAWFRAME_EXPECT(kImported.has_value());
    if (!kImported.has_value()) {
        return;
    }
    const std::array<SkinJoint, 2> kArm = {SkinJoint{.name = "elbow", .parent = 1},
                                           SkinJoint{.name = "shoulder", .parent = std::nullopt}};
    const auto kTargets = jointTargets(kArm);
    RAWFRAME_EXPECT(kTargets.has_value() && kTargets->size() == 2 &&
                    (*kTargets)[0] == kImported->skeleton.bones[1].target &&
                    (*kTargets)[1] == kImported->skeleton.bones[0].target);
    // An unnamed joint is named by its index in the skin.
    const std::array<SkinJoint, 2> kUnnamed = {SkinJoint{.name = "", .parent = std::nullopt},
                                               SkinJoint{.name = "", .parent = 0}};
    const std::array<std::string_view, 2> kPath = {"joint0", "joint1"};
    const auto kNamed = jointTargets(kUnnamed);
    RAWFRAME_EXPECT(kNamed.has_value() && (*kNamed)[1] == animation::targetIdOf(kPath));
    // No root, two, a parent past the joints, and a joint its own ancestor.
    const std::array<SkinJoint, 2> kCycle = {SkinJoint{.name = "a", .parent = 1}, SkinJoint{.name = "b", .parent = 0}};
    const std::array<SkinJoint, 2> kTwo = {SkinJoint{.name = "a"}, SkinJoint{.name = "b"}};
    const std::array<SkinJoint, 2> kPast = {SkinJoint{.name = "a"}, SkinJoint{.name = "b", .parent = 2}};
    const std::array<SkinJoint, 3> kLoop = {
        SkinJoint{.name = "a"}, SkinJoint{.name = "b", .parent = 2}, SkinJoint{.name = "c", .parent = 1}};
    RAWFRAME_EXPECT(refusedWith(jointTargets(kCycle), AnimationError::BadSource));
    RAWFRAME_EXPECT(refusedWith(jointTargets(kTwo), AnimationError::BadSource));
    RAWFRAME_EXPECT(refusedWith(jointTargets(kPast), AnimationError::BadSource));
    RAWFRAME_EXPECT(refusedWith(jointTargets(kLoop), AnimationError::BadSource));
}

RAWFRAME_TEST(ChannelsPastWhatAClipHoldsAreRefusedBeforeTheirKeysAreRead) {
    // A second channel that turns the same joint is refused, not built.
    std::string twice = arm();
    constexpr std::string_view kTurn = R"({"sampler": 1, "target": {"node": 2, "path": "rotation"}},)";
    twice.insert(twice.find(kTurn), kTurn);
    const auto kTwice = imported(twice);
    RAWFRAME_EXPECT(refusedWith(kTwice, AnimationError::BadSource) &&
                    kTwice.error().description().find("same joint") != std::string_view::npos);
    // Sixty-five animations through one sampler of 65,536 keys: a mebibyte of
    // values each, and no buffer that holds any.
    std::string animations;
    for (int i = 0; i < 65; ++i) {
        animations += std::string{i == 0 ? "" : ","} + R"({"samplers": [{"input": 0, "output": 1}], "channels": )" +
                      R"([{"sampler": 0, "target": {"node": 0, "path": "rotation"}}]})";
    }
    const std::string kOften = R"({"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}],
  "nodes": [{"name": "root"}], "skins": [{"joints": [0]}],
  "accessors": [
    {"componentType": 5126, "count": 65536, "type": "SCALAR", "min": [0], "max": [0]},
    {"componentType": 5126, "count": 65536, "type": "VEC4"}
  ],
  "animations": [)" + animations +
                               "]}";
    RAWFRAME_EXPECT(refusedWith(imported(kOften), AnimationError::OverLimit));
    // The arm's two channels on joints are two tracks, past a limit of one.
    const std::string kArm = arm();
    const auto kPast = importGltf(
        std::as_bytes(std::span{kArm.data(), kArm.size()}),
        [](std::string_view) -> result::Result<std::span<const std::byte>> {
            return std::span<const std::byte>{};
        },
        ImportSettings{.skeleton = base::Bits128{0, 0x5c}, .clipLimits = {.maximumTracks = 1}});
    RAWFRAME_EXPECT(refusedWith(kPast, AnimationError::OverLimit));
    // Its two channels on joints read three keys each: six, past a clip's
    // limit of five, and within one of six.
    const auto kKeys = [&kArm](std::size_t limit) {
        return importGltf(
            std::as_bytes(std::span{kArm.data(), kArm.size()}),
            [](std::string_view) -> result::Result<std::span<const std::byte>> {
                return std::span<const std::byte>{};
            },
            ImportSettings{.skeleton = base::Bits128{0, 0x5c}, .clipLimits = {.maximumClipKeys = limit}});
    };
    RAWFRAME_EXPECT(refusedWith(kKeys(5), AnimationError::OverLimit));
    RAWFRAME_EXPECT(kKeys(6).has_value());
}

RAWFRAME_TEST(AGltfsSpringBonesAreTheSkeletonsSprings) {
    // The hand below the elbow is no joint of the skin, as a tool often leaves a chain's end.
    const auto kArm = [](std::string_view chain, std::string_view version = "1.0") {
        std::string text = arm("",
                               R"("extensionsUsed": ["VRMC_springBone"], "extensions": {"VRMC_springBone": {
      "specVersion": ")" + std::string{version} +
                                   R"(",
      "colliders": [
        {"node": 3, "shape": {"sphere": {"offset": [0, 0.5, 0], "radius": 0.25}}},
        {"node": 1, "shape": {"sphere": {}}, "extensions": {"VRMC_springBone_extended_collider": {
          "specVersion": "1.0", "shape": {"plane": {"normal": [0, 2, 0]}}}}}],
      "colliderGroups": [{"colliders": [1, 0]}, {"colliders": [1]}],
      "springs": [{"joints": [{"node": 2}]}, )" +
                                   std::string{chain} + "]}},");
        const std::string kElbow = R"("translation": [1, 0, 0]})";
        text.replace(text.find(kElbow),
                     kElbow.size(),
                     R"("translation": [1, 0, 0], "children": [3]}, {"name": "hand", "translation": [0.5, 0, 0]})");
        return text;
    };
    const auto kMade = imported(kArm(R"({"joints": [
        {"node": 1, "stiffness": 2, "gravityPower": 0.5, "gravityDir": [0, 0, 1], "hitRadius": 0.1},
        {"node": 2}, {"node": 3}], "colliderGroups": [0, 1], "center": 1})"));
    RAWFRAME_EXPECT(kMade.has_value() && kMade->springs.has_value());
    if (!kMade.has_value() || !kMade->springs.has_value()) {
        return;
    }
    const base::Bits128 kShoulder = kMade->skeleton.bones[0].target;
    const base::Bits128 kElbow = kMade->skeleton.bones[1].target;
    using Collider = animation::SpringCollider;
    const animation::Springs kWanted{
        .skeleton = kMade->springs->skeleton,
        .colliders = {Collider{.bone = kElbow, .offset = {0.5, 0.5, 0}, .radius = 0.25},
                      Collider{.shape = Collider::Shape::Plane, .bone = kShoulder, .tail = {0, 1, 0}}},
        .chains = {{.bones = {kShoulder, kElbow},
                    .tip = {{0.5, 0, 0}},
                    .joint = {.stiffness = 2, .drag = 0.5, .gravity = {0, 0, 0.5}, .radius = 0.1},
                    .colliders = {0, 1},
                    .center = kShoulder,
                    .joints = {{1, {.stiffness = 1, .drag = 0.5}}}}}};
    RAWFRAME_EXPECT(*kMade->springs == kWanted);
    // Of another version, a chain that starts at no joint, and one up the arm.
    const std::string_view kDown = R"({"joints": [{"node": 1}, {"node": 2}]})";
    RAWFRAME_EXPECT(imported(kArm(kDown)).has_value());
    RAWFRAME_EXPECT(refusedWith(imported(kArm(kDown, "1.0-beta")), AnimationError::BadSource));
    RAWFRAME_EXPECT(
        refusedWith(imported(kArm(R"({"joints": [{"node": 0}, {"node": 1}]})")), AnimationError::BadSource));
    RAWFRAME_EXPECT(
        refusedWith(imported(kArm(R"({"joints": [{"node": 2}, {"node": 1}]})")), AnimationError::BindingInvalid));
}
