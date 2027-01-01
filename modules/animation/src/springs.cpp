#include "rawframe/animation/springs.h"

#include "rawframe/animation/errors.h"
#include "rawframe/document/json.h"
#include "text.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace rawframe::animation {

namespace {

using document::Value;

constexpr std::array<std::string_view, 3> kShapes{"sphere", "capsule", "plane"};
constexpr std::array<std::string_view, 3> kLimits{"cone", "hinge", "spherical"};

/// The largest a length, a pull or a place of them may be.
constexpr double kMost = 1000;

std::unexpected<result::Error> invalid(std::string_view why) {
    return result::fail(
        result::ErrorClass::InvalidArgument, kAnimationDomain, code(AnimationError::SpringsInvalid), why);
}

std::unexpected<result::Error> overLimit(std::string_view why) {
    return result::fail(result::ErrorClass::InvalidArgument, kAnimationDomain, code(AnimationError::OverLimit), why);
}

std::unexpected<result::Error> unbound(std::string_view why) {
    return result::fail(
        result::ErrorClass::InvalidArgument, kAnimationDomain, code(AnimationError::BindingInvalid), why);
}

/// From nought to `most`; no for what is no number.
bool within(double number, double most) noexcept {
    return number >= 0 && number <= most;
}

bool near(const std::array<double, 3>& place) noexcept {
    return std::ranges::all_of(place, [](double each) {
        return std::abs(each) <= kMost;
    });
}

bool inForm(const SpringCollider& collider) noexcept {
    const auto& [kX, kY, kZ] = collider.tail;
    const double kLength = (kX * kX) + (kY * kY) + (kZ * kZ);
    if (collider.bone == base::Bits128{} || !near(collider.offset) || !near(collider.tail) ||
        !within(collider.radius, kMost)) {
        return false;
    }
    switch (collider.shape) {
    case SpringCollider::Shape::Sphere:
        return kLength == 0;
    case SpringCollider::Shape::Capsule:
        return true;
    case SpringCollider::Shape::Plane:
        return std::abs(kLength - 1) <= 2e-6 && collider.radius == 0 && !collider.inside;
    }
    return false;
}

bool inForm(const SpringJoint& joint) noexcept {
    if (!within(joint.stiffness, kMost) || !within(joint.drag, 1) || !within(joint.dragGrowth, kMost) ||
        !near(joint.gravity) || !within(joint.radius, kMost)) {
        return false;
    }
    return !joint.limit.has_value() ||
           (within(joint.limit->angle, 180) && within(joint.limit->yaw, 90) && unit(joint.limit->rotation) &&
            (joint.limit->shape == SpringLimit::Shape::Spherical || joint.limit->yaw == 0));
}

Value three(const std::array<double, 3>& numbers) {
    return arrayOf({numbers[0], numbers[1], numbers[2], 0}, 3);
}

Value valueOf(const SpringCollider& collider) {
    Value made = Value::object();
    made.add("shape", Value::string(std::string{kShapes[static_cast<std::size_t>(collider.shape)]}));
    made.add("bone", Value::string(hexOf(collider.bone)));
    made.add("offset", three(collider.offset));
    if (collider.shape != SpringCollider::Shape::Sphere) {
        made.add("tail", three(collider.tail));
    }
    if (collider.shape != SpringCollider::Shape::Plane) {
        made.add("radius", Value::real(collider.radius));
    }
    if (collider.inside) {
        made.add("inside", Value::boolean(true));
    }
    return made;
}

void addJoint(const SpringJoint& joint, Value& to) {
    to.add("stiffness", Value::real(joint.stiffness));
    to.add("drag", Value::real(joint.drag));
    if (joint.dragGrowth != 0) {
        to.add("dragGrowth", Value::real(joint.dragGrowth));
    }
    to.add("gravity", three(joint.gravity));
    to.add("radius", Value::real(joint.radius));
    if (!joint.limit.has_value()) {
        return;
    }
    Value limit = Value::object();
    limit.add("shape", Value::string(std::string{kLimits[static_cast<std::size_t>(joint.limit->shape)]}));
    limit.add("angle", Value::real(joint.limit->angle));
    if (joint.limit->shape == SpringLimit::Shape::Spherical) {
        limit.add("yaw", Value::real(joint.limit->yaw));
    }
    if (joint.limit->rotation != SpringLimit{}.rotation) {
        limit.add("rotation", arrayOf(joint.limit->rotation, 4));
    }
    to.add("limit", std::move(limit));
}

Value valueOf(const SpringChain& chain) {
    Value bones = Value::array();
    for (const base::Bits128 kBone : chain.bones) {
        bones.push(Value::string(hexOf(kBone)));
    }
    Value made = Value::object();
    made.add("bones", std::move(bones));
    if (chain.tip.has_value()) {
        made.add("tip", three(*chain.tip));
    }
    addJoint(chain.joint, made);
    if (!chain.colliders.empty()) {
        Value colliders = Value::array();
        for (const std::uint32_t kEach : chain.colliders) {
            colliders.push(Value::integer(kEach));
        }
        made.add("colliders", std::move(colliders));
    }
    if (chain.center.has_value()) {
        made.add("center", Value::string(hexOf(*chain.center)));
    }
    if (!chain.joints.empty()) {
        Value joints = Value::array();
        for (const auto& [place, joint] : chain.joints) {
            Value each = Value::object();
            each.add("at", Value::integer(place));
            addJoint(joint, each);
            joints.push(std::move(each));
        }
        made.add("joints", std::move(joints));
    }
    return made;
}

/// What a list of the document holds, each by `read`, one more than `most` at the
/// longest; nothing where there is no list, and none for one that is not what `read`
/// takes.
template <typename Read> auto listOf(const Value* value, std::size_t most, Read read) {
    std::optional<std::vector<typename decltype(read(*value))::value_type>> made{std::in_place};
    if (value == nullptr) {
        return made;
    }
    if (value->kind() != Value::Kind::Array) {
        made.reset();
        return made;
    }
    for (const Value& each : value->items()) {
        auto one = made->size() <= most ? read(each) : std::nullopt;
        if (!one.has_value()) {
            if (made->size() <= most) {
                made.reset();
            }
            break;
        }
        made->push_back(std::move(*one));
    }
    return made;
}

std::optional<std::array<double, 3>> threeOf(const Value* value) {
    const auto kNumbers = numbersOf(value, 3);
    return kNumbers.has_value() ? std::optional{std::array{(*kNumbers)[0], (*kNumbers)[1], (*kNumbers)[2]}}
                                : std::nullopt;
}

std::optional<std::uint32_t> placeIn(const Value& value) {
    const std::optional<std::int64_t> kPlace = value.integer();
    return kPlace.has_value() && *kPlace >= 0 && *kPlace <= static_cast<std::int64_t>(SpringLimits{}.maximumBones)
               ? std::optional{static_cast<std::uint32_t>(*kPlace)}
               : std::nullopt;
}

// What these leave out, a member too many or one at what it would be without, is not
// written again and so is not in the one form.

std::optional<SpringCollider> colliderOf(const Value& value) {
    const auto kShape = placeOf(kShapes, value.find("shape"));
    const auto kBone = bits128Of(value.find("bone"));
    const auto kOffset = threeOf(value.find("offset"));
    const Value* tail = value.find("tail");
    const Value* radius = value.find("radius");
    const auto kTail = tail != nullptr ? threeOf(tail) : std::optional{std::array<double, 3>{}};
    const auto kRadius = radius != nullptr ? numberOf(radius) : std::optional{0.0};
    if (!kShape.has_value() || !kBone.has_value() || !kOffset.has_value() || !kTail.has_value() ||
        !kRadius.has_value()) {
        return std::nullopt;
    }
    const Value* inside = value.find("inside");
    return SpringCollider{.shape = static_cast<SpringCollider::Shape>(*kShape),
                          .bone = *kBone,
                          .offset = *kOffset,
                          .tail = *kTail,
                          .radius = *kRadius,
                          .inside = inside != nullptr && inside->truth().value_or(false)};
}

std::optional<SpringLimit> limitOf(const Value& value) {
    const auto kShape = placeOf(kLimits, value.find("shape"));
    const auto kAngle = numberOf(value.find("angle"));
    const Value* yaw = value.find("yaw");
    const Value* rotation = value.find("rotation");
    const auto kYaw = yaw != nullptr ? numberOf(yaw) : std::optional{0.0};
    const auto kRotation = rotation != nullptr ? numbersOf(rotation, 4) : std::optional{SpringLimit{}.rotation};
    if (!kShape.has_value() || !kAngle.has_value() || !kYaw.has_value() || !kRotation.has_value()) {
        return std::nullopt;
    }
    return SpringLimit{
        .shape = static_cast<SpringLimit::Shape>(*kShape), .angle = *kAngle, .yaw = *kYaw, .rotation = *kRotation};
}

std::optional<SpringJoint> jointOf(const Value& value) {
    const auto kStiffness = numberOf(value.find("stiffness"));
    const auto kDrag = numberOf(value.find("drag"));
    const Value* growth = value.find("dragGrowth");
    const auto kGrowth = growth != nullptr ? numberOf(growth) : std::optional{0.0};
    const auto kGravity = threeOf(value.find("gravity"));
    const auto kRadius = numberOf(value.find("radius"));
    const Value* limit = value.find("limit");
    SpringJoint made;
    if (limit != nullptr) {
        made.limit = limitOf(*limit);
    }
    if (!kStiffness.has_value() || !kDrag.has_value() || !kGrowth.has_value() || !kGravity.has_value() ||
        !kRadius.has_value() || (limit != nullptr && !made.limit.has_value())) {
        return std::nullopt;
    }
    made.stiffness = *kStiffness;
    made.drag = *kDrag;
    made.dragGrowth = *kGrowth;
    made.gravity = *kGravity;
    made.radius = *kRadius;
    return made;
}

std::optional<SpringChain> chainOf(const Value& value, const SpringLimits& limits) {
    auto bones = listOf(value.find("bones"), limits.maximumBones, [](const Value& each) {
        return bits128Of(&each);
    });
    auto joint = jointOf(value);
    auto colliders = listOf(value.find("colliders"), limits.maximumColliders, placeIn);
    auto joints = listOf(value.find("joints"),
                         limits.maximumBones,
                         [](const Value& each) -> std::optional<std::pair<std::uint32_t, SpringJoint>> {
                             const Value* at = each.find("at");
                             const auto kAt = at != nullptr ? placeIn(*at) : std::nullopt;
                             auto made = jointOf(each);
                             if (!kAt.has_value() || !made.has_value()) {
                                 return std::nullopt;
                             }
                             return std::pair{*kAt, std::move(*made)};
                         });
    const Value* tip = value.find("tip");
    const auto kTip = threeOf(tip);
    const Value* center = value.find("center");
    const auto kCenter = bits128Of(center);
    if (!bones.has_value() || !joint.has_value() || !colliders.has_value() || !joints.has_value() ||
        (tip != nullptr && !kTip.has_value()) || (center != nullptr && !kCenter.has_value())) {
        return std::nullopt;
    }
    return SpringChain{.bones = std::move(*bones),
                       .tip = kTip,
                       .joint = std::move(*joint),
                       .colliders = std::move(*colliders),
                       .center = kCenter,
                       .joints = std::move(*joints)};
}

/// Whether `above` is `bone` or lies over it.
bool atOrAbove(const Skeleton& skeleton, BoneIndex above, BoneIndex bone) {
    // A parent comes before its child.
    while (bone.value > above.value && skeleton.bones[bone.value].parent.has_value()) {
        bone = *skeleton.bones[bone.value].parent;
    }
    return bone == above;
}

} // namespace

