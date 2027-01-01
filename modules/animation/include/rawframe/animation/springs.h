#pragma once

// Springs: the chains of bones that lag and swing behind what moves them, as hair, a
// tail or a skirt does, for one skeleton, as a document people and tools review, in one
// canonical form (its arrays shown here on one line, where the form has a number a line):
//
//   {
//     "formatVersion": 1,
//     "kind": "animation.springs",
//     "skeleton": "52771075251e7361deaecf4939c72e56",
//     "colliders": [
//       {
//         "shape": "capsule",
//         "bone": "3c1f0a9e5b7d2468ace013579bdf2468",
//         "offset": [0, 0, 0],
//         "tail": [0, 0.3, 0],
//         "radius": 0.09
//       }
//     ],
//     "chains": [
//       {
//         "bones": ["7e2b4d6f8091a3c5e7f9b1d3f5a7c9e1", "9a0c1e2f30415263748596a7b8c9dadb"],
//         "stiffness": 1,
//         "drag": 0.4,
//         "gravity": [0, -0.2, 0],
//         "radius": 0.02,
//         "limit": {
//           "shape": "cone",
//           "angle": 42
//         },
//         "colliders": [0]
//       }
//     ]
//   }
//
// The numbers mean what they mean in VRM's spring bones (`VRMC_springBone` 1.0), so a
// figure made for those moves here as it did there. A chain goes from its root to its
// end, each bone somewhere below the one before; the last is only where the one before
// it points. `stiffness` pulls each back to where the clips put it, `drag` is the share
// of its speed the air takes, from nought to one, and `gravity` pulls in the World's
// axes. `dragGrowth`, which VRM has not, is how much more of it the air takes for each
// meter a second it goes by, so that a tail hangs in a breeze, streams in a gallop and
// swings freely at rest; left out, it is nought. `radius` is how thick it is to the colliders it names by their places.
//
// A chain may say besides: `tip`, where its last bone ends, in that bone's space, for a
// skeleton with no bone there: then the last swings too, and a chain may be one bone, as
// a lock of a mane often is; `limit`, how far a bone may turn from where the clips put it;
// `center`, a bone at or above it whose own movement does not stir it; and `joints`, the
// bones of it with numbers of their own, by their places, all of them said again.

#include "rawframe/animation/skeleton.h"
#include "rawframe/base/bits128.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::animation {

/// What a chain is kept out of, or in, in its bone's space.
struct SpringCollider {
    enum class Shape : std::uint8_t {
        /// About `offset`.
        Sphere,
        /// From `offset` to `tail`.
        Capsule,
        /// Through `offset`; `tail` is the way it faces, of length one, and it has no
        /// radius.
        Plane,
    };
    Shape shape = Shape::Sphere;
    base::Bits128 bone;
    std::array<double, 3> offset{};
    /// Nought for a sphere.
    std::array<double, 3> tail{};
    double radius = 0;
    /// Keeps the chain in rather than out; no plane does.
    bool inside = false;

    friend bool operator==(const SpringCollider&, const SpringCollider&) = default;
};

/// How far a bone may turn from where the clips put it. Angles are in degrees.
struct SpringLimit {
    enum class Shape : std::uint8_t {
        /// Any way, by `angle`.
        Cone,
        /// About one axis alone, by `angle`.
        Hinge,
        /// By `angle` one way and by `yaw` across it.
        Spherical,
    };
    Shape shape = Shape::Cone;
    /// To 180.
    double angle = 0;
    /// To 90; nought but for `Spherical`.
    double yaw = 0;
    /// Turns the limit from along the bone; the clips' own way for a cone.
    std::array<double, 4> rotation{0.0, 0.0, 0.0, 1.0};

    friend bool operator==(const SpringLimit&, const SpringLimit&) = default;
};

/// How a bone of a chain swings.
struct SpringJoint {
    double stiffness = 1;
    double drag = 0.4;
    /// For each meter a second the air goes by it.
    double dragGrowth = 0;
    std::array<double, 3> gravity{};
    double radius = 0;
    std::optional<SpringLimit> limit;

    friend bool operator==(const SpringJoint&, const SpringJoint&) = default;
};

struct SpringChain {
    /// Two or more, or one or more with a tip, from the root on.
    std::vector<base::Bits128> bones;
    /// Where the last bone ends, in its space; without one it is only an end itself.
    std::optional<std::array<double, 3>> tip;
    SpringJoint joint;
    /// Places in `Springs::colliders`, in order, each once.
    std::vector<std::uint32_t> colliders;
    std::optional<base::Bits128> center;
    /// Bones that swing otherwise than `joint`, by their places, in order; the last only with a tip.
    std::vector<std::pair<std::uint32_t, SpringJoint>> joints;

    friend bool operator==(const SpringChain&, const SpringChain&) = default;
};

struct Springs {
    /// The skeleton's resource identity.
    base::Bits128 skeleton;
    std::vector<SpringCollider> colliders;
    /// No bone is in two.
    std::vector<SpringChain> chains;

    friend bool operator==(const Springs&, const Springs&) = default;
};

/// The named limit points for springs; past one is `OverLimit`.
struct SpringLimits {
    std::size_t maximumColliders = 64;
    std::size_t maximumChains = 256;
    /// Of all chains together.
    std::size_t maximumBones = 1024;
};

/// Refuses (`SpringsInvalid`, `OverLimit`) springs out of their rules.
[[nodiscard]] result::Status validate(const Springs& springs, const SpringLimits& limits = {});

[[nodiscard]] result::Result<std::string> writeSprings(const Springs& springs, const SpringLimits& limits = {});

/// Reads the canonical form only, as hostile input.
[[nodiscard]] result::Result<Springs> readSprings(std::string_view text, const SpringLimits& limits = {});

/// Refuses (`BindingInvalid`) springs of another skeleton, that name a bone it lacks, a
/// chain not in its order from the root on, or a center that is not at or above its
/// chain or that another chain swings.
[[nodiscard]] result::Status fits(const Springs& springs, const Skeleton& skeleton, base::Bits128 skeletonId);

} // namespace rawframe::animation
