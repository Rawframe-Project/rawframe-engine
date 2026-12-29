#pragma once

// The player's volumes, by the role of the mixer's bus each binds to, as
// a client's present systems set them with `sound.volume(role, decibels)`:
// in decibels on top of each
// bus's own, the roles in `audio::Role`'s order, nought for none; and the
// mixer's snapshots as `sound.snapshot` and `sound.release` last sent each;
// its controls as `sound.control` last set each;
// and the music as `sound.music` and `sound.silence` last asked for it,
// with each stem's level as `sound.stem` last set it; and whether the player
// hears through headphones.
// The presentation provides it; what plays the client's sound reads it each
// frame. A dedicated server has none.
//
// The other way, what the client hears: each mixer bus's level and octave
// bands, which what plays the client's sound writes each frame and present
// systems read with `sound.peak`, `sound.rms` and `sound.band`.

#include "rawframe/composition/participant.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace rawframe::world_kest {

/// A mixer snapshot as a present system last sent it: in or out, over how
/// many seconds, and the volumes' revision that sent it.
struct PresentedSnapshot {
    std::string name;
    bool active = false;
    float seconds = 0;
    std::uint64_t revision = 0;
};

/// The most snapshots sent, and the longest name: a send past either
/// changes nothing (a mixer document holds no more, nor longer names).
inline constexpr std::size_t kMostPresentedSnapshots = 32;
inline constexpr std::size_t kLongestSnapshotName = 64;

/// The music as a present system last asked for it: the clip or playlist
/// `name`, its grid of bars begun at World tick `from`; or, `name` empty,
/// silence over `seconds`. Revision nought: never asked.
struct PresentedMusic {
    std::string name;
    std::uint64_t from = 0;
    float seconds = 0;
    std::uint64_t revision = 0;
};

/// A stem's level as a present system last set it: decibels, moved to
/// over seconds.
struct PresentedStem {
    std::string name;
    float decibels = 0;
    float seconds = 0;
    std::uint64_t revision = 0;
};

/// The most stems set and the longest music name: past either a call
/// changes nothing (a music document holds no more stems in all its clips, nor
/// longer names).
inline constexpr std::size_t kMostPresentedStems = 512;
inline constexpr std::size_t kLongestMusicName = 64;

/// A mixer control as a present system last set it, and the volumes'
/// revision that set it.
struct PresentedControl {
    std::string name;
    float value = 0;
    std::uint64_t revision = 0;
};

/// The most controls set, and the longest name: a set past either changes
/// nothing (a mixer document holds no more, nor longer names).
inline constexpr std::size_t kMostPresentedControls = 32;
inline constexpr std::size_t kLongestControlName = 64;

struct PresentedVolumes {
    std::array<float, 7> decibels{};
    /// In the order first sent.
    std::vector<PresentedSnapshot> snapshots;
    PresentedMusic music;
    /// In the order first set.
    std::vector<PresentedStem> stems;
    /// Whether the player hears through headphones, as `sound.headphones` last said;
    /// none before it did.
    std::optional<bool> headphones;
    /// In the order first set.
    std::vector<PresentedControl> controls;
    /// Moved on by each change, so a reader applies only what changed.
    std::uint64_t revision = 0;
};

/// The snapshots sent after `revision`, in the order they were sent: the
/// list keeps the order each was first sent, so one sent again comes
/// after one sent once since.
[[nodiscard]] inline std::vector<const PresentedSnapshot*> snapshotsSentAfter(const PresentedVolumes& volumes,
                                                                              std::uint64_t revision) {
    std::vector<const PresentedSnapshot*> sent;
    for (const PresentedSnapshot& snapshot : volumes.snapshots) {
        if (snapshot.revision > revision) {
            sent.push_back(&snapshot);
        }
    }
    std::ranges::sort(sent, {}, [](const PresentedSnapshot* snapshot) {
        return snapshot->revision;
    });
    return sent;
}

inline constexpr composition::Capability<PresentedVolumes> kPresentedVolumes{"rawframe.world_kest.presented_volumes"};

/// The octave bands a heard bus is read in, centred on 31.25 Hz, 62.5 Hz
/// and so on to 16 kHz; and what a level reads with nothing heard, in
/// decibels.
inline constexpr std::size_t kHeardBands = 10;
inline constexpr float kHeardSilence = -200;

[[nodiscard]] constexpr std::array<float, kHeardBands> silentBands() noexcept {
    std::array<float, kHeardBands> bands{};
    bands.fill(kHeardSilence);
    return bands;
}

/// A mixer bus as the client last heard it, in decibels: its louder
/// channel's peak, which rises at once and falls over 0.3 s, its root mean
/// square over about a tenth of a second, and its power in each octave band.
/// `banded` once a present system asked for its bands: they are read from
/// then on, and silent before.
struct HeardBus {
    std::string name;
    float peak = kHeardSilence;
    float rms = kHeardSilence;
    std::array<float, kHeardBands> bands = silentBands();
    bool banded = false;
};

/// Every bus of the mixer, in its layout's order; none before the mixer is
/// made.
struct HeardLevels {
    std::vector<HeardBus> buses;
};

inline constexpr composition::Capability<HeardLevels> kHeardLevels{"rawframe.world_kest.heard_levels"};

} // namespace rawframe::world_kest