result::Status validate(const Springs& springs, const SpringLimits& limits) {
    std::size_t bones = 0;
    for (const SpringChain& chain : springs.chains) {
        bones += chain.bones.size();
    }
    if (springs.colliders.size() > limits.maximumColliders || springs.chains.size() > limits.maximumChains ||
        bones > limits.maximumBones) {
        return overLimit("springs have more colliders, chains or bones than their limit");
    }
    if (springs.skeleton == base::Bits128{} || springs.chains.empty()) {
        return invalid("springs name their skeleton and have a chain");
    }
    if (!std::ranges::all_of(springs.colliders, [](const SpringCollider& each) {
            return inForm(each);
        })) {
        return invalid("a springs' collider is a sphere, a capsule with its tail, or a plane with the way it faces, on "
                       "a bone, its numbers to a thousand");
    }
    std::set<base::Bits128> swung;
    for (const SpringChain& chain : springs.chains) {
        // How many of its bones swing: all but one that is only the end.
        const std::size_t kSwing = chain.bones.size() - (chain.tip.has_value() || chain.bones.empty() ? 0 : 1);
        if (kSwing == 0 || chain.center == base::Bits128{}) {
            return invalid("a springs' chain has two bones, or one and its tip, or more, and its center, if any, is a "
                           "bone");
        }
        if (chain.tip.has_value() && (!near(*chain.tip) || *chain.tip == std::array<double, 3>{})) {
            return invalid("a chain's tip is away from its last bone, by a thousand at most");
        }
        for (const base::Bits128 kBone : chain.bones) {
            if (kBone == base::Bits128{} || !swung.insert(kBone).second) {
                return invalid("each bone is in one chain of its springs, once");
            }
        }
        for (std::size_t at = 0; at < chain.colliders.size(); ++at) {
            if (chain.colliders[at] >= springs.colliders.size() ||
                (at > 0 && chain.colliders[at - 1] >= chain.colliders[at])) {
                return invalid("a chain's colliders are places in its springs' list, in order, each once");
            }
        }
        if (!inForm(chain.joint)) {
            return invalid("a chain swings by a stiffness, a gravity and a radius to a thousand, a drag to one, and a "
                           "limit of its shape");
        }
        for (std::size_t at = 0; at < chain.joints.size(); ++at) {
            const auto& [place, joint] = chain.joints[at];
            if (place >= kSwing || (at > 0 && chain.joints[at - 1].first >= place) || !inForm(joint) ||
                joint == chain.joint) {
                return invalid("a chain's joints are bones of it that swing, in order, that swing otherwise than it");
            }
        }
    }
    return {};
}

