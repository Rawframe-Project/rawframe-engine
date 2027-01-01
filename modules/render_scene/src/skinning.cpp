#include "skinning.h"

#include <algorithm>
#include <cstddef>

namespace rawframe::render_scene {

namespace {

/// The bones' lists a scene keeps found joints for, at most: past it, all
/// are found again, as a game whose graphs come and go would otherwise
/// grow it without end.
constexpr std::size_t kMostJointMaps = 256;

} // namespace

bool paletteInto(std::span<const Matrix> now,
                 std::span<const Matrix> before,
                 std::size_t room,
                 std::vector<Matrix>& palette,
                 SceneDraw& draw) {
    const bool kPosedBefore = before.size() == now.size();
    if (palette.size() + (now.size() * (kPosedBefore ? 2 : 1)) > room) {
        return false;
    }
    draw.palette = static_cast<std::uint32_t>(palette.size());
    draw.joints = static_cast<std::uint32_t>(now.size());
    draw.previousPalette = draw.palette;
    palette.insert(palette.end(), now.begin(), now.end());
    if (kPosedBefore) {
        draw.previousPalette = static_cast<std::uint32_t>(palette.size());
        palette.insert(palette.end(), before.begin(), before.end());
    }
    return true;
}

Skinning::Joined*
Skinning::joinedTo(std::uint64_t mesh, std::span<const mesh::Joint> joints, std::span<const base::Bits128> bones) {
    // Found once; checked each time, as another skeleton's bones may come
    // to lie where a list that went lay. A skin naming a bone the skeleton
    // lacks is found again each time, and drawn unposed.
    const std::pair kKey{mesh, bones.data()};
    auto found = joints_.find(kKey);
    const auto kStill = [&](const std::vector<std::uint32_t>& each) {
        if (each.size() != joints.size()) {
            return false;
        }
        for (std::size_t joint = 0; joint < each.size(); ++joint) {
            if (each[joint] >= bones.size() || bones[each[joint]] != joints[joint].bone) {
                return false;
            }
        }
        return true;
    };
    if (found == joints_.end() || !kStill(found->second.bones)) {
        if (found == joints_.end() && joints_.size() == kMostJointMaps) {
            joints_.clear();
        }
        Joined made;
        made.bones.reserve(joints.size());
        for (const mesh::Joint& kJoint : joints) {
            const auto kBone = std::ranges::find(bones, kJoint.bone);
            made.bones.push_back(static_cast<std::uint32_t>(kBone - bones.begin()));
        }
        found = joints_.insert_or_assign(kKey, std::move(made)).first;
    }
    const bool kAll = std::ranges::all_of(found->second.bones, [&](std::uint32_t bone) {
        return bone < bones.size();
    });
    return kAll ? &found->second : nullptr;
}

bool Skinning::pose(std::uint64_t mesh,
                    std::span<const mesh::Joint> joints,
                    std::span<const base::Bits128> bones,
                    const animation::Pose& pose,
                    std::vector<Matrix>& palette) {
    Joined* const kJoined = pose.size() == bones.size() ? joinedTo(mesh, joints, bones) : nullptr;
    if (kJoined == nullptr) {
        return false;
    }
    if (kJoined->skin == nullptr || !kJoined->skin->fits(pose)) {
        std::vector<animation::SkinJoint> named;
        named.reserve(joints.size());
        for (std::size_t joint = 0; joint < joints.size(); ++joint) {
            named.push_back({.bone = kJoined->bones[joint], .inverseBind = joints[joint].inverseBind});
        }
        kJoined->skin = animation::Skin::make(pose, named);
    }
    if (kJoined->skin == nullptr) {
        return false;
    }
    const std::size_t kFirst = palette.size();
    palette.resize(kFirst + joints.size());
    kJoined->skin->palette(pose, std::span{palette}.subspan(kFirst));
    return true;
}

} // namespace rawframe::render_scene
