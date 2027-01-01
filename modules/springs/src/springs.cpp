#include "rawframe/springs/springs.h"

#include "rawframe/animation/errors.h"
#include "rawframe/base/assert.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <maul-anim/build.h>
#include <maul-anim/pose.h>
#include <maul-anim/skeleton.h>
#include <maul-anim/spring.h>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace rawframe::springs {

namespace {

using animation::Transform;
using Rotation = std::array<double, 4>;
using Vector = std::array<double, 3>;

/// VRM's numbers are a frame's at this rate, and they are stepped at it.
constexpr float kRate = 60;
/// Past this nobody saw what it did, and it hangs at rest.
constexpr double kUnseen = 1.0 / 3;
/// Farther than this a figure leapt, though nobody said it jumped: what it goes in a
/// second, and anyway.
constexpr double kFastest = 200;
constexpr double kAnyway = 1;
/// A bone scaled below this is a point, and so is all that hangs on it.
constexpr double kPoint = 1e-9;

std::unexpected<result::Error> unmade(std::string_view why) {
    return result::fail(result::ErrorClass::InvalidArgument,
                        animation::kAnimationDomain,
                        animation::code(animation::AnimationError::BindingInvalid),
                        why);
}

Rotation multiplied(const Rotation& a, const Rotation& b) noexcept {
    return {(a[3] * b[0]) + (a[0] * b[3]) + (a[1] * b[2]) - (a[2] * b[1]),
            (a[3] * b[1]) - (a[0] * b[2]) + (a[1] * b[3]) + (a[2] * b[0]),
            (a[3] * b[2]) + (a[0] * b[1]) - (a[1] * b[0]) + (a[2] * b[3]),
            (a[3] * b[3]) - (a[0] * b[0]) - (a[1] * b[1]) - (a[2] * b[2])};
}

Rotation inverted(const Rotation& turn) noexcept {
    return {-turn[0], -turn[1], -turn[2], turn[3]};
}

Vector turned(const Rotation& by, const Vector& v) noexcept {
    const Vector kAcross{2 * ((by[1] * v[2]) - (by[2] * v[1])),
                         2 * ((by[2] * v[0]) - (by[0] * v[2])),
                         2 * ((by[0] * v[1]) - (by[1] * v[0]))};
    return {v[0] + (by[3] * kAcross[0]) + (by[1] * kAcross[2]) - (by[2] * kAcross[1]),
            v[1] + (by[3] * kAcross[1]) + (by[2] * kAcross[0]) - (by[0] * kAcross[2]),
            v[2] + (by[3] * kAcross[2]) + (by[0] * kAcross[1]) - (by[1] * kAcross[0])};
}

/// `child`, which stands in the space `parent` does, in `parent`'s own.
Transform within(const Transform& parent, const Transform& child) noexcept {
    const Rotation kBack = inverted(parent.rotation);
    Vector away{};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        away[axis] = child.translation[axis] - parent.translation[axis];
    }
    Transform made{.translation = turned(kBack, away), .rotation = multiplied(kBack, child.rotation)};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        // On a bone scaled to nought everything stands where it does, and has no size.
        const double kShare = std::abs(parent.scale[axis]) < kPoint ? 0 : 1 / parent.scale[axis];
        made.translation[axis] *= kShare;
        made.scale[axis] = child.scale[axis] * kShare;
    }
    return made;
}

/// The way back from `within`.
Transform onto(const Transform& parent, const Transform& child) noexcept {
    Transform made{.translation = turned(parent.rotation,
                                         {parent.scale[0] * child.translation[0],
                                          parent.scale[1] * child.translation[1],
                                          parent.scale[2] * child.translation[2]}),
                   .rotation = multiplied(parent.rotation, child.rotation)};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        made.translation[axis] += parent.translation[axis];
        made.scale[axis] = parent.scale[axis] * child.scale[axis];
    }
    return made;
}