result::Result<std::string> writeSprings(const Springs& springs, const SpringLimits& limits) {
    RAWFRAME_TRY(validate(springs, limits));
    Value made = Value::object();
    made.add("formatVersion", Value::integer(1));
    made.add("kind", Value::string("animation.springs"));
    made.add("skeleton", Value::string(hexOf(springs.skeleton)));
    if (!springs.colliders.empty()) {
        Value colliders = Value::array();
        for (const SpringCollider& each : springs.colliders) {
            colliders.push(valueOf(each));
        }
        made.add("colliders", std::move(colliders));
    }
    Value chains = Value::array();
    for (const SpringChain& each : springs.chains) {
        chains.push(valueOf(each));
    }
    made.add("chains", std::move(chains));
    return document::write(made);
}

result::Result<Springs> readSprings(std::string_view text, const SpringLimits& limits) {
    auto parsed = document::parse(text);
    if (!parsed.has_value()) {
        return std::unexpected<result::Error>{std::move(parsed).error()};
    }
    const Value* version = parsed->find("formatVersion");
    const Value* kind = parsed->find("kind");
    const auto kSkeleton = bits128Of(parsed->find("skeleton"));
    auto colliders = listOf(parsed->find("colliders"), limits.maximumColliders, colliderOf);
    auto chains = listOf(parsed->find("chains"), limits.maximumChains, [&limits](const Value& each) {
        return chainOf(each, limits);
    });
    if (version == nullptr || version->integer() != 1 || kind == nullptr || kind->text() == nullptr ||
        *kind->text() != "animation.springs" || !kSkeleton.has_value()) {
        return invalid("springs are format version 1, kind animation.springs, their skeleton, and chains");
    }
    if (!colliders.has_value()) {
        return invalid("a springs' collider is its shape, its bone, an offset, and a tail and a radius if it has them");
    }
    if (!chains.has_value()) {
        return invalid("a springs' chain is its bones, a stiffness, a drag, a gravity of three numbers and a radius");
    }
    const Springs kMade{.skeleton = *kSkeleton, .colliders = std::move(*colliders), .chains = std::move(*chains)};
    RAWFRAME_TRY_ASSIGN(const std::string kWritten, writeSprings(kMade, limits));
    if (kWritten != text) {
        return invalid("springs are not in their canonical form");
    }
    return kMade;
}

