#include "springs.h"

#include "rawframe/animation/errors.h"
#include "rawframe/document/json.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::animation_import {

namespace {

using animation::SpringCollider;
using document::Value;
using Vector = std::array<double, 3>;

constexpr std::string_view kSprings = "VRMC_springBone";
constexpr std::string_view kMoreColliders = "VRMC_springBone_extended_collider";

std::unexpected<result::Error> badSource(std::string_view why) {
    return result::fail(result::ErrorClass::InvalidArgument,
                        animation::kAnimationDomain,
                        animation::code(animation::AnimationError::BadSource),
                        why);
}

/// By the square root alone, which every machine rounds alike.
double lengthOf(const Vector& way) noexcept {
    return std::sqrt((way[0] * way[0]) + (way[1] * way[1]) + (way[2] * way[2]));
}

/// A member's number, `otherwise` where there is none, and nothing for one that is no
/// number.
std::optional<double> numberOr(const Value& of, std::string_view name, double otherwise) {
    const Value* const kMember = of.find(name);
    return kMember != nullptr ? kMember->real() : std::optional{otherwise};
}

std::optional<Vector> threeOr(const Value& of, std::string_view name, const Vector& otherwise) {
    const Value* const kMember = of.find(name);
    if (kMember == nullptr) {
        return otherwise;
    }
    Vector made{};
    if (kMember->kind() != Value::Kind::Array || kMember->items().size() != made.size()) {
        return std::nullopt;
    }
    for (std::size_t axis = 0; axis < made.size(); ++axis) {
        const std::optional<double> kEach = kMember->items()[axis].real();
        if (!kEach.has_value()) {
            return std::nullopt;
        }
        made.at(axis) = *kEach;
    }
    return made;
}

/// The place a member names in a list of `count`; nothing for one that is not in it.
std::optional<std::size_t> placeIn(const Value* value, std::size_t count) {
    const std::optional<std::int64_t> kPlace = value != nullptr ? value->integer() : std::nullopt;
    return kPlace.has_value() && *kPlace >= 0 && static_cast<std::uint64_t>(*kPlace) < count
               ? std::optional{static_cast<std::size_t>(*kPlace)}
               : std::nullopt;
}

std::span<const Value> listOf(const Value& of, std::string_view name) {
    const Value* const kList = of.find(name);
    return kList != nullptr && kList->kind() == Value::Kind::Array ? kList->items() : std::span<const Value>{};
}

const Value* within(const Value* of, std::string_view name) {
    return of != nullptr ? of->find(name) : nullptr;
}

/// A node of the glTF as the skeleton has it: the joint it is, or the nearest above it,
/// and the way from its space into that one's.
struct Held {
    const cgltf_node* joint = nullptr;
    std::size_t bone = 0;
    /// Column by column, as cgltf has it.
    std::array<double, 16> way{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

    [[nodiscard]] Vector direction(const Vector& from) const noexcept {
        Vector made{};
        for (std::size_t row = 0; row < 3; ++row) {
            made.at(row) = (way.at(row) * from[0]) + (way.at(4 + row) * from[1]) + (way.at(8 + row) * from[2]);
        }
        return made;
    }
    [[nodiscard]] Vector point(const Vector& from) const noexcept {
        Vector made = direction(from);
        for (std::size_t row = 0; row < 3; ++row) {
            made.at(row) += way.at(12 + row);
        }
        return made;
    }
    [[nodiscard]] double length(double from) const noexcept {
        return from * lengthOf({way[0], way[1], way[2]});
    }
};

std::optional<Held> heldBy(const cgltf_node* node, const std::map<const cgltf_node*, std::size_t>& bones) {
    Held made;
    for (; node != nullptr; node = node->parent) {
        if (const auto kFound = bones.find(node); kFound != bones.end()) {
            made.joint = node;
            made.bone = kFound->second;
            return made;
        }
        std::array<cgltf_float, 16> local{};
        cgltf_node_transform_local(node, local.data());
        const std::array<double, 16> kBelow = made.way;
        for (std::size_t column = 0; column < 4; ++column) {
            for (std::size_t row = 0; row < 4; ++row) {
                double sum = 0;
                for (std::size_t each = 0; each < 4; ++each) {
                    sum += static_cast<double>(local.at((each * 4) + row)) * kBelow.at((column * 4) + each);
                }
                made.way.at((column * 4) + row) = sum;
            }
        }
    }
    return std::nullopt;
}

std::optional<SpringCollider> colliderOf(const Value& value, const Held& on, base::Bits128 bone) {
    // The fuller word of the two, where a file says it.
    const Value* const kMore = within(within(value.find("extensions"), kMoreColliders), "shape");
    const Value* const kShape = kMore != nullptr ? kMore : value.find("shape");
    const Value* const kSphere = within(kShape, "sphere");
    const Value* const kCapsule = within(kShape, "capsule");
    const Value* const kPlane = within(kShape, "plane");
    const Value* const kSaid = kSphere != nullptr ? kSphere : kCapsule != nullptr ? kCapsule : kPlane;
    if (kSaid == nullptr) {
        return std::nullopt;
    }
    const auto kOffset = threeOr(*kSaid, "offset", {});
    const auto kRadius = numberOr(*kSaid, "radius", 0);
    const auto kTail = threeOr(*kSaid, kSaid == kPlane ? "normal" : "tail", {0, 0, kSaid == kPlane ? 1.0 : 0.0});
    if (!kOffset.has_value() || !kRadius.has_value() || !kTail.has_value()) {
        return std::nullopt;
    }
    const Value* const kInside = kSaid->find("inside");
    SpringCollider made{.bone = bone, .offset = on.point(*kOffset)};
    if (kSaid == kPlane) {
        made.shape = SpringCollider::Shape::Plane;
        made.tail = on.direction(*kTail);
        const double kLength = lengthOf(made.tail);
        if (!(kLength > 0)) {
            return std::nullopt;
        }
        for (double& each : made.tail) {
            each /= kLength;
        }
        return made;
    }
    made.radius = on.length(*kRadius);
    made.inside = kInside != nullptr && kInside->truth().value_or(false);
    if (kSaid == kCapsule) {
        made.shape = SpringCollider::Shape::Capsule;
        made.tail = on.point(*kTail);
    }
    return made;
}

std::optional<animation::SpringJoint> jointOf(const Value& value) {
    const auto kStiffness = numberOr(value, "stiffness", 1);
    const auto kDrag = numberOr(value, "dragForce", 0.5);
    const auto kPower = numberOr(value, "gravityPower", 0);
    const auto kWay = threeOr(value, "gravityDir", {0, -1, 0});
    const auto kRadius = numberOr(value, "hitRadius", 0);
    if (!kStiffness.has_value() || !kDrag.has_value() || !kPower.has_value() || !kWay.has_value() ||
        !kRadius.has_value()) {
        return std::nullopt;
    }
    animation::SpringJoint made{.stiffness = *kStiffness, .drag = *kDrag, .radius = *kRadius};
    for (std::size_t axis = 0; *kPower != 0 && axis < 3; ++axis) {
        made.gravity.at(axis) = kWay->at(axis) * *kPower;
    }
    return made;
}

} // namespace

result::Result<std::optional<animation::Springs>> springsOf(const cgltf_data& data,
                                                            const std::map<const cgltf_node*, std::size_t>& bones,
                                                            const animation::Skeleton& skeleton,
                                                            base::Bits128 skeletonId) {
    const std::span<const cgltf_extension> kExtensions{data.data_extensions, data.data_extensions_count};
    const auto kFound = std::ranges::find_if(kExtensions, [](const cgltf_extension& each) {
        return each.name != nullptr && each.name == kSprings;
    });
    if (kFound == kExtensions.end() || kFound->data == nullptr) {
        return std::nullopt;
    }
    const auto kRead = document::parse(kFound->data);
    if (!kRead.has_value()) {
        return badSource("a glTF's spring bones are not JSON this importer reads");
    }
    if (const Value* const kVersion = kRead->find("specVersion");
        kVersion == nullptr || kVersion->text() == nullptr || *kVersion->text() != "1.0") {
        return badSource("a glTF's spring bones are of VRMC_springBone 1.0");
    }
    const auto kNodeOf = [&data](const Value* value) -> const cgltf_node* {
        const auto kPlace = placeIn(value, data.nodes_count);
        return kPlace.has_value() ? &data.nodes[*kPlace] : nullptr;
    };
    animation::Springs made{.skeleton = skeletonId, .colliders = {}, .chains = {}};
    for (const Value& each : listOf(*kRead, "colliders")) {
        const auto kOn = heldBy(kNodeOf(each.find("node")), bones);
        const auto kMade = kOn.has_value() ? colliderOf(each, *kOn, skeleton.bones[kOn->bone].target) : std::nullopt;
        if (!kMade.has_value()) {
            return badSource("a spring bones' collider is a sphere, a capsule or a plane on a joint of the skin, or "
                             "below one");
        }
        made.colliders.push_back(*kMade);
    }
    const std::span<const Value> kGroups = listOf(*kRead, "colliderGroups");
    for (const Value& spring : listOf(*kRead, "springs")) {
        const std::span<const Value> kJoints = listOf(spring, "joints");
        // One alone has nothing to swing, and a tool may leave it there.
        if (kJoints.size() < 2) {
            continue;
        }
        animation::SpringChain chain;
        for (std::size_t at = 0; at < kJoints.size(); ++at) {
            const cgltf_node* const kNode = kNodeOf(kJoints[at].find("node"));
            const auto kOn = heldBy(kNode, bones);
            if (kOn.has_value() && kOn->joint == kNode) {
                chain.bones.push_back(skeleton.bones[kOn->bone].target);
            } else if (kOn.has_value() && at + 1 == kJoints.size() &&
                       skeleton.bones[kOn->bone].target == chain.bones.back()) {
                // The end is often a node no corner is bound to, and so no joint.
                chain.tip = kOn->point({});
                break;
            } else {
                return badSource("a spring bones' chain is of joints of the skin, but for a last node below them");
            }
            if (at + 1 == kJoints.size()) {
                break;
            }
            const auto kJoint = jointOf(kJoints[at]);
            if (!kJoint.has_value()) {
                return badSource("a spring bones' joint has numbers for its stiffness, drag, gravity and radius");
            }
            if (at == 0) {
                chain.joint = *kJoint;
            } else if (*kJoint != chain.joint) {
                chain.joints.emplace_back(static_cast<std::uint32_t>(at), *kJoint);
            }
        }
        for (const Value& group : listOf(spring, "colliderGroups")) {
            const auto kGroup = placeIn(&group, kGroups.size());
            if (!kGroup.has_value()) {
                return badSource("a spring bones' chain names collider groups the file has");
            }
            for (const Value& each : listOf(kGroups[*kGroup], "colliders")) {
                const auto kCollider = placeIn(&each, made.colliders.size());
                if (!kCollider.has_value()) {
                    return badSource("a spring bones' collider group names colliders the file has");
                }
                chain.colliders.push_back(static_cast<std::uint32_t>(*kCollider));
            }
        }
        std::ranges::sort(chain.colliders);
        const auto kAgain = std::ranges::unique(chain.colliders);
        chain.colliders.erase(kAgain.begin(), kAgain.end());
        if (const Value* const kCenter = spring.find("center"); kCenter != nullptr) {
            const cgltf_node* const kNode = kNodeOf(kCenter);
            const auto kBone = bones.find(kNode);
            if (kBone == bones.end()) {
                return badSource("a spring bones' center is a joint of the skin");
            }
            chain.center = skeleton.bones[kBone->second].target;
        }
        made.chains.push_back(std::move(chain));
    }
    if (made.chains.empty()) {
        return std::nullopt;
    }
    RAWFRAME_TRY(animation::validate(made));
    RAWFRAME_TRY(animation::fits(made, skeleton, skeletonId));
    return made;
}

} // namespace rawframe::animation_import
