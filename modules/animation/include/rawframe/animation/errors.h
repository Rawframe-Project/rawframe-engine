#pragma once

#include "rawframe/base/bits128.h"
#include "rawframe/result/error.h"

#include <cstdint>

namespace rawframe::animation {

/// The domain of every Error this module creates.
inline constexpr result::ErrorDomain kAnimationDomain{base::parseBits128Hex("9bdeec4efa9a3ad9961ce9628252c309").value};

/// Codes within kAnimationDomain.
enum class AnimationError : std::uint32_t {
    /// A skeleton document that is not one, or not in its one form: no
    /// single root, a parent after its child, a target twice, a bind pose
    /// that is not finite or a rotation that is not unit.
    SkeletonInvalid = 1,
    /// A clip document that is not one, or not in its one form: keys out of
    /// order or outside the duration, a binding twice, an interpolation its
    /// channel does not allow.
    ClipInvalid = 2,
    /// A clip that does not fit the skeleton it is bound to: another
    /// skeleton, or a bone the skeleton lacks.
    BindingInvalid = 3,
    /// More bones, tracks, keys, events, nodes, or parameters than the
    /// limits allow.
    OverLimit = 4,
    /// A graph document that is not one, or not in its one form: a node id
    /// twice, a connection to no node or round a cycle, a reference to no
    /// `float` parameter, other than one output node.
    GraphInvalid = 5,
    /// A source an importer reads that is not what it takes: not glTF 2.0,
    /// a buffer that cannot be read whole, no skin, or a rig the documents
    /// cannot hold (more than one root, a mirror, a shear).
    BadSource = 6,
    /// A source that requires an extension the importer does not support.
    UnsupportedExtension = 7,
    /// A mask document that is not one, or not in its one form: no chain, a
    /// root twice or out of order, a weight outside nought to one.
    MaskInvalid = 8,
    /// A springs document that is not one, or not in its one form: no chain, a bone in
    /// two, a collider it has not, a number past its bounds.
    SpringsInvalid = 9,
    /// A processor without the vector instructions that poses are made with.
    ProcessorUnsupported = 10,
    /// A cooked clip out of its form, or of another generation.
    PackedInvalid = 11,
};

[[nodiscard]] constexpr result::ErrorCode code(AnimationError error) noexcept {
    return result::ErrorCode{static_cast<std::uint32_t>(error)};
}

} // namespace rawframe::animation
