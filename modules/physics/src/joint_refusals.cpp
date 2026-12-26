#include "rawframe/physics/joint_refusals.h"

#include "rawframe/physics/joint.h"

namespace rawframe::physics {

namespace {

constexpr std::size_t kNamed = 8;

std::string_view nameOf(std::uint8_t kind) noexcept {
    constexpr std::array<std::string_view, 5> kNames = {"generic", "distance", "wheel", "pulley", "gear"};
    return kind < kNames.size() ? kNames[kind] : "unknown";
}

} // namespace

void JointRefusals::add(world::EntityHandle entity, std::uint8_t kind, JointFault fault) {
    if (named_ < kNamed) {
        ++named_;
        untold_.push_back({.entity = entity, .kind = kind, .fault = fault});
    }
}

void JointRefusals::tell(const diagnostics::Emitter& emitter, diagnostics::EventIdentity event) {
    for (const Untold& kEach : untold_) {
        emitter.log(diagnostics::Severity::Warning,
                    event,
                    "a joint could not be made, and its bodies go free of each other",
                    {diagnostics::field("entity", std::uint64_t{kEach.entity.slot}),
                     diagnostics::field("kind", nameOf(kEach.kind)),
                     diagnostics::field("field", kEach.fault.field),
                     diagnostics::field("reason", kEach.fault.why)});
    }
    untold_.clear();
}

} // namespace rawframe::physics
