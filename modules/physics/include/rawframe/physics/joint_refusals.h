#pragma once

#include "rawframe/diagnostics/emitter.h"
#include "rawframe/diagnostics/identity.h"
#include "rawframe/world/entity.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace rawframe::physics {

/// Why a joint between two bodies was not made, and by which of its fields;
/// none where the library refused it for how they stand together.
struct JointFault {
    std::string_view why;
    std::string_view field;
    /// Nothing is wrong with it: it waits for room.
    bool noRoom = false;
};

/// Why a sound joint was not made in a World that holds as many as it may.
inline constexpr std::string_view kNoRoomForJoint = "it needs more joints than the World has room for";

/// A number a joint component holds, with its field's name.
template <typename Joint, typename Number> struct JointNumber {
    std::string_view name;
    Number Joint::* field;
};

/// The field of the first of `numbers` that is not finite; none where all are.
template <typename Joint, typename Number, std::size_t kCount>
[[nodiscard]] std::string_view notFinite(const Joint& joint,
                                         const std::array<JointNumber<Joint, Number>, kCount>& numbers) noexcept {
    for (const JointNumber<Joint, Number>& each : numbers) {
        if (!std::isfinite(joint.*each.field)) {
            return each.name;
        }
    }
    return {};
}

/// The joints that a step refused and the log has yet to name. One whose body
/// is not there waits for it and is none of these.
class JointRefusals {
public:
    void add(world::EntityHandle entity, std::uint8_t kind, JointFault fault);

    /// Names each once as the warning `event`; past the first eight of a
    /// World they are only counted.
    void tell(const diagnostics::Emitter& emitter, diagnostics::EventIdentity event);

private:
    struct Untold {
        world::EntityHandle entity;
        std::uint8_t kind = 0;
        JointFault fault;
    };
    std::vector<Untold> untold_;
    std::size_t named_ = 0;
};

} // namespace rawframe::physics
