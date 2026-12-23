#include "rawframe/world_replication/input_clock.h"

#include "rawframe/world/time.h"
#include "rawframe/world_replication/records.h"

#include <algorithm>
#include <limits>

namespace rawframe::world_replication {

namespace {

/// How far past the newest server tick a client has heard of its newest
/// sample's tick may be: a server slowed in the client's own process plays its
/// ticks late, and commands sampled further ahead wait past their age.
/// Three ticks: the cap counted from the first tick heard,
/// two past the admission's origin wherever measured, so its four samples
/// were three ticks; counted from the origin, a first state heard late no
/// longer holds a client back by as much.
constexpr std::uint64_t kLeadOverHeard = 3;
/// How far past the server's tick a frame that is long inside samples: the
/// input age, 100 ms at 60 ticks a second, past which a command waiting for
/// its tick is dropped as stale.
constexpr std::uint64_t kLateLead = 6;

} // namespace

void InputClock::begin(ReplicationClient& client, const Frame& frame) noexcept {
    const network::Accept& accept = *client.accept();
    const auto kPart = [](std::uint64_t part) {
        return static_cast<std::uint32_t>(
            std::clamp<std::uint64_t>(part, 1, std::numeric_limits<std::uint32_t>::max()));
    };
    const world::TickRate kRate{.ticks = kPart(accept.tickRateTicks), .seconds = kPart(accept.tickRateSeconds)};
    if (!since_) {
        since_ = frame.began;
    }
    std::uint64_t elapsed = kRate.ticksIn(frame.began - *since_) + ahead_;
    const std::uint64_t kHeard = client.serverTick();
    const std::uint64_t kHeardTicks = kHeard > accept.tickOrigin ? kHeard - accept.tickOrigin : 0;
    taken_ = 0;
    through_.reset();

    // What the server has played, by its count of this client's input, which
    // stands still while the game keeps the input from the player. A frame
    // longer than a command may wait (a loaded headset's), between its pump
    // and its samples, adds the ticks played meanwhile.
    std::uint64_t played = client.consumedInputTick();
    const std::uint64_t kSinceHeard = kRate.ticksIn(frame.now - frame.heard);
    const bool kLate = kHeard != 0 && kSinceHeard > kLateLead && client.nextInputTick() <= played + kSinceHeard;
    if (kLate) {
        // The server's pacing cannot bring it back, a window a frame: it
        // samples from the server's next tick up to the input age past it.
        played += kSinceHeard;
        through_ = played + kLateLead;
    }
    // The server's first pace, a moment after the join, says how late the
    // client is there and is made up at once: it would count twice.
    const bool kJoining = !client.paced() && elapsed < kRate.ticksIn(execution::MonotonicDuration::fromSeconds(1));
    const std::uint64_t kNext = client.nextInputTick();
    const bool kLeftOut = kNext <= played && (kLate || !kJoining);
    if (kLeftOut) {
        const std::uint64_t kSkipped = played + 1 - kNext;
        client.skipInputTo(played + 1);
        leftOut_ += kSkipped;
        // They count as sampled, which keeps the lead it was paced to.
        counted_ += kSkipped;
        // Its own count of time gives way to the server's where that is
        // further: a clock that stood still with the machine would owe nothing
        // for as long as it slept.
        if (elapsed < kHeardTicks) {
            ahead_ += kHeardTicks - elapsed;
            elapsed = kHeardTicks;
        }
    }
    // Sample `n` is for tick origin + 1 + n: as many as reach the heard tick
    // and the lead past it; before a state is heard, as many as the first, two
    // past the origin, would allow.
    const std::uint64_t kAllowed =
        kHeard + kLeadOverHeard > accept.tickOrigin ? kHeard + kLeadOverHeard - accept.tickOrigin : 0;
    due_ = std::min(1 + elapsed, kHeard != 0 ? kAllowed : 2 + kLeadOverHeard);
    // One that left ticks out owes this frame a sample, whatever it counted.
    if (kLeftOut && due_ != 0) {
        counted_ = std::min(counted_, due_ - 1);
    }
}

bool InputClock::owes(const ReplicationClient& client) const noexcept {
    return taken_ < kMaximumInputWindow &&
           (through_.has_value() ? client.nextInputTick() <= *through_ : counted_ < due_);
}

void InputClock::take() noexcept {
    ++taken_;
    ++counted_;
}

void InputClock::restart() noexcept {
    since_.reset();
    ahead_ = 0;
    counted_ = 0;
}

} // namespace rawframe::world_replication
