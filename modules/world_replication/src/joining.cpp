#include "rawframe/world_replication/joining.h"

#include "rawframe/world_replication/client_worlds.h"

namespace rawframe::world_replication {

Joining JoiningWait::at(const ClientWorlds& clients,
                        std::size_t first,
                        std::size_t count,
                        execution::MonotonicInstant now) noexcept {
    Joining all;
    for (std::size_t client = first; client < first + count; ++client) {
        const ClientView kView = clients.client(client);
        if (!kView.gone) {
            all.awaited += kView.joining.awaited;
            all.arrived += kView.joining.arrived;
        }
    }
    if (!since_.has_value() && all.arrived > 0) {
        since_ = now;
    }
    if (since_.has_value() && now - *since_ >= kLongest) {
        all.awaited = 0;
    }
    return all;
}

} // namespace rawframe::world_replication
