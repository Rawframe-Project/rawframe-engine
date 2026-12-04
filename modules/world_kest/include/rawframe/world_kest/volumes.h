#pragma once

// The player's volumes, by the role of the mixer's bus each binds to, as
// a client's present systems set them with `sound.volume(role, decibels)`:
// in decibels on top of each
// bus's own, the roles in `audio::Role`'s order, nought for none; and the
// mixer's snapshots as `sound.snapshot` and `sound.release` last sent each.
// The presentation provides it; what plays the client's sound reads it each
// frame. A dedicated server has none.

#include "rawframe/composition/participant.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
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

struct PresentedVolumes {
    std::array<float, 7> decibels{};
    /// In the order first sent.
    std::vector<PresentedSnapshot> snapshots;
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

} // namespace rawframe::world_kest
