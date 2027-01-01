#pragma once

// How loud a client's sound is by how its window stands before the player.

#include "rawframe/audio/layout.h"
#include "rawframe/composition/configuration.h"
#include "rawframe/composition/participant.h"
#include "rawframe/execution/time.h"
#include "rawframe/result/result.h"

#include <optional>

namespace rawframe::world_audio {

/// A game's levels with the player's own before them: `audio.unfocused` and
/// `audio.minimized`, in whole decibels, -80 to 0. Refuses (`bad_configuration`) any other.
[[nodiscard]] result::Result<audio::Background> backgroundOf(const audio::Background& game,
                                                             const composition::Configuration& configuration);

/// The level a client's mix is at. It goes down only once its window has stood so for
/// half a second, so that a quick look at another is no hole in the sound, and up at
/// once. One that is minimized from the first is there at once.
class BackgroundWatch {
public:
    explicit BackgroundWatch(const audio::Background& levels = {}) noexcept : levels_(levels) {
    }

    /// The decibels at `now`, with the window `shown` so.
    [[nodiscard]] float heed(composition::Shown shown, execution::MonotonicInstant now) noexcept;

private:
    audio::Background levels_;
    bool heeded_ = false;
    float level_ = 0;
    /// Since when a lower one is asked for.
    std::optional<execution::MonotonicInstant> lowerSince_;
};

} // namespace rawframe::world_audio
