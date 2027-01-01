// Springs hung on a drawn pose: a tail of three bones that hangs straight down behind a
// body, which lags as the body goes, and everything below it goes with it.

#include "rawframe/springs/springs.h"
#include "rawframe/test/files.h"
#include "rawframe/test/test.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace rawframe;
using namespace rawframe::springs;

namespace {

constexpr base::Bits128 kSkeletonId{7, 7};
constexpr base::Bits128 kClipId{2, 1};
constexpr base::Bits128 kHairId{3, 1};
/// By their places in the skeleton: a ribbon is tied to the tail's second bone, and no
/// spring names it.
constexpr std::size_t kSecond = 2;
constexpr std::size_t kTip = 3;
constexpr std::size_t kRibbon = 4;

animation::Skeleton body() {
    const auto kDown = [](std::uint64_t target, std::string name, std::optional<animation::BoneIndex> parent) {
        return animation::Bone{.target = {1, target},
                               .name = std::move(name),
                               .parent = parent,
                               .bind = {.translation = {0, parent.has_value() ? -0.2 : 1.0, 0}}};
    };
    return animation::Skeleton{.bones = {kDown(1, "body", std::nullopt),
                                         kDown(2, "tail", animation::BoneIndex{0}),
                                         kDown(3, "tail_mid", animation::BoneIndex{1}),
                                         kDown(4, "tail_tip", animation::BoneIndex{2}),
                                         kDown(5, "ribbon", animation::BoneIndex{2})}};
}

/// A body whose tail swings as `joint` has it, by the whole tail or by `chain`.
std::shared_ptr<const SpringSet> tail(const animation::SpringJoint& joint,
                                      animation::SpringChain chain = {.bones = {{1, 2}, {1, 3}, {1, 4}}}) {
    chain.joint = joint;
    const animation::Graph kGraph{
        .nodes = {animation::GraphNode{.id = 1, .node = animation::ClipNode{.clip = kClipId}},
                  animation::GraphNode{.id = 2, .node = animation::OutputNode{.pose = {.node = 1}}}},
        .modifiers = {animation::Modifier{.stage = animation::SpringStage{.springs = kHairId}}},
        .presentation = {}};
    const std::vector<animation::NamedClip> kClips{
        {kClipId, std::make_shared<const animation::Clip>(animation::Clip{.skeleton = kSkeletonId, .duration = 1.0})}};
    const std::vector<animation::NamedSprings> kSprings{
        {kHairId,
         std::make_shared<const animation::Springs>(animation::Springs{.skeleton = kSkeletonId, .chains = {chain}})}};
    const auto kCompiled = test::needed(
        animation::CompiledGraph::compile(kGraph, body(), kSkeletonId, kClips, {}, {}, nullptr, kSprings), "a graph");
    return test::needed(SpringSet::make(*kCompiled), "a tail");
}

/// The body as it stands, its tail's second bone scaled to `middle`.
animation::Pose standing(double middle = 1) {
    std::vector<std::optional<animation::BoneIndex>> parents;
    for (const animation::Bone& bone : body().bones) {
        parents.push_back(bone.parent);
    }
    animation::Pose local = animation::bindPose(body());
    animation::Transform second = local.bone(kSecond);
    second.scale = {middle, middle, middle};
    local.set(kSecond, second);
    animation::Pose model;
    animation::toModelSpace(parents, local, model);
    return model;
}

double apart(const animation::Transform& one, const animation::Transform& other) {
    return std::hypot(one.translation[0] - other.translation[0],
                      one.translation[1] - other.translation[1],
                      one.translation[2] - other.translation[2]);
}

/// The pose after `seconds` at `rate` pictures a second, the body going forward at
/// `speed` in a wind from its left.
animation::Pose
after(const std::shared_ptr<const SpringSet>& set, double seconds, int rate, double speed, double wind) {
    Swing swing{set};
    animation::Pose shown;
    const int kPictures = static_cast<int>(std::lround(seconds * rate));
    for (int picture = 0; picture <= kPictures; ++picture) {
        shown = standing();
        swing.hang({.position = {0, 0, speed * picture / rate}, .wind = {wind, 0, 0}}, 1.0 / rate, 1, shown);
    }
    return shown;
}

} // namespace

RAWFRAME_TEST(ATailStreamsBackAlikeAtEveryRateAndKeepsItsLength) {
    const auto kSet = tail({.stiffness = 0.3, .drag = 0.4, .gravity = {0, -0.3, 0}});
    const animation::Pose kSlow = after(kSet, 2, 60, 4, 0);
    const animation::Pose kFast = after(kSet, 2, 144, 4, 0);
    std::printf("the tip hangs %.1f cm behind at 60 pictures a second, %.1f at 144\n",
                -100 * kSlow.bone(kTip).translation[2],
                -100 * kFast.bone(kTip).translation[2]);
    RAWFRAME_EXPECT(kSlow.bone(kTip).translation[2] < -0.05);
    RAWFRAME_EXPECT(apart(kSlow.bone(kTip), kFast.bone(kTip)) < 0.002);
    RAWFRAME_EXPECT(std::abs(apart(kSlow.bone(kTip), kSlow.bone(kSecond)) - 0.2) < 1e-6);
    // What is tied to it goes with it, as far off as ever and no other way round.
    RAWFRAME_EXPECT(apart(kSlow.bone(kRibbon), kSlow.bone(kTip)) < 1e-6 && kSlow.bone(kRibbon).translation[2] < -0.05);
}

