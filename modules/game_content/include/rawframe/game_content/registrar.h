#pragma once

#include "rawframe/composition/registrar.h"

#include <cstdint>

namespace rawframe::game_content {

/// Contributes `rawframe.game_content`, a Runtime-scoped participant that
/// provides `rawframe.content.game`: the game's cooked content, one store
/// for every family of the Runtime. Without `content.root` it provides a
/// store with nothing in it. Configuration keys:
///
///   content.root           the cook's output: `content.manifest` and the
///                          objects it names
///   content.reload_every   every this many Host iterations, publish a
///                          changed manifest as the next catalog (0: never)
///   content.recooked       whether somebody cooks into `content.root` while
///                          this runs, followed or not: what an old revision's
///                          file may be needed for again is kept in memory
///                          (false; `content.reload_every` implies it)
///   content.composition    a Composition instead: its
///                          CompositionRecord's file
///   content.library        where its Builds are, `builds/<root>/`, and its
///                          publishers' key sets, `keys/<publisher>.keys`,
///                          pinned there: a Build unsigned, signed by a key
///                          its publisher's set does not list or lists
///                          revoked, or not the one named, is refused;
///                          without content.composition, the Composition
///                          its installed pointer names active
void registerParticipants(composition::ParticipantRegistrar& registrar) noexcept;

inline constexpr std::uint8_t kScopes = composition::scopeBit(composition::LifetimeScope::Runtime);

} // namespace rawframe::game_content
