#pragma once

#include "rawframe/composition/registrar.h"

#include <cstdint>

namespace rawframe::world_audio {

/// Contributes two World-scoped participants that hear one client's
/// mirrored World each frame as its player would (the listener bound to the
/// player), each doing nothing unless configured:
///
/// - `rawframe.world_audio.recorder` writes what it heard to a 48 kHz stereo
///   WAVE file when the World stops, then logs a summary.
/// - `rawframe.world_audio.player` plays it on an output device, whose own
///   thread renders the mixer at the device's rate, follows the device it
///   should be on as devices come and go, and logs a summary when the World
///   stops. A machine without a device logs that and runs on
///   unheard.
///
/// Configuration keys:
///
///   audio.record           the WAVE file to write
///   audio.record_seconds   the most it records (60)
///   audio.play             `device`; `null` for a device that plays nothing;
///                          or `sink`, where the host lends a FrameSink
///                          (frame_sink.h) and plays what each frame renders
///                          into it, as a page does
///   audio.play_period      the device's buffer in frames (256)
///   audio.device           the key of the output device a player chose;
///                          unset follows the system's default. While
///                          that device is away the default plays, and
///                          output returns to it when it comes back
///   audio.headphones       whether the player wears headphones, until the
///                          game's own setting says (false)
///   audio.unfocused        how loud the game is while another window has the
///                          focus, and while its own is minimized or wholly
///   audio.unseen           covered then too: whole decibels, -80 (silence) to
///                          0, before what the game's mixer says
///   audio.client           which of the process's clients to hear (0)
///
/// The game is the Runtime's game files (`rawframe.world_kest.game_files`),
/// whose `mixer` and `sound` lines it plays. Sounds are read by identity from
/// `rawframe.content.game`, which the Runtime provides
/// (`rawframe.game_content`).
void registerParticipants(composition::ParticipantRegistrar& registrar) noexcept;

inline constexpr std::uint8_t kScopes = composition::scopeBit(composition::LifetimeScope::World);

} // namespace rawframe::world_audio