RAWFRAME_TEST(WindCarriesATailItsWay) {
    const auto kSet = tail({.stiffness = 0.3, .drag = 0.4, .gravity = {0, -0.3, 0}});
    RAWFRAME_EXPECT(after(kSet, 2, 60, 0, 5).bone(kTip).translation[0] > 0.05);
    // As fast as the air, it feels none.
    Swing swing{kSet};
    animation::Pose shown;
    for (int picture = 0; picture <= 120; ++picture) {
        shown = standing();
        swing.hang({.position = {5.0 * picture / 60, 0, 0}, .wind = {5, 0, 0}}, 1.0 / 60, 1, shown);
    }
    RAWFRAME_EXPECT(apart(shown.bone(kTip), standing().bone(kTip)) < 0.005);
}

RAWFRAME_TEST(AFigureThatGrowsWhereItStandsIsNotThrownThroughTheAir) {
    // Far from the origin, where a place by the figure's own measure would go far.
    Swing swing{tail({.stiffness = 0.3, .drag = 0.4, .gravity = {0, -0.3, 0}})};
    animation::Pose shown;
    for (int picture = 0; picture <= 60; ++picture) {
        shown = standing();
        swing.hang({.position = {100, 0, -100}, .scale = 1 + (picture / 60.0)}, 1.0 / 60, 1, shown);
        RAWFRAME_EXPECT(apart(shown.bone(kTip), standing().bone(kTip)) < 1e-6);
    }
}

RAWFRAME_TEST(WhatHangsOnABoneScaledToNoughtIsAtItsPlace) {
    Swing swing{tail({.stiffness = 0.3, .drag = 0.4, .gravity = {0, -0.3, 0}})};
    animation::Pose shown;
    for (int picture = 0; picture <= 60; ++picture) {
        const bool kHidden = picture >= 20 && picture < 40;
        shown = standing(kHidden ? 0 : 1);
        swing.hang({.position = {0, 0, picture / 15.0}}, 1.0 / 60, 1, shown);
        if (kHidden) {
            RAWFRAME_EXPECT(apart(shown.bone(kTip), shown.bone(kSecond)) < 1e-9);
            RAWFRAME_EXPECT(apart(shown.bone(kRibbon), shown.bone(kSecond)) < 1e-9);
            RAWFRAME_EXPECT(shown.bone(kRibbon).scale == (std::array<double, 3>{}));
        }
    }
    // It swings on, as long as ever.
    RAWFRAME_EXPECT(shown.bone(kTip).translation[2] < -0.03);
    RAWFRAME_EXPECT(std::abs(apart(shown.bone(kTip), shown.bone(kSecond)) - 0.2) < 1e-6);
}

RAWFRAME_TEST(ATailTurnsNoFartherThanItsLimit) {
    const auto kSet = tail({.stiffness = 0, .drag = 0.9, .limit = animation::SpringLimit{.angle = 20}});
    const animation::Pose kShown = after(kSet, 1, 60, 20, 0);
    const double kBack = -(kShown.bone(kSecond).translation[2] - kShown.bone(1).translation[2]);
    RAWFRAME_EXPECT(kBack > 0.2 * std::sin(0.30) && kBack < 0.2 * std::sin(0.36));
}

RAWFRAME_TEST(ALockOfOneBoneSwingsByItsTip) {
    // The tail's tip, which no chain of bones alone could swing.
    const auto kSet = tail({.stiffness = 0.3, .drag = 0.4}, {.bones = {{1, 4}}, .tip = {{0, -0.2, 0}}});
    const animation::Pose kShown = after(kSet, 1, 60, 4, 0);
    const animation::Transform tip = kShown.bone(kTip);
    RAWFRAME_EXPECT(apart(tip, standing().bone(kTip)) < 1e-6);
    // It hangs down, so what it turned about the left is how far its end went back.
    RAWFRAME_EXPECT(tip.rotation[0] > 0.1);
}

RAWFRAME_TEST(ATailHangsAtRestWhereItWasNotSeenAndWhereItLeapt) {
    const auto kSet = tail({.stiffness = 1, .drag = 0.4});
    Swing swing{kSet};
    const auto kHung = [&swing](double at, double seconds, double weight, std::uint32_t jumps = 0) {
        animation::Pose shown = standing();
        swing.hang({.position = {0, 0, at}, .jumps = jumps}, seconds, weight, shown);
        return shown;
    };
    const animation::Pose kRest = standing();
    const auto kSwings = [&] {
        animation::Pose shown;
        for (int picture = 0; picture < 30; ++picture) {
            shown = kHung(0.1 * picture, 1.0 / 60, 1);
        }
        return apart(shown.bone(kTip), kRest.bone(kTip)) > 0.02;
    };
    RAWFRAME_EXPECT(apart(kHung(0, 1.0 / 60, 1).bone(kTip), kRest.bone(kTip)) < 1e-6);
    RAWFRAME_EXPECT(kSwings());
    RAWFRAME_EXPECT(apart(kHung(900, 1.0 / 60, 1).bone(kTip), kRest.bone(kTip)) < 1e-6);
    RAWFRAME_EXPECT(kSwings());
    RAWFRAME_EXPECT(apart(kHung(3, 1, 1).bone(kTip), kRest.bone(kTip)) < 1e-6);
    // Set down a step away, which no distance tells.
    RAWFRAME_EXPECT(kSwings());
    RAWFRAME_EXPECT(apart(kHung(3, 1.0 / 60, 1, 1).bone(kTip), kRest.bone(kTip)) < 1e-6);
    // By no weight the pose is left to the bit.
    RAWFRAME_EXPECT(kHung(3.1, 1.0 / 60, 0, 1) == kRest);
}
