#include "rawframe/physics/body_refusals.h"

#include <cstdint>

namespace rawframe::physics {

void BodyRefusals::add(world::EntityHandle entity, std::string_view why) {
    constexpr std::size_t kNamed = 8;
    if (named_ < kNamed) {
        ++named_;
        untold_.emplace_back(entity, why);
    }
}

void BodyRefusals::tell(const diagnostics::Emitter& emitter, diagnostics::EventIdentity event) {
    for (const auto& [kEntity, kWhy] : untold_) {
        emitter.log(diagnostics::Severity::Warning,
                    event,
                    "a body could not be made, and everything passes through it",
                    {diagnostics::field("entity", std::uint64_t{kEntity.slot}), diagnostics::field("reason", kWhy)});
    }
    untold_.clear();
}

} // namespace rawframe::physics
