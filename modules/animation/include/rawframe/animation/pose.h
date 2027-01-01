#pragma once

// A pose: where a skeleton's bones stand, from the clip to the skin. It is Maul
// Anim's own, in binary32 and with the same bits on every platform, so no step on
// that way makes another form of it. Nobody outside this module sees the library.

#include "rawframe/animation/skeleton.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

struct maniPose;

namespace rawframe::animation {

/// A skeleton as the library has it.
struct PoseSkeleton;

/// Its bones are in their skeleton's order, whatever the library's is.
class Pose {
public:
    /// Of no skeleton.
    Pose() noexcept;
    ~Pose();
    Pose(const Pose& other);
    Pose& operator=(const Pose& other);
    Pose(Pose&& other) noexcept;
    Pose& operator=(Pose&& other) noexcept;

    /// How many bones it has.
    [[nodiscard]] std::size_t size() const noexcept;

    /// A bone to its parent.
    [[nodiscard]] Transform bone(std::size_t at) const noexcept;
    void set(std::size_t at, const Transform& transform) noexcept;

    /// Works out where each bone stands in the model, which a change leaves undone. Half of
    /// what a pose costs, so a pose that is only blended is left without it. Nothing for one
    /// that stands.
    void stand() noexcept;
    [[nodiscard]] bool stands() const noexcept;
    /// A bone in the model, once the pose stands. Under a parent scaled by more on one
    /// axis than on another a bone may be sheared, which this leaves out.
    [[nodiscard]] Transform standing(std::size_t at) const noexcept;
    /// The same of every bone, as its three axes and its place, in an order that is the
    /// same for all poses of one skeleton and need not be the skeleton's.
    void standing(std::span<std::array<float, 12>> into) const noexcept;

    /// Whether the two are of one skeleton: the same bones with the same rest, and not
    /// only as many.
    [[nodiscard]] bool alike(const Pose& other) const noexcept;

    /// `share` of the way from `from` to `to`, neither of them this one: each bone to its
    /// parent, by the shorter turn, so a limb keeps its length. Between two skeletons
    /// there is no way, and it is `to`. It stands.
    void between(const Pose& from, const Pose& to, double share);

    /// The same bones, each to its parent the same.
    friend bool operator==(const Pose& a, const Pose& b) noexcept;

private:
    friend struct Posing;

    struct Freed {
        void operator()(maniPose* pose) const noexcept;
    };
    explicit Pose(std::shared_ptr<const PoseSkeleton> rig);

    std::shared_ptr<const PoseSkeleton> rig_;
    std::unique_ptr<maniPose, Freed> pose_;
};

/// The skeleton's bind pose; it stands. Refuses
/// (`SkeletonInvalid`) a skeleton whose numbers binary32 cannot hold. Of no bones, a pose of
/// no skeleton. `ProcessorUnsupported` on x86-64 without AVX2 and FMA.
[[nodiscard]] result::Result<Pose> bindPose(const Skeleton& skeleton);

/// A joint of a skinned mesh: a bone by its place in a pose, and the matrix, column by
/// column, that takes a vertex from the mesh into that bone.
struct SkinJoint {
    std::uint32_t bone = 0;
    std::array<float, 16> inverseBind{};
};

/// A mesh's joints on one skeleton, to be posed by any pose of it.
class Skin {
public:
    /// Nothing for joints that name a bone `pose` lacks, or whose matrices are no numbers.
    [[nodiscard]] static std::shared_ptr<const Skin> make(const Pose& pose, std::span<const SkinJoint> joints);

    /// Whether `pose` is of the skeleton it was made for.
    [[nodiscard]] bool fits(const Pose& pose) const noexcept;
    /// Writes the matrix of each joint, column by column, for `pose`, which fits and
    /// stands, into `into`, one a joint.
    void palette(const Pose& pose, std::span<std::array<float, 16>> into) const noexcept;

private:
    struct Made;
    explicit Skin(std::shared_ptr<const Made> made) noexcept;
    std::shared_ptr<const Made> made_;
};

} // namespace rawframe::animation
