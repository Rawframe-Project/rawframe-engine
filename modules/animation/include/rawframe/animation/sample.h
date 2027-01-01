#pragma once

// Evaluation: a clip bound to a skeleton, sampled into a pose
// at a time, and a playhead advanced with the events it crosses. Pure and
// deterministic: the same clip, time, and advance give the same pose and
// events on every machine, with no platform trigonometry in them.

#include "rawframe/animation/clip.h"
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

/// The transforms of a skeleton's bones, in its order: the one pose
/// representation. How they are kept is its own: a bone is read and written whole.
class Pose {
public:
    Pose() = default;
    /// Of so many bones, none of them moved.
    explicit Pose(std::size_t bones) : bones_(bones) {
    }

    [[nodiscard]] std::size_t size() const noexcept {
        return bones_.size();
    }
    void resize(std::size_t bones) {
        bones_.resize(bones);
    }
    [[nodiscard]] Transform bone(std::size_t at) const noexcept {
        return bones_[at];
    }
    void set(std::size_t at, const Transform& transform) noexcept {
        bones_[at] = transform;
    }

    friend bool operator==(const Pose&, const Pose&) = default;

private:
    std::vector<Transform> bones_;
};

/// The skeleton's bind pose.
[[nodiscard]] Pose bindPose(const Skeleton& skeleton);

/// A local pose in model space: each bone composed onto its parent's, in
/// the skeleton's order, parents first (translation rotated and scaled by
/// the parent, rotations multiplied, scales multiplied).
void toModelSpace(std::span<const std::optional<BoneIndex>> parents, const Pose& local, Pose& model);

/// `a`, then `b` from where `a` left: `b`'s translation turned by `a`'s
/// rotation and added on, and the rotations multiplied. For moves, whose
/// scale is one; the result's is.
[[nodiscard]] Transform composed(const Transform& a, const Transform& b) noexcept;

/// A clip with each track's bone found in one skeleton.
class BoundClip {
public:
    /// What is worked out of the clip once: the arc from each key to the next.
    struct Arcs;

    /// Refuses (`BindingInvalid`) a clip of another skeleton than
    /// `skeletonId`, a track of a bone `skeleton` lacks, or a drift on a
    /// bone other than its root.
    [[nodiscard]] static result::Result<BoundClip>
    bind(std::shared_ptr<const Clip> clip, const Skeleton& skeleton, base::Bits128 skeletonId);

    [[nodiscard]] const Clip& clip() const noexcept {
        return *clip_;
    }
    /// The bone the clip's track at `track` animates.
    [[nodiscard]] BoneIndex bone(std::size_t track) const noexcept {
        return (*bones_)[track];
    }

    /// Writes the channels the clip animates at `time` (wrapped when the
    /// clip loops, held at its ends when it does not) over `pose`, which
    /// has the skeleton's bones; the others keep what `pose` had. Given
    /// `only` (a byte for each bone), bones whose byte is 0 are left alone.
    void sample(double time, Pose& pose, std::span<const std::uint8_t> only = {}) const;

private:
    std::shared_ptr<const Clip> clip_;
    /// Shared by its copies: every node of a graph that plays the clip.
    std::shared_ptr<const std::vector<BoneIndex>> bones_;
    std::shared_ptr<const Arcs> arcs_;
    std::size_t boneCount_ = 0;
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
