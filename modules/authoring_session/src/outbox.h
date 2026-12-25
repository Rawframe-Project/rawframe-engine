#pragma once

// Lines on their way over one stream. A connection takes only so much at a time
// and ends when it is handed more, while one record may be megabytes long: so
// what is said waits here, and the connection gets it in pieces as it sends them.

#include "rawframe/network/provider.h"

#include <cstddef>
#include <string>
#include <string_view>

namespace rawframe::authoring_session {

class Outbox {
public:
    /// Says `line`, its newline included, after everything said before.
    void push(std::string_view line);
    /// Hands `stream` as much of it as the connection takes now. False once the
    /// connection takes nothing more, and then what waited is let go.
    [[nodiscard]] bool flush(network::Provider& provider, network::ConnectionId connection, network::StreamId stream);
    /// How much still waits here.
    [[nodiscard]] std::size_t bytes() const noexcept {
        return waiting_.size() - taken_;
    }
    /// The memory it takes, which is more while a long line goes.
    [[nodiscard]] std::size_t held() const noexcept {
        return waiting_.capacity();
    }

private:
    std::string waiting_;
    /// The bytes of `waiting_` handed over already.
    std::size_t taken_ = 0;
};

} // namespace rawframe::authoring_session
