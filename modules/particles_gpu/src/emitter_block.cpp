#include "emitter_block.h"

namespace rawframe::particles_gpu {

EmitterBlock blockOf(const particles::EmitterDraw& emitter) noexcept {
    const particles::WearDraw kWear = emitter.wear.value_or(particles::WearDraw{});
    // Light falls on no streak, nor does the air eat one: it is a picture.
    const bool kSmoke = emitter.streak <= 0 && ((emitter.lit && !emitter.surface) || emitter.wear.has_value());
    // A leaf that the air does not eat takes its place for how thick the smoke is.
    const float kAfter = emitter.surface && !emitter.wear.has_value() ? emitter.thickness : kWear.wear.after;
    return EmitterBlock{
        .acceleration = {emitter.acceleration[0], emitter.acceleration[1], emitter.acceleration[2], emitter.drag},
        .shown = {emitter.streak,
                  emitter.lifetime,
                  static_cast<float>(emitter.columns),
                  static_cast<float>(emitter.rows)},
        .lit = {emitter.lit ? 1.0F : 0.0F,
                kAfter,
                static_cast<float>(emitter.channel),
                emitter.surface ? 1.0F + emitter.subsurfaceWeight : 0.0F},
        .wear = {kWear.wear.from,
                 kWear.wear.to - kWear.wear.from,
                 emitter.wear.has_value() ? 1 / kWear.across : 0.0F,
                 kSmoke ? emitter.thickness : 0.0F},
        .billows = {kWear.eye[0], kWear.eye[1], kWear.eye[2], kWear.gone},
        .sunken = {emitter.sun.middle[0], emitter.sun.middle[1], emitter.sun.middle[2], emitter.sun.width}};
}

} // namespace rawframe::particles_gpu
