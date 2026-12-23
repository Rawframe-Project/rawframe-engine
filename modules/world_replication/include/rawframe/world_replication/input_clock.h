#pragma once

#include "rawframe/execution/time.h"
#include "rawframe/world_replication/client.h"

#include <cstddef>
#include <cstdint>
#include <optional>

namespace rawframe::world_replication {

/// How many samples of its input a client owes in a frame: one for every tick
/// of the server's that passed, however few frames it draws, and never far
/// past the newest it has heard of, so that it does not run ahead of a server
/// slowed with it in one process.
///
/// A tick whose input the server has played is owed nothing: a command for it
/// would be dropped. A client that fell behind, by a slow frame, a stop or a
/// machine that slept, leaves those ticks out and goes on from the next one.
/// It then owes at least one sample, so it is never silent for long: without
/// new samples the server plays its last, which makes it late.
///
/// Used in each frame of an admitted client, after its pump:
/// `begin`, then a sample and `take` for as long as `owes`.
class InputClock {
public:
    struct Frame {
        /// When the frame began, when the client was last pumped, and now.
        execution::MonotonicInstant began;
        execution::MonotonicInstant heard;
        execution::MonotonicInstant now;
    };

    void begin(ReplicationClient& client, const Frame& frame) noexcept;
    [[nodiscard]] bool owes(const ReplicationClient& client) const noexcept;
    void take() noexcept;
    /// For a new session.
    void restart() noexcept;

    /// The ticks sampled or left out in this session, and those left out in
    /// all of them.
    [[nodiscard]] std::uint64_t counted() const noexcept {
        return counted_;
    }
    [[nodiscard]] std::uint64_t leftOut() const noexcept {
        return leftOut_;
    }

private:
    /// Its first frame admitted, and the ticks the server was heard to be
    /// further than the time since.
    std::optional<execution::MonotonicInstant> since_;
    std::uint64_t ahead_ = 0;
    std::uint64_t counted_ = 0;
    std::uint64_t leftOut_ = 0;
    /// This frame's: how far `counted_` may go, or, of a frame that is long
    /// inside, the last tick to sample; and the samples taken.
    std::uint64_t due_ = 0;
    std::optional<std::uint64_t> through_;
    std::size_t taken_ = 0;
};

} // namespace rawframe::world_replication
