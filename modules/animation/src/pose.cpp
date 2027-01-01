#include "rawframe/animation/pose.h"

#include "rawframe/animation/errors.h"
#include "rig.h"

#include <algorithm>
#include <maul-anim/skin.h>
#include <new>
#include <string>
#include <utility>

namespace rawframe::animation {

Builder builderOf() {
    const maniBuilderDef kDefinition = maniDefaultBuilderDef();
    maniBuilder* opened = nullptr;
    return Builder{maniCreateBuilder(&kDefinition, &opened) == mani_success ? opened : nullptr};
}

std::optional<Bytes> built(const Builder& builder) {
    std::size_t size = 0;
    static_cast<void>(maniBuilder_CopyBuilt(builder.get(), nullptr, 0, &size));
    Bytes made{size};
    if (size == 0 || maniBuilder_CopyBuilt(builder.get(), made.data(), size, &size) != mani_success) {
        return std::nullopt;
    }
    return made;
}

maniTransform asTheirs(const Transform& from) noexcept {
    const auto kVector = [](const std::array<double, 3>& each) {
        return maniVec3{
            .x = static_cast<float>(each[0]), .y = static_cast<float>(each[1]), .z = static_cast<float>(each[2])};
    };
    return {.translation = kVector(from.translation),
            .rotation = {.x = static_cast<float>(from.rotation[0]),
                         .y = static_cast<float>(from.rotation[1]),
                         .z = static_cast<float>(from.rotation[2]),
                         .w = static_cast<float>(from.rotation[3])},
            .scale = kVector(from.scale)};
}

Transform asOurs(const maniTransform& from) noexcept {
    return {.translation = {from.translation.x, from.translation.y, from.translation.z},
            .rotation = {from.rotation.x, from.rotation.y, from.rotation.z, from.rotation.w},
            .scale = {from.scale.x, from.scale.y, from.scale.z}};
}

void Pose::Freed::operator()(maniPose* pose) const noexcept {
    ::operator delete(static_cast<void*>(pose), std::align_val_t{MANI_POSE_ALIGNMENT});
}

Pose::Pose() noexcept = default;
Pose::~Pose() = default;
Pose::Pose(Pose&& other) noexcept = default;
Pose& Pose::operator=(Pose&& other) noexcept = default;

Pose::Pose(std::shared_ptr<const PoseSkeleton> rig) : rig_(std::move(rig)) {
    const std::size_t kSize = maniSkeleton_GetPoseSize(&rig_->skeleton);
    void* const kMemory = ::operator new(kSize, std::align_val_t{MANI_POSE_ALIGNMENT});
    maniPose* made = nullptr;
    const maniResult kMade = maniInitPose(&rig_->skeleton, kMemory, kSize, &made);
    // The pose lives at the memory's beginning.
    pose_.reset(made != nullptr ? made : static_cast<maniPose*>(kMemory));
    must(kMade);
}

Pose::Pose(const Pose& other) {
    *this = other;
}

Pose& Pose::operator=(const Pose& other) {
    if (this == &other) {
        return *this;
    }
    if (other.pose_ == nullptr) {
        rig_.reset();
        pose_.reset();
        return *this;
    }
    Posing::as(*this, other);
    if (maniPose_IsDifference(other.pose_.get())) {
        // What kind it is goes with a blend alone.
        Posing::blend(other, other, 0, *this);
        return *this;
    }
    if (maniPose_IsDifference(pose_.get())) {
        must(maniPose_SetRest(pose_.get(), &rig_->skeleton));
    }
    std::array<maniTransform, 64> some{};
    const auto kBones = static_cast<std::uint32_t>(other.size());
    for (std::uint32_t first = 0; first < kBones; first += static_cast<std::uint32_t>(some.size())) {
        const std::uint32_t kCount = std::min(kBones - first, static_cast<std::uint32_t>(some.size()));
        must(maniPose_ReadLocals(other.pose_.get(), first, kCount, some.data()));
        must(maniPose_WriteLocals(pose_.get(), first, kCount, some.data()));
    }
    if (maniPose_IsModelCurrent(other.pose_.get())) {
        stand();
    }
    return *this;
}

std::size_t Pose::size() const noexcept {
    return pose_ != nullptr ? maniPose_GetBoneCount(pose_.get()) : 0;
}

Transform Pose::bone(std::size_t at) const noexcept {
    return asOurs(maniPose_GetLocal(pose_.get(), rig_->places[at]));
}

void Pose::set(std::size_t at, const Transform& transform) noexcept {
    maniPose_SetLocal(pose_.get(), rig_->places[at], asTheirs(transform));
}

bool Pose::stands() const noexcept {
    return pose_ == nullptr || maniPose_IsModelCurrent(pose_.get());
}

void Pose::stand() noexcept {
    if (stands()) {
        return;
    }
    must(maniPose_ComputeModel(pose_.get(), &rig_->skeleton));
}

Transform Pose::standing(std::size_t at) const noexcept {
    RAWFRAME_CHECK(stands(), "a pose that stands");
    return asOurs(maniPose_GetModelTransform(pose_.get(), rig_->places[at]));
}

void Pose::standing(std::span<std::array<float, 12>> into) const noexcept {
    static_assert(sizeof(maniAffine) == sizeof(std::array<float, 12>));
    std::array<maniAffine, 64> some{};
    for (std::size_t first = 0; first < into.size(); first += some.size()) {
        const std::size_t kCount = std::min(into.size() - first, some.size());
        must(maniPose_ReadModels(
            pose_.get(), static_cast<std::uint32_t>(first), static_cast<std::uint32_t>(kCount), some.data()));
        for (std::size_t each = 0; each < kCount; ++each) {
            std::ranges::copy(some[each].m, into[first + each].begin());
        }
    }
}

void Posing::blend(const Pose& from, const Pose& to, double share, Pose& into) {
    as(into, to);
    const float kShare = weightOf(share);
    const std::array<maniBlendLayer, 2> kLayers = {{
        {.pose = theirs(from), .weight = 1.0F - kShare, .boneWeights = nullptr},
        {.pose = theirs(to), .weight = kShare, .boneWeights = nullptr},
    }};
    must(maniSkeleton_BlendPoses(&into.rig_->skeleton, kLayers.data(), 2, MANI_BLEND_THRESHOLD, theirs(into)));
}

bool Pose::alike(const Pose& other) const noexcept {
    return rig_ == other.rig_ ||
           (rig_ != nullptr && other.rig_ != nullptr &&
            maniSkeleton_GetIdentity(&rig_->skeleton) == maniSkeleton_GetIdentity(&other.rig_->skeleton));
}

void Pose::between(const Pose& from, const Pose& to, double share) {
    if (to.pose_ == nullptr || !from.alike(to)) {
        *this = to;
        stand();
        return;
    }
    Posing::blend(from, to, share, *this);
    stand();
}

bool operator==(const Pose& a, const Pose& b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t bone = 0; bone < a.size(); ++bone) {
        if (a.bone(bone) != b.bone(bone)) {
            return false;
        }
    }
    return true;
}

