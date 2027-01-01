// Springs: one text for each, anything else refused; and only on the skeleton they fit.

#include "rawframe/animation/errors.h"
#include "rawframe/animation/springs.h"
#include "rawframe/test/mutations.h"
#include "rawframe/test/test.h"

#include <array>
#include <cstdint>
#include <functional>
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

constexpr base::Bits128 kSkeletonId{7, 7};
constexpr base::Bits128 kRump{1, 1};
constexpr base::Bits128 kNeck{1, 2};
constexpr std::array<base::Bits128, 3> kTail{{{2, 1}, {2, 2}, {2, 3}}};
constexpr std::array<base::Bits128, 2> kMane{{{3, 1}, {3, 2}}};

/// A horse's rump with a tail of three bones, and a neck with a lock of the mane.
Skeleton horse() {
    const auto kBone = [](base::Bits128 target, std::string name, std::uint32_t parent) {
        return Bone{.target = target, .name = std::move(name), .parent = BoneIndex{parent}, .bind = {}};
    };
    return Skeleton{.bones = {Bone{.target = kRump, .name = "rump", .parent = std::nullopt, .bind = {}},
                              kBone(kNeck, "neck", 0),
                              kBone(kTail[0], "tail", 0),
                              kBone(kTail[1], "tail_mid", 2),
                              kBone(kTail[2], "tail_end", 3),
                              kBone(kMane[0], "mane", 1),
                              kBone(kMane[1], "mane_end", 5)}};
}

/// All a document can say: each shape and limit, a tip, a center, and a bone of its own numbers.
Springs hair() {
    const double kHalf = 0.5;
    return Springs{
        .skeleton = kSkeletonId,
        .colliders = {SpringCollider{.bone = kRump, .offset = {0, 0.1, 0}, .radius = 0.3},
                      SpringCollider{.shape = SpringCollider::Shape::Capsule,
                                     .bone = kNeck,
                                     .tail = {0, 0.4, 0},
                                     .radius = 0.09,
                                     .inside = true},
                      SpringCollider{.shape = SpringCollider::Shape::Plane, .bone = kRump, .tail = {0, 1, 0}}},
        .chains = {
            SpringChain{.bones = {kTail.begin(), kTail.end()},
                        .tip = {{0, 0.25, 0}},
                        .joint = {.gravity = {0, -0.2, 0},
                                  .radius = 0.02,
                                  .limit = SpringLimit{.shape = SpringLimit::Shape::Cone, .angle = 42}},
                        .colliders = {0, 2},
                        .center = kRump,
                        .joints = {{1,
                                    SpringJoint{.stiffness = 0.5,
                                                .drag = 1,
                                                .dragGrowth = 0.05,
                                                .limit = SpringLimit{.shape = SpringLimit::Shape::Spherical,
                                                                     .angle = 30,
                                                                     .yaw = 10,
                                                                     .rotation = {kHalf, kHalf, kHalf, kHalf}}}}}},
            SpringChain{.bones = {kMane.begin(), kMane.end()},
                        .joint = {.limit = SpringLimit{.shape = SpringLimit::Shape::Hinge, .angle = 180}}}}};
}

} // namespace

RAWFRAME_TEST(SpringsHaveOneText) {
    const auto kText = writeSprings(hair());
    RAWFRAME_EXPECT(kText.has_value());
    if (!kText.has_value()) {
        return;
    }
    const auto kRead = readSprings(*kText);
    RAWFRAME_EXPECT(kRead.has_value() && *kRead == hair());
    const test::WrittenRun kRun = test::readOnlyAsWritten(
        *kText,
        "\"{}[],:.-+eE0123456789 \n",
        [](std::string_view text) {
            return readSprings(text);
        },
        [](const Springs& read) {
            return writeSprings(read);
        });
    RAWFRAME_EXPECT(kRun.read > 0 && kRun.differing == 0);
}

RAWFRAME_TEST(SpringsOutOfTheirRulesAreRefused) {
    const std::vector<std::function<void(Springs&)>> kWrongs = {[](Springs& each) {
                                                                    each.chains.clear();
                                                                },
                                                                [](Springs& each) {
                                                                    each.chains[1].bones.pop_back();
                                                                },
                                                                [](Springs& each) {
                                                                    each.chains[0].tip = {{0, 0, 0}};
                                                                },
                                                                [](Springs& each) {
                                                                    each.chains[1].bones[1] = kTail[1];
                                                                },
                                                                [](Springs& each) {
                                                                    each.chains[0].colliders = {2, 0};
                                                                },
                                                                [](Springs& each) {
                                                                    each.chains[0].colliders = {3};
                                                                },
                                                                [](Springs& each) {
                                                                    each.chains[0].joint.drag = 1.1;
                                                                },
                                                                [](Springs& each) {
                                                                    each.chains[0].joint.dragGrowth = -0.1;
                                                                },
                                                                [](Springs& each) {
                                                                    each.chains[0].joint.stiffness = -1;
                                                                },
                                                                [](Springs& each) {
                                                                    each.chains[0].joint.limit->yaw = 1;
                                                                },
                                                                [](Springs& each) {
                                                                    each.chains[0].joints[0].first = 3;
                                                                },
                                                                [](Springs& each) {
                                                                    each.chains[0].joints[0].second =
                                                                        each.chains[0].joint;
                                                                },
                                                                [](Springs& each) {
                                                                    each.colliders[0].tail = {0, 1, 0};
                                                                },
                                                                [](Springs& each) {
                                                                    each.colliders[2].tail = {0, 2, 0};
                                                                },
                                                                [](Springs& each) {
                                                                    each.colliders[2].inside = true;
                                                                }};
    for (const auto& wrong : kWrongs) {
        Springs made = hair();
        wrong(made);
        RAWFRAME_EXPECT(refusedWith(writeSprings(made), AnimationError::SpringsInvalid));
    }
    RAWFRAME_EXPECT(refusedWith(writeSprings(hair(), {.maximumBones = 4}), AnimationError::OverLimit));
    RAWFRAME_EXPECT(refusedWith(writeSprings(hair(), {.maximumColliders = 2}), AnimationError::OverLimit));
}

RAWFRAME_TEST(SpringsFitOnlyTheirSkeleton) {
    RAWFRAME_EXPECT(fits(hair(), horse(), kSkeletonId).has_value());
    RAWFRAME_EXPECT(refusedWith(fits(hair(), horse(), {7, 8}), AnimationError::BindingInvalid));
    const std::vector<std::function<void(Springs&)>> kWrongs = {
        [](Springs& each) {
            each.colliders[0].bone = {9, 9};
        },
        [](Springs& each) {
            each.chains[1].bones[1] = {9, 9};
        },
        // Up the tail rather than down, and a center beside the chain.
        [](Springs& each) {
            each.chains[0].bones = {kTail[1], kTail[0]};
            each.chains[0].joints.clear();
        },
        [](Springs& each) {
            each.chains[0].center = kNeck;
        }};
    for (const auto& wrong : kWrongs) {
        Springs made = hair();
        wrong(made);
        RAWFRAME_EXPECT(refusedWith(fits(made, horse(), kSkeletonId), AnimationError::BindingInvalid));
    }
}
