#include "outbox.h"

#include <algorithm>
#include <span>

namespace rawframe::authoring_session {

namespace {

/// How much is handed over at once, and until how much is on its way: together
/// well under what a QUIC connection holds (`QuicSettings::maximumSendingBytes`),
/// and for as many connections as a host has under what it holds in all.
constexpr std::size_t kPiece = std::size_t{64} << 10U;
constexpr std::size_t kMostOnItsWay = std::size_t{256} << 10U;

} // namespace

void Outbox::push(std::string_view line) {
    if (taken_ > waiting_.size() / 2) {
        waiting_.erase(0, taken_);
        taken_ = 0;
    }
    waiting_.append(line);
}

bool Outbox::flush(network::Provider& provider, network::ConnectionId connection, network::StreamId stream) {
    while (bytes() > 0 && provider.pendingBytes(connection, stream) < kMostOnItsWay) {
        const std::string_view kNext = std::string_view{waiting_}.substr(taken_, kPiece);
        const std::span<const std::byte> kBytes{reinterpret_cast<const std::byte*>(kNext.data()), kNext.size()};
        if (!provider.send(connection, stream, kBytes).has_value()) {
            std::string{}.swap(waiting_);
            taken_ = 0;
            return false;
        }
        taken_ += kNext.size();
    }
    if (bytes() == 0) {
        // Its memory too, which one long line made large: assigned an empty one, a
        // string may keep it.
        std::string{}.swap(waiting_);
        taken_ = 0;
    }
    return true;
}

} // namespace rawframe::authoring_session
