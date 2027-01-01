#pragma once

// A clip's samples: how they are made of its keys, when it is cooked or as it is bound, and
// what of the keys stays.

#include "rawframe/animation/clip.h"
#include "rawframe/animation/skeleton.h"
#include "rawframe/result/result.h"
#include "rig.h"

#include <memory>
#include <span>
#include <vector>

namespace rawframe::animation {

struct ClipSamples {
    Bytes file{0};
    maniClip clip{};
};

/// The bone each of `clip`'s tracks animates. Refuses what `BoundClip::bind` says.
[[nodiscard]] result::Result<std::vector<BoneIndex>>
bonesOf(const Clip& clip, const Skeleton& skeleton, base::Bits128 skeletonId);

/// `clip` without the tracks that have samples alone: what is played from keys are the
/// fields it animates, its bones' tracks that step, and the way its root goes, which is
/// taken in doubles. `bones`, its tracks', becomes the kept ones'.
[[nodiscard]] Clip playedFromKeys(const Clip& clip, std::vector<BoneIndex>& bones);

/// The samples of a clip with every track, on the skeleton whose bind pose is `rest`.
[[nodiscard]] result::Result<std::shared_ptr<const ClipSamples>>
samplesOf(const Clip& clip, std::span<const BoneIndex> bones, const Pose& rest);

/// Whether `samples` are as long as `clip` and go on as it does.
[[nodiscard]] bool matches(const ClipSamples& samples, const Clip& clip) noexcept;

} // namespace rawframe::animation
