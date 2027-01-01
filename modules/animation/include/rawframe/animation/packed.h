#pragma once

// A cooked clip: its document with the tracks that are played from keys (its properties',
// its root's and those that step), and the samples Maul Anim plays for the others,
// compressed. They were made for one skeleton, as
// it was when the clip was cooked. A clip whose skeleton is not beside it, as a mod's may
// be another game's, has its whole document and no samples, which are made as it loads.
//
//   4  "RFCL"
//   4  the generation, 1
//   4  how long the document is, in bytes
//   4  how long the samples are; nought for none
//   4  how long those of the clip by its other loop are; nought where it cannot have it
//      the three, one behind the other
//
// Every number lies least byte first.

#include "rawframe/animation/clip.h"
#include "rawframe/animation/sample.h"
#include "rawframe/animation/skeleton.h"
#include "rawframe/base/bits128.h"
#include "rawframe/result/result.h"

#include <cstddef>
#include <memory>
#include <span>
#include <vector>

namespace rawframe::animation {

struct PackedClip {
    Clip clip;
    std::shared_ptr<const ClipSamples> samples;
    std::shared_ptr<const ClipSamples> other;
};

/// The cooked form of `clip`, with samples where its `skeleton` is given. Refuses a clip
/// that does not validate, and what `BoundClip::bind` refuses. The same on every machine.
[[nodiscard]] result::Result<std::vector<std::byte>>
packClip(const Clip& clip, const Skeleton* skeleton, base::Bits128 skeletonId);

/// Reads it as hostile input, exactly. Refuses (`PackedInvalid`) what is no cooked clip,
/// and one of an earlier generation by that name.
[[nodiscard]] result::Result<PackedClip> readPackedClip(std::span<const std::byte> bytes);

} // namespace rawframe::animation
