#pragma once

// The doors rawframe.frame's Kest module asks for: what time it is in the
// frame a client draws, which its frame systems alone may ask. Every table a
// program importing rawframe.frame may run against offers them, and
// everywhere else they fail the run: a tick has no frame.

#include "rawframe/kest/doors.h"
#include "rawframe/result/result.h"

#include <deque>

namespace rawframe::world_kest {

/// The most seconds a frame is said to have taken: after a longer halt (a
/// dragged window, a debugger, a machine that slept) what follows something
/// goes on softly and does not jump.
inline constexpr float kMostFrameSeconds = 0.25F;

/// What the doors answer from.
struct FrameDoorContext {
    /// Whether a frame system runs now.
    bool framing = false;
    /// Since the frame before; nought in a World's first.
    float seconds = 0;
    /// The moment the mirror is shown at, in ticks of the server.
    double tick = 0;
};

/// Adds `Frame.seconds` and `Frame.tick`, which answer from `context` while a
/// frame system runs and fail any other call, as with none. They read nothing
/// but the time, so untrusted programs may call them. `context` outlives every
/// machine started with the table.
[[nodiscard]] result::Status addFrameDoors(kest::DoorTable& doors, const FrameDoorContext* context);

/// Doors whose effect comes once a call, such as a sound's or a message's: a
/// frame system may not call them, for how often it runs hangs on the screen.
class OncePerTickDoors {
public:
    OncePerTickDoors() = default;
    OncePerTickDoors(const OncePerTickDoors&) = delete;
    OncePerTickDoors& operator=(const OncePerTickDoors&) = delete;

    /// Adds each of `from` to `into`, failing the run that calls it while
    /// `context` is framing. This and `context` outlive every machine started
    /// with `into`; what was added before to another table is given up.
    [[nodiscard]] result::Status
    addTo(kest::DoorTable& into, const kest::DoorTable& from, const FrameDoorContext& context);

    struct Kept {
        kest::Door door;
        const FrameDoorContext* context = nullptr;
    };

private:
    // Each is a door's context, so none of them moves.
    std::deque<Kept> kept_;
};

} // namespace rawframe::world_kest
