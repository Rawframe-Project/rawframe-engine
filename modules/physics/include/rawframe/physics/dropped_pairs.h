#pragma once

#include "rawframe/diagnostics/emitter.h"
#include "rawframe/diagnostics/identity.h"

#include <cstdint>

namespace rawframe::physics {

/// The pairs of touching bodies a World's library had no room for, which pass
/// through each other though its step succeeds: told once a World.
class DroppedPairs {
public:
    void count(std::uint64_t dropped) noexcept {
        dropped_ = dropped;
    }

    void tell(const diagnostics::Emitter& emitter, diagnostics::EventIdentity event) {
        if (dropped_ == 0 || told_) {
            return;
        }
        told_ = true;
        emitter.log(diagnostics::Severity::Warning,
                    event,
                    "more bodies lie against each other than a World has room for, and some pass through each "
                    "other: have fewer in one place, or let what stands be fewer, larger shapes",
                    {diagnostics::field("dropped", dropped_)});
    }

private:
    std::uint64_t dropped_ = 0;
    bool told_ = false;
};

} // namespace rawframe::physics
