#pragma once

// What an Hrtf holds: Maul Audio's loaded set, which the mixer's binaural
// effects render through.

#include "rawframe/audio/hrtf.h"

#include <maul-audio/hrtf.h>

namespace rawframe::audio {

struct Hrtf::State {
    maudHrtf* set = nullptr;
    maudHrtfInfo info{};

    State() = default;
    State(const State&) = delete;
    State& operator=(const State&) = delete;
    ~State() {
        maudDestroyHrtf(set);
    }
};

} // namespace rawframe::audio
