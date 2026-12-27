#pragma once

// How much of the World a client joined is on its way still, for the screen over
// the loading: until it is there the client's pictures lack nothing, and show
// next to nothing.

#include "rawframe/execution/time.h"

#include <cstddef>
#include <cstdint>
#include <optional>

namespace rawframe::world_replication {

class ClientWorlds;

/// What a client that joined still waits for: the entities its server had
/// declared to it by the first state it was sent, whose own first state has not
/// been shown. Those declared later are play going on.
struct Joining {
    std::uint32_t awaited = 0;
    /// Those that came.
    std::uint32_t arrived = 0;
};

/// How long a process waits for the Worlds its local players joined.
class JoiningWait {
public:
    /// From the first entity that came, on the process's own clock: a server
    /// cannot hold a player's screen for longer, and a World too large for its
    /// connection comes while it is played.
    static constexpr execution::MonotonicDuration kLongest = execution::MonotonicDuration::fromSeconds(10);

    /// What the `count` clients from `first` on wait for at `now`, together, and
    /// nothing once the longest wait is over. A client whose server is gone
    /// waits for nothing.
    [[nodiscard]] Joining
    at(const ClientWorlds& clients, std::size_t first, std::size_t count, execution::MonotonicInstant now) noexcept;

private:
    std::optional<execution::MonotonicInstant> since_;
};

} // namespace rawframe::world_replication