result::Result<Pose> bindPose(const Skeleton& skeleton) {
    const auto kRefused = [] {
        return result::fail(result::ErrorClass::InvalidArgument,
                            kAnimationDomain,
                            code(AnimationError::SkeletonInvalid),
                            "a skeleton's bones have a place and a turn that single precision holds");
    };
    if (skeleton.bones.empty()) {
        return Pose{};
    }
    // Before any other call: the library stops on a processor its instructions are not for.
    if (!maniCheckCpu(nullptr)) {
        return result::fail(result::ErrorClass::Unsupported,
                            kAnimationDomain,
                            code(AnimationError::ProcessorUnsupported),
                            "animation needs a processor with AVX2 and FMA");
    }
    // By their place: two bones may have one name, and the library wants each its own.
    std::vector<std::string> names;
    std::vector<maniBoneSource> bones;
    names.reserve(skeleton.bones.size());
    for (const Bone& bone : skeleton.bones) {
        names.push_back(std::to_string(names.size()));
        bones.push_back({.name = names.back().data(),
                         .nameLength = names.back().size(),
                         .parent = bone.parent.has_value() ? static_cast<std::int32_t>(bone.parent->value) : -1,
                         .rest = asTheirs(bone.bind)});
    }
    const Builder kBuilder = builderOf();
    const maniSkeletonSource kSource{.bones = bones.data(), .boneCount = static_cast<std::uint32_t>(bones.size())};
    if (kBuilder == nullptr || maniBuildSkeleton(kBuilder.get(), &kSource).result != mani_success) {
        return kRefused();
    }
    auto rig = std::make_shared<PoseSkeleton>();
    std::optional<Bytes> file = built(kBuilder);
    if (!file.has_value()) {
        return kRefused();
    }
    rig->file = std::move(*file);
    if (maniOpenSkeleton(rig->file.data(), rig->file.size(), &rig->skeleton).result != mani_success) {
        return kRefused();
    }
    rig->places.reserve(names.size());
    for (const std::string& name : names) {
        rig->places.push_back(maniSkeleton_FindBone(&rig->skeleton, name.data(), name.size()));
    }
    return Posing::of(std::move(rig));
}