/// Some of the way from `from` to `to`, along the shorter arc; unit.
Rotation toward(const Rotation& from, const Rotation& to, double share) noexcept {
    double along = 0;
    for (std::size_t each = 0; each < 4; ++each) {
        along += from[each] * to[each];
    }
    Rotation made{};
    double square = 0;
    for (std::size_t each = 0; each < 4; ++each) {
        made[each] = from[each] + (share * ((along < 0 ? -to[each] : to[each]) - from[each]));
        square += made[each] * made[each];
    }
    for (double& each : made) {
        each /= std::sqrt(square);
    }
    return made;
}

maniVec3 asTheirs(const Vector& from) noexcept {
    return {.x = static_cast<float>(from[0]), .y = static_cast<float>(from[1]), .z = static_cast<float>(from[2])};
}

maniQuat asTheirs(const Rotation& from) noexcept {
    return {.x = static_cast<float>(from[0]),
            .y = static_cast<float>(from[1]),
            .z = static_cast<float>(from[2]),
            .w = static_cast<float>(from[3])};
}

/// The one place where a bone of ours becomes one of theirs.
maniTransform asTheirs(const Transform& from) noexcept {
    return {
        .translation = asTheirs(from.translation), .rotation = asTheirs(from.rotation), .scale = asTheirs(from.scale)};
}

/// Memory as the library asks for it: a file's alignment is the strictest.
class Bytes {
public:
    explicit Bytes(std::size_t size) : words_((size + sizeof(Word) - 1) / sizeof(Word)), size_(size) {
    }
    [[nodiscard]] void* data() noexcept {
        return words_.data();
    }
    [[nodiscard]] const void* data() const noexcept {
        return words_.data();
    }
    [[nodiscard]] std::size_t size() const noexcept {
        return size_;
    }

private:
    struct alignas(64) Word {
        std::array<std::byte, 64> bytes;
    };
    std::vector<Word> words_;
    std::size_t size_;
};

struct Destroyed {
    void operator()(maniBuilder* builder) const noexcept {
        maniDestroyBuilder(builder);
    }
};
using Builder = std::unique_ptr<maniBuilder, Destroyed>;

/// The file `builder` built last.
std::optional<Bytes> built(const Builder& builder) {
    std::size_t size = 0;
    static_cast<void>(maniBuilder_CopyBuilt(builder.get(), nullptr, 0, &size));
    Bytes made{size};
    if (size == 0 || maniBuilder_CopyBuilt(builder.get(), made.data(), size, &size) != mani_success) {
        return std::nullopt;
    }
    return made;
}

maniSpringJointSource jointOf(const animation::SpringJoint& joint, std::uint32_t bone) {
    // Theirs is a way and how hard.
    const double kPull = std::hypot(joint.gravity[0], joint.gravity[1], joint.gravity[2]);
    maniSpringJointSource made{};
    made.bone = bone;
    made.hitRadius = static_cast<float>(joint.radius);
    made.stiffness = static_cast<float>(joint.stiffness);
    made.gravityPower = static_cast<float>(kPull);
    made.gravityDirection =
        kPull > 0 ? asTheirs(Vector{joint.gravity[0] / kPull, joint.gravity[1] / kPull, joint.gravity[2] / kPull})
                  : maniVec3{.x = 0, .y = -1, .z = 0};
    made.drag = static_cast<float>(joint.drag);
    made.dragGrowth = static_cast<float>(joint.dragGrowth);
    made.limit = maniSpringLimitNone;
    made.limitRotation = maniQuat{.x = 0, .y = 0, .z = 0, .w = 1};
    if (joint.limit.has_value()) {
        constexpr double kDegree = std::numbers::pi / 180;
        constexpr std::array<maniSpringLimit, 3> kShapes = {
            maniSpringLimitCone, maniSpringLimitHinge, maniSpringLimitSpherical};
        made.limit = kShapes.at(static_cast<std::size_t>(joint.limit->shape));
        made.limitAngle = static_cast<float>(joint.limit->angle * kDegree);
        made.limitYaw = static_cast<float>(joint.limit->yaw * kDegree);
        made.limitRotation = asTheirs(joint.limit->rotation);
    }
    return made;
}

} // namespace

