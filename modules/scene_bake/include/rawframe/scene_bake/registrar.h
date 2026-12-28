#pragma once

#include "rawframe/composition/registrar.h"

#include <cstdint>

namespace rawframe::scene_bake {

/// Contributes the World-scoped participant `rawframe.scene_bake.probes`,
/// for a Tool-role process only: with `bake.directory` set, once
/// `bake.after` frames were presented it bakes every reflection probe the
/// scene extracted, drawing the scene six ways from its box's middle at
/// `bake.exposure` (EV100, 10 unless set) through
/// `rawframe.render_scene_gpu.captures`, and writes each probe's picture,
/// `bake.width` texels across (512 unless set), as the Radiance file its
/// environment texture names, under the directory. It does so
/// `bake.bounces` times (4 unless set, 1 to 16), each time lit by what the
/// probes saw the time before, and writes the last. All of it shows the
/// World at one moment, while that runs on. It logs each probe baked
/// and a summary when the World stops, and each lamp whose light goes past the
/// sides of a closed probe's box, seen six ways from the lamp; where it saw no probe, left one out
/// or did not finish, the run ends as failed.
void registerParticipants(composition::ParticipantRegistrar& registrar) noexcept;

inline constexpr std::uint8_t kScopes = composition::scopeBit(composition::LifetimeScope::World);

} // namespace rawframe::scene_bake
