#pragma once

// The doors rawframe.sound's Kest module asks for: the player's volume for
// a bus role, and the mixer's snapshots in and out, which a client's present
// systems set. Every table a
// program importing rawframe.sound may run against offers it, the
// simulations' and the sample's doing nothing.

#include "rawframe/kest/doors.h"
#include "rawframe/world_kest/volumes.h"

namespace rawframe::world_kest {

/// Where the door writes: the presentation's volumes, none for a table
/// that only simulates.
struct SoundDoorContext {
    PresentedVolumes* volumes = nullptr;
    /// Where the reading doors read, none for a table that only simulates.
    HeardLevels* heard = nullptr;
};

/// Adds `Sound.volume`, which writes into `context`'s volumes a role's
/// decibels (a role past `audio::Role`'s and a volume not finite change
/// nothing); `Sound.snapshot` and `Sound.release`, which send a mixer
/// snapshot in or out over some seconds (a name empty or past
/// kLongestSnapshotName, past kMostPresentedSnapshots others, or seconds
/// negative or not finite change nothing, as does what a snapshot was last
/// sent, sent again); `Sound.music`, which asks for the music's clip or
/// playlist with the World tick its grid begins at and the tick now, and
/// `Sound.silence`, which fades it out (a name empty or past
/// kLongestMusicName, seconds negative or not finite, and what was last
/// asked for, asked again, change nothing); `Sound.stem`, which sets a
/// stem's level over some seconds (as a snapshot is sent, bounded by
/// kMostPresentedStems); and `Sound.control`, which sets a mixer control (a
/// name empty or past kLongestControlName, past kMostPresentedControls
/// others, or a value not finite change nothing, as does the value it was
/// last set to). Each does nothing for a null `context` or volumes: no
/// simulation has a sound. They change only the player's own hearing, so
/// untrusted programs may call them.
///
/// Adds `Sound.peak`, `Sound.rms` and `Sound.band`, which read a bus's
/// level and an octave band of it, by the bus's name (the first of it), from `context`'s
/// heard levels: kHeardSilence for a bus no layout names, a band past
/// kHeardBands, and a null `context` or levels, so every simulation reads
/// silence. Reading a band asks for the bus's bands from then on. They
/// read only what the player hears, so untrusted programs may call them.
/// `context` outlives every machine started with the table.
[[nodiscard]] result::Status addSoundDoors(kest::DoorTable& doors, const SoundDoorContext* context);

} // namespace rawframe::world_kest
