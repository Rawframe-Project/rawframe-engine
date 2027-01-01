#pragma once

// Evaluation: a clip bound to a skeleton, sampled into a pose
// at a time, and a playhead advanced with the events it crosses. Pure and
// deterministic: the same clip, time, and advance give the same pose and
// events on every machine, with no platform trigonometry in them.

#include "rawframe/animation/clip.h"
#include "rawframe/animation/pose.h"
#include "rawframe/animation/skeleton.h"
#include "rawframe/base/bits128.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace rawframe::animation {

/// `a`, then `b` from where `a` left: `b`'s translation turned by `a`'s
/// rotation and added on, and the rotations multiplied. For moves, whose
/// scale is one; the result's is.
[[nodiscard]] Transform composed(const Transform& a, const Transform& b) noexcept;

/// A clip's samples, made for one skeleton (`packed.h`).
struct ClipSamples;

/// A clip on one skeleton, its bones' tracks sampled at an even rate for Maul Anim to
/// play: the one their keys lie on, or so many times it that no bone turns far from one
/// sample to the next. Between two samples a bone goes the straight way, and the samples
/// are compressed: a point a meter from its joint lies within some tenth of a millimeter
/// of its curve by each of the two. A track that steps has no samples and is played from
/// its keys, so that nobody sees a bone on the way of a step.
class BoundClip {
public:
    /// `rest` is the bind pose of `skeleton`. Refuses
    /// (`BindingInvalid`) a clip of another skeleton than `skeletonId`, a track of a bone
    /// `skeleton` lacks, a drift on a bone other than its root, or a clip whose numbers
    /// single precision cannot hold. `samples` are those of a cooked clip, refused where
    /// they are of another skeleton; without them they are made here, of its keys.
    [[nodiscard]] static result::Result<BoundClip> bind(std::shared_ptr<const Clip> clip,
                                                        const Skeleton& skeleton,
                                                        base::Bits128 skeletonId,
                                                        const Pose& rest,
                                                        std::shared_ptr<const ClipSamples> samples = nullptr);

    /// The clip with the tracks that are played from keys alone: its properties', its
    /// root's and those that step.
    [[nodiscard]] const Clip& clip() const noexcept {
        return *clip_;
    }
    /// The bone that `clip()`'s track at `track` animates.
    [[nodiscard]] BoneIndex bone(std::size_t track) const noexcept {
        return (*bones_)[track];
    }

    /// Writes the skeleton as the clip has it at `time` (wrapped when the clip loops,
    /// held at its ends when it does not) into `pose`, one of the skeleton: what the clip
    /// does not animate is at rest, and all of an additive clip's are differences. Given
    /// `only`, bones in the library's order, every other bone of a clip that is not
    /// additive is at rest. `pose` does not stand after it.
    void sample(double time, Pose& pose, std::span<const std::uint32_t> only = {}) const;

private:
    std::shared_ptr<const Clip> clip_;
    /// Shared by its copies: every node of a graph that plays the clip.
    std::shared_ptr<const std::vector<BoneIndex>> bones_;
    std::shared_ptr<const ClipSamples> samples_;
    /// Which of `clip()`'s tracks step; null for none.
    std::shared_ptr<const std::vector<std::size_t>> steps_;
};

/// A curve's value at `time`: one track's keys, as its clip wraps or holds
/// them. A rotation is unit.
[[nodiscard]] std::array<double, 4> sampleTrack(const Clip& clip, const Track& track, double time);

/// A curve's value at the end of a period: at its duration, which for a
/// looping clip is where the wrap arrives, its first key moved by the
/// track's drift, rather than the start of the next period.
[[nodiscard]] std::array<double, 4> sampleTrackAtEnd(const Clip& clip, const Track& track);

/// An event the playhead crossed: its place in the clip's events, and
/// whether it was crossed playing backwards.
struct EventCrossing {
    std::size_t event = 0;
    bool reverse = false;

    friend bool operator==(const EventCrossing&, const EventCrossing&) = default;
};

struct Advance {
    /// Where the playhead is now: in [0, duration) when the clip loops, in
    /// [0, duration] when it does not.
    double time = 0.0;
    /// More crossings than the limit allowed: the rest were not reported,
    /// and the advance says so rather than dropping them unseen.
    bool overflowed = false;
};

/// Moves a playhead at `time` by `delta` seconds (backwards when negative)
/// and appends each event crossed, in the order crossed, at most
/// `maximumCrossings` of them. Forwards, an
/// event fires once for each time the playhead passes it in (from, to];
/// backwards, in [to, from). A looping clip wraps as often as `delta` says;
/// a clamped one stops at its ends. Moving a playhead any other way is a
/// seek, which fires nothing.
[[nodiscard]] Advance advance(const Clip& clip,
                              double time,
                              double delta,
                              std::vector<EventCrossing>& crossed,
                              std::size_t maximumCrossings = 256);

} // namespace rawframe::animation
