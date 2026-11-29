#pragma once

// A Runtime's tooling endpoint spoken to in its own process. A host that
// runs a Runtime's composition on its own thread (Studio's edited game)
// cannot wait on a socket for it: the endpoint answers only in a Host
// phase, which that same thread runs, so every wait would run out. Such a
// host lends a `DirectTooling` as `rawframe.tooling.direct`; the tooling
// participant, lent one, reaches it as it starts with what answers records
// at once, with the same records, handling and grants as the endpoint
// (server.h), and takes it back as it stops. A socket endpoint may serve
// beside it, for tools outside the process.

#include "rawframe/composition/participant.h"

#include <string>
#include <string_view>

namespace rawframe::world_tooling {

/// What answers a client in the Runtime's own process.
class DirectEndpoint {
public:
    DirectEndpoint(const DirectEndpoint&) = delete;
    DirectEndpoint& operator=(const DirectEndpoint&) = delete;
    virtual ~DirectEndpoint() = default;

    /// One record, a line without its line feed, answered from the World
    /// as it is now: its reply lines, each with its line feed, as
    /// `ToolingServer::answerDirect` gives them. Asked only on the thread
    /// that runs the Runtime's phases, between them. `ended` is set where
    /// a connection would close.
    [[nodiscard]] virtual std::string answer(std::string_view record, bool& ended) = 0;

protected:
    DirectEndpoint() = default;
};

/// Where a host running a Runtime in its own process finds its endpoint.
class DirectTooling final {
public:
    DirectTooling() = default;
    DirectTooling(const DirectTooling&) = delete;
    DirectTooling& operator=(const DirectTooling&) = delete;
    ~DirectTooling() = default;

    /// What answers the Runtime's records while its tooling participant
    /// runs; none before it starts and after it stops.
    [[nodiscard]] DirectEndpoint* endpoint() const noexcept {
        return endpoint_;
    }
    /// The tooling participant's: its endpoint as it starts, none as it
    /// stops.
    void reach(DirectEndpoint* endpoint) noexcept {
        endpoint_ = endpoint;
    }

private:
    DirectEndpoint* endpoint_ = nullptr;
};

inline constexpr composition::Capability<DirectTooling> kDirectTooling{"rawframe.tooling.direct"};

} // namespace rawframe::world_tooling