/// The library is given the bones its springs need and no other: the chains', the
/// colliders' and the centers', each under the nearest of them above it. So what a figure
/// costs goes by its springs and not by its skeleton.
struct SpringSet::Made {
    Bytes skeletonFile{0};
    Bytes springsFile{0};
    maniSkeleton skeleton{};
    maniSpringSet springs{};
    /// By the library's order of bones: the bone it is of the skeleton, and the nearest
    /// kept one above.
    struct Kept {
        std::size_t bone = 0;
        std::optional<std::size_t> above;
        /// For a chain's tip, which is no bone of the skeleton: where it stands to the last.
        std::optional<maniTransform> tip;
    };
    std::vector<Kept> kept;
    /// Every bone that goes with the chains, parents first: the nearest kept one above,
    /// and for a bone that swings its place in the library's order.
    struct Carried {
        std::size_t bone = 0;
        std::optional<std::size_t> above;
        std::optional<std::uint32_t> swings;
    };
    std::vector<Carried> carried;
    std::size_t bones = 0;
};

SpringSet::SpringSet(std::unique_ptr<const Made> made) noexcept : made_(std::move(made)) {
}
SpringSet::~SpringSet() = default;

result::Result<std::shared_ptr<const SpringSet>> SpringSet::make(const animation::CompiledGraph& graph) {
    RAWFRAME_CHECK(graph.hung().has_value(), "a graph that hangs springs");
    const animation::Springs& springs = *graph.hung()->springs;
    const std::span<const base::Bits128> kBones = graph.bones();
    const std::span<const std::optional<animation::BoneIndex>> kParents = graph.parents();
    const auto kBoneOf = [&kBones](base::Bits128 target) {
        return static_cast<std::size_t>(std::ranges::find(kBones, target) - kBones.begin());
    };
    std::vector<bool> keeps(kBones.size(), false);
    std::vector<bool> swings(kBones.size(), false);
    for (const animation::SpringCollider& collider : springs.colliders) {
        keeps[kBoneOf(collider.bone)] = true;
    }
    for (const animation::SpringChain& chain : springs.chains) {
        for (const base::Bits128 kBone : chain.bones) {
            keeps[kBoneOf(kBone)] = true;
            // Without a tip the last only ends the one before.
            swings[kBoneOf(kBone)] = chain.tip.has_value() || kBone != chain.bones.back();
        }
        if (chain.center.has_value()) {
            keeps[kBoneOf(*chain.center)] = true;
        }
    }
    auto made = std::make_unique<Made>();
    made->bones = kBones.size();
    animation::Pose model;
    animation::toModelSpace(kParents, graph.bindPose(), model);
    // The nearest kept bone above each, and whether one that swings is above it.
    std::vector<std::optional<std::size_t>> above(kBones.size());
    std::vector<bool> goes(kBones.size(), false);
    std::vector<std::size_t> source(kBones.size(), 0);
    std::vector<std::string> names;
    std::vector<maniBoneSource> bones;
    for (std::size_t bone = 0; bone < kBones.size(); ++bone) {
        if (kParents[bone].has_value()) {
            const std::size_t kParent = kParents[bone]->value;
            above[bone] = keeps[kParent] ? std::optional{kParent} : above[kParent];
            goes[bone] = goes[kParent] || swings[kParent];
        }
        if (!keeps[bone]) {
            continue;
        }
        source[bone] = bones.size();
        names.push_back(std::to_string(bone));
        const Transform kRest =
            above[bone].has_value() ? within(model.bones[*above[bone]], model.bones[bone]) : model.bones[bone];
        bones.push_back(
            maniBoneSource{.name = nullptr,
                           .nameLength = names.back().size(),
                           .parent = above[bone].has_value() ? static_cast<std::int32_t>(source[*above[bone]]) : -1,
                           .rest = asTheirs(kRest)});
    }
    const auto kTipName = [](std::size_t chain) {
        return "tip" + std::to_string(chain);
    };
    for (std::size_t each = 0; each < springs.chains.size(); ++each) {
        const animation::SpringChain& chain = springs.chains[each];
        if (chain.tip.has_value()) {
            names.push_back(kTipName(each));
            bones.push_back(maniBoneSource{.name = nullptr,
                                           .nameLength = names.back().size(),
                                           .parent = static_cast<std::int32_t>(source[kBoneOf(chain.bones.back())]),
                                           .rest = asTheirs(Transform{.translation = *chain.tip})});
        }
    }
    for (std::size_t each = 0; each < bones.size(); ++each) {
        bones[each].name = names[each].data();
    }
    const maniBuilderDef kDefinition = maniDefaultBuilderDef();
    maniBuilder* opened = nullptr;
    if (maniCreateBuilder(&kDefinition, &opened) != mani_success) {
        return unmade("springs have no memory to be made in");
    }
    const Builder kBuilder{opened};
    const maniSkeletonSource kSkeleton{.bones = bones.data(), .boneCount = static_cast<std::uint32_t>(bones.size())};
    auto skeletonFile =
        maniBuildSkeleton(kBuilder.get(), &kSkeleton).result == mani_success ? built(kBuilder) : std::nullopt;
    if (!skeletonFile.has_value()) {
        return unmade("springs hang on bones with a place and a turn");
    }
    made->skeletonFile = std::move(*skeletonFile);
    if (maniOpenSkeleton(made->skeletonFile.data(), made->skeletonFile.size(), &made->skeleton).result !=
        mani_success) {
        return unmade("springs hang on bones with a place and a turn");
    }
    // The library puts them in an order of its own.
    std::vector<std::uint32_t> placed(kBones.size(), 0);
    made->kept.resize(bones.size());
    for (std::size_t bone = 0; bone < kBones.size(); ++bone) {
        if (keeps[bone]) {
            const std::string& kName = names[source[bone]];
            placed[bone] = maniSkeleton_FindBone(&made->skeleton, kName.data(), kName.size());
            made->kept[placed[bone]] = {.bone = bone, .above = above[bone], .tip = std::nullopt};
        }
        if (goes[bone] || swings[bone]) {
            made->carried.push_back({.bone = bone,
                                     .above = above[bone],
                                     .swings = swings[bone] ? std::optional{placed[bone]} : std::nullopt});
        }
    }
    std::vector<maniColliderSource> colliders;
    for (const animation::SpringCollider& collider : springs.colliders) {
        constexpr std::array<maniColliderShape, 3> kShapes = {
            maniColliderSphere, maniColliderCapsule, maniColliderPlane};
        colliders.push_back(maniColliderSource{.bone = placed[kBoneOf(collider.bone)],
                                               .shape = kShapes.at(static_cast<std::size_t>(collider.shape)),
                                               .offset = asTheirs(collider.offset),
                                               .tail = asTheirs(collider.tail),
                                               .radius = static_cast<float>(collider.radius),
                                               .inside = collider.inside ? 1U : 0U});
    }
    // A group of its own for each chain.
    std::vector<maniColliderGroupSource> groups(springs.chains.size());
    std::vector<std::uint32_t> groupOf(springs.chains.size());
    std::vector<std::vector<maniSpringJointSource>> joints(springs.chains.size());
    std::vector<maniSpringSource> chains(springs.chains.size());
    for (std::size_t each = 0; each < springs.chains.size(); ++each) {
        const animation::SpringChain& chain = springs.chains[each];
        groupOf[each] = static_cast<std::uint32_t>(each);
        groups[each] = maniColliderGroupSource{.name = "",
                                               .nameLength = 0,
                                               .colliderCount = static_cast<std::uint32_t>(chain.colliders.size()),
                                               .colliders = chain.colliders.data()};
        for (std::size_t at = 0; at < chain.bones.size(); ++at) {
            const auto kOwn =
                std::ranges::find(chain.joints, at, &std::pair<std::uint32_t, animation::SpringJoint>::first);
            const animation::SpringJoint& joint = kOwn != chain.joints.end() ? kOwn->second : chain.joint;
            joints[each].push_back(jointOf(joint, placed[kBoneOf(chain.bones[at])]));
        }
        if (chain.tip.has_value()) {
            const std::string kName = kTipName(each);
            const std::uint32_t kPlaced = maniSkeleton_FindBone(&made->skeleton, kName.data(), kName.size());
            made->kept[kPlaced].tip = asTheirs(Transform{.translation = *chain.tip});
            joints[each].push_back(jointOf(chain.joint, kPlaced));
        }
        chains[each] =
            maniSpringSource{.name = "",
                             .nameLength = 0,
                             .jointCount = static_cast<std::uint32_t>(joints[each].size()),
                             .joints = joints[each].data(),
                             .colliderGroups = &groupOf[each],
                             .colliderGroupCount = 1,
                             .center = chain.center.has_value() ? placed[kBoneOf(*chain.center)] : MANI_NO_BONE};
    }
    const maniSpringSetSource kSet{.skeleton = &made->skeleton,
                                   .colliders = colliders.data(),
                                   .colliderGroups = groups.data(),
                                   .springs = chains.data(),
                                   .colliderCount = static_cast<std::uint32_t>(colliders.size()),
                                   .colliderGroupCount = static_cast<std::uint32_t>(groups.size()),
                                   .springCount = static_cast<std::uint32_t>(chains.size()),
                                   .referenceRate = kRate,
                                   .stepRate = kRate};
    auto springsFile =
        maniBuildSpringSet(kBuilder.get(), &kSet).result == mani_success ? built(kBuilder) : std::nullopt;
    if (!springsFile.has_value()) {
        return unmade("springs are of chains that can swing");
    }
    made->springsFile = std::move(*springsFile);
    if (maniOpenSpringSet(made->springsFile.data(), made->springsFile.size(), &made->springs).result != mani_success) {
        return unmade("springs are of chains that can swing");
    }
    return std::shared_ptr<const SpringSet>{new SpringSet{std::move(made)}};
}