result::Status fits(const Springs& springs, const Skeleton& skeleton, base::Bits128 skeletonId) {
    if (springs.skeleton != skeletonId) {
        return unbound("springs are of the skeleton they are used with");
    }
    for (const SpringCollider& collider : springs.colliders) {
        if (!skeleton.find(collider.bone).has_value()) {
            return unbound("a springs' collider is on a bone its skeleton has");
        }
    }
    // Which chain swings each bone.
    std::vector<const SpringChain*> swung(skeleton.bones.size(), nullptr);
    for (const SpringChain& chain : springs.chains) {
        std::optional<BoneIndex> above;
        for (const base::Bits128 kEach : chain.bones) {
            const std::optional<BoneIndex> kBone = skeleton.find(kEach);
            if (!kBone.has_value()) {
                return unbound("a springs' chain is of bones its skeleton has");
            }
            if (above.has_value() && !atOrAbove(skeleton, *above, *kBone)) {
                return unbound("a springs' chain goes down its skeleton from bone to bone");
            }
            swung[kBone->value] = &chain;
            above = kBone;
        }
    }
    for (const SpringChain& chain : springs.chains) {
        if (!chain.center.has_value()) {
            continue;
        }
        std::optional<BoneIndex> bone = skeleton.find(*chain.center);
        if (!bone.has_value() || !atOrAbove(skeleton, *bone, *skeleton.find(chain.bones.front()))) {
            return unbound("a chain's center is at or above its first bone");
        }
        for (; bone.has_value(); bone = skeleton.bones[bone->value].parent) {
            if (swung[bone->value] != nullptr && swung[bone->value] != &chain) {
                return unbound("no other chain swings a chain's center");
            }
        }
    }
    return {};
}

} // namespace rawframe::animation
