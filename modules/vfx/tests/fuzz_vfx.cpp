// Coverage-guided fuzzing of a particle effect document, which a mod's
// Build can hold and a client plays. What the reader takes names only
// emitters and parameters the effect has, and no emitter born of itself.

#include "rawframe/vfx/vfx.h"

#include <cstdint>
#include <cstdlib>
#include <string_view>

using namespace rawframe;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const auto kVfx = vfx::readVfx({reinterpret_cast<const char*>(data), size});
    if (!kVfx.has_value()) {
        return 0;
    }
    const auto kHeld = [&](const vfx::Drawn& value) {
        return value.minimum <= value.maximum &&
               (!value.parameter.has_value() || *value.parameter < kVfx->parameters.size());
    };
    for (const vfx::Emitter& kEmitter : kVfx->emitters) {
        if (!kHeld(kEmitter.lifetime) || !kHeld(kEmitter.speed) || !kHeld(kEmitter.size)) {
            std::abort();
        }
        if (kEmitter.brightnessParameter.has_value() && *kEmitter.brightnessParameter >= kVfx->parameters.size()) {
            std::abort();
        }
        for (const vfx::Force& kForce : kEmitter.forces) {
            if (kForce.strengthParameter.has_value() && *kForce.strengthParameter >= kVfx->parameters.size()) {
                std::abort();
            }
        }
        std::size_t steps = 0;
        for (const vfx::Emitter* each = &kEmitter; each->from.has_value();
             each = &kVfx->emitters[each->from->emitter]) {
            if (each->from->emitter >= kVfx->emitters.size() || ++steps > kVfx->emitters.size()) {
                std::abort();
            }
        }
    }
    return 0;
}