struct Swing::State {
    explicit State(std::shared_ptr<const SpringSet> from)
        : set{std::move(from)}, poseMemory{maniSkeleton_GetPoseSize(&set->made_->skeleton)},
          stateMemory{maniSpringSet_GetStateSize(&set->made_->springs)}, bones(set->made_->kept.size()) {
        const SpringSet::Made& made = *set->made_;
        RAWFRAME_CHECK(
            maniInitPose(&made.skeleton, poseMemory.data(), poseMemory.size(), &pose) == mani_success &&
                maniInitSpringState(&made.springs, &made.skeleton, stateMemory.data(), stateMemory.size(), &state) ==
                    mani_success,
            "memory as large as the library asks for");
    }

    std::shared_ptr<const SpringSet> set;
    Bytes poseMemory;
    Bytes stateMemory;
    maniPose* pose = nullptr;
    maniSpringState* state = nullptr;
    std::vector<maniTransform> bones;
    /// The pose's as they were, by their place among the carried.
    std::vector<Transform> were;
    /// Where it was last, and how far it went since it last hung at rest, in its own
    /// measure as it was on the way: the library counts in binary32 from there.
    std::optional<Vector> last;
    std::uint32_t jumps = 0;
    Vector gone{};
};

Swing::Swing(std::shared_ptr<const SpringSet> set) : state_(std::make_unique<State>(std::move(set))) {
}
Swing::~Swing() = default;
Swing::Swing(Swing&&) noexcept = default;
Swing& Swing::operator=(Swing&&) noexcept = default;

