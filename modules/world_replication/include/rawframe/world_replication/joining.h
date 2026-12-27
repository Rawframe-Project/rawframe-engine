#pragma once

// How much of the World a client joined is on its way still, for the screen over
// the loading: until it is there the client's pictures lack nothing, and show
// next to nothing.

#include <cstdint>

namespace rawframe::world_replication {

/// What a client that joined still waits for: the entities its server had
/// declared to it by the first state it was sent, whose own first state has not
/// been shown. Those declared later are play going on.
struct Joining {
    /// How long they are waited for at the most, of the server's time: a World
    /// too large for its connection comes while it is played.
    static constexpr std::uint64_t kLongestSeconds = 10;

    std::uint32_t awaited = 0;
    /// Those that came.
    std::uint32_t arrived = 0;
};

} // namespace rawframe::world_replication