struct Skin::Made {
    std::shared_ptr<const PoseSkeleton> rig;
    Bytes file{0};
    maniSkin skin{};
};

Skin::Skin(std::shared_ptr<const Made> made) noexcept : made_(std::move(made)) {
}

std::shared_ptr<const Skin> Skin::make(const Pose& pose, std::span<const SkinJoint> joints) {
    const Builder kBuilder = builderOf();
    if (kBuilder == nullptr || pose.size() == 0) {
        return nullptr;
    }
    std::vector<std::uint32_t> bones;
    std::vector<maniAffine> inverse;
    const std::shared_ptr<const PoseSkeleton>& rig = Posing::rig(pose);
    for (const SkinJoint& joint : joints) {
        if (joint.bone >= rig->places.size()) {
            return nullptr;
        }
        bones.push_back(rig->places[joint.bone]);
        maniAffine& made = inverse.emplace_back();
        for (std::size_t column = 0; column < 4; ++column) {
            for (std::size_t row = 0; row < 3; ++row) {
                made.m[(column * 3) + row] = joint.inverseBind[(column * 4) + row];
            }
        }
    }
    const maniSkinSource kSource{.skeleton = &rig->skeleton,
                                 .joints = bones.data(),
                                 .inverseBinds = inverse.data(),
                                 .jointCount = static_cast<std::uint32_t>(bones.size())};
    if (maniBuildSkin(kBuilder.get(), &kSource).result != mani_success) {
        return nullptr;
    }
    std::optional<Bytes> file = built(kBuilder);
    if (!file.has_value()) {
        return nullptr;
    }
    auto made = std::make_shared<Made>();
    made->rig = rig;
    made->file = std::move(*file);
    if (maniOpenSkin(made->file.data(), made->file.size(), &made->skin).result != mani_success) {
        return nullptr;
    }
    return std::shared_ptr<const Skin>{new Skin{std::move(made)}};
}

bool Skin::fits(const Pose& pose) const noexcept {
    return Posing::rig(pose) == made_->rig;
}

void Skin::palette(const Pose& pose, std::span<std::array<float, 16>> into) const noexcept {
    // Written packed into the same room, then spread from the last on.
    static_assert(sizeof(maniAffine) == 12 * sizeof(float));
    auto* const kPacked = reinterpret_cast<maniAffine*>(into.data());
    must(maniPose_ComputePalette(Posing::theirs(pose),
                                 &made_->rig->skeleton,
                                 &made_->skin,
                                 kPacked,
                                 static_cast<std::uint32_t>(into.size()),
                                 nullptr));
    for (std::size_t joint = into.size(); joint-- > 0;) {
        const maniAffine kJoint = kPacked[joint];
        for (std::size_t column = 0; column < 4; ++column) {
            for (std::size_t row = 0; row < 3; ++row) {
                into[joint][(column * 4) + row] = kJoint.m[(column * 3) + row];
            }
            into[joint][(column * 4) + 3] = column == 3 ? 1.0F : 0.0F;
        }
    }
}

} // namespace rawframe::animation