void Swing::hang(const Around& around, double seconds, double weight, animation::Pose& model) {
    State& state = *state_;
    const SpringSet::Made& made = *state.set->made_;
    RAWFRAME_CHECK(model.bones.size() == made.bones, "a pose of the springs' skeleton");
    RAWFRAME_CHECK(around.scale > 0, "a figure with a size");
    // The way is divided and not the place, or one that grows far from the origin would
    // fly off while it stands.
    Vector went{};
    Vector air{};
    double square = 0;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        went[axis] = (around.position[axis] - state.last.value_or(around.position)[axis]) / around.scale;
        air[axis] = around.wind[axis] / around.scale;
        square += went[axis] * went[axis];
    }
    // Said the other way round, so that what is no number leaps.
    const bool kGoesOn = state.last.has_value() && state.jumps == around.jumps && seconds >= 0 && seconds <= kUnseen &&
                         std::sqrt(square) <= kAnyway + (kFastest * seconds);
    if (!kGoesOn) {
        maniSpringState_Reset(state.state);
        state.gone = {};
        went = {};
    }
    state.last = around.position;
    state.jumps = around.jumps;
    if (!(weight > 0)) {
        // Nobody sees them, so they begin at rest when they are seen again.
        state.last.reset();
        return;
    }
    for (std::size_t each = 0; each < made.kept.size(); ++each) {
        const SpringSet::Made::Kept& kept = made.kept[each];
        if (kept.tip.has_value()) {
            state.bones[each] = *kept.tip;
            continue;
        }
        const Transform& bone = model.bones[kept.bone];
        state.bones[each] = asTheirs(kept.above.has_value() ? within(model.bones[*kept.above], bone) : bone);
    }
    const auto kCount = static_cast<std::uint32_t>(state.bones.size());
    for (std::size_t axis = 0; axis < 3; ++axis) {
        state.gone[axis] += went[axis];
    }
    const maniTransform kPlace = asTheirs(Transform{.translation = state.gone, .rotation = around.rotation});
    const maniVec3 kAir = asTheirs(air);
    if (maniPose_WriteLocals(state.pose, 0, kCount, state.bones.data()) != mani_success ||
        maniSpringState_Step(
            state.state, state.pose, &kPlace, nullptr, &kAir, kGoesOn ? static_cast<float>(seconds) : 0.0F) !=
            mani_success ||
        maniSpringState_Apply(state.state, state.pose) != mani_success ||
        maniPose_ReadLocals(state.pose, 0, kCount, state.bones.data()) != mani_success) {
        // A pose or a place that is no number: shown as it came.
        state.last.reset();
        return;
    }
    state.were.clear();
    for (const SpringSet::Made::Carried& carried : made.carried) {
        state.were.push_back(model.bones[carried.bone]);
    }
    // Each bone as it stood to the one above, put onto that as it stands now.
    const double kShare = std::min(weight, 1.0);
    const auto kWas = [&](std::size_t bone) -> const Transform& {
        const auto kFound = std::ranges::lower_bound(made.carried, bone, {}, &SpringSet::Made::Carried::bone);
        return kFound != made.carried.end() && kFound->bone == bone
                   ? state.were[static_cast<std::size_t>(kFound - made.carried.begin())]
                   : model.bones[bone];
    };
    for (std::size_t each = 0; each < made.carried.size(); ++each) {
        const SpringSet::Made::Carried& carried = made.carried[each];
        Transform stands =
            carried.above.has_value() ? within(kWas(*carried.above), state.were[each]) : state.were[each];
        if (carried.swings.has_value()) {
            const maniQuat& kSwung = state.bones[*carried.swings].rotation;
            stands.rotation = toward(stands.rotation, {kSwung.x, kSwung.y, kSwung.z, kSwung.w}, kShare);
        }
        model.bones[carried.bone] = carried.above.has_value() ? onto(model.bones[*carried.above], stands) : stands;
    }
}

} // namespace rawframe::springs
