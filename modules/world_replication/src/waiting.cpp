// What a connection waits for (server_state.h): how much of a join a publish may
// take to it, and whether it has fallen behind.

#include "rawframe/world_replication/interpolation.h"
#include "server_state.h"

#include <algorithm>
#include <utility>

namespace rawframe::world_replication {

std::size_t ReplicationServer::State::joinRoom(const Peer& peer, std::uint64_t waited) const noexcept {
    if (peer.own || peer.sent.size() >= kSentWindow) {
        return 0;
    }
    const std::size_t kLeft = peer.joinWindow - std::min(peer.joinWindow, peer.unanswered);
    // One more than what may be begun already, so the largest value goes too.
    const std::size_t kDatagram = peer.accept.maximumDatagram + kStateHeaderRoom;
    // Where what it is sent of the play fills its window, or the others take
    // all there is, a datagram after each second of waiting, so nothing waits
    // for good.
    const std::uint64_t kSecond = std::max<std::uint64_t>(ticksASecond(peer) / settings.statePeriod, 1);
    const std::size_t kLeast = waited > 0 && waited % kSecond == 0 ? kDatagram : 0;
    const std::size_t kShare = joinLeft > 0 ? std::max(static_cast<std::size_t>(joinLeft), kDatagram) : 0;
    return std::max(std::min(kLeft, kShare), kLeast);
}

void ReplicationServer::State::noteWaiting(Peer& peer, world::TickIndex tick, std::size_t allowed, bool deferred) {
    // What was never sent is not late: the client shows none of it as it was.
    const auto kLate = [&](const Candidate& each) {
        const KeptValues::Value& value = kept[each.present];
        const Replica& replica = each.mapping->replicas[value.component];
        return replica.sent && value.entity != peer.player ? replica.priority : 0;
    };
    std::uint64_t longest = 0;
    std::size_t unsent = 0;
    // Where all of it went nothing waits.
    if (deferred) {
        for (const Candidate& each : candidates) {
            longest = std::max<std::uint64_t>(longest, kLate(each));
            unsent += each.mapping->arrived ? 0 : each.bytes;
        }
    }
    peer.waitsTicks = longest * settings.statePeriod;
    const std::uint64_t kSecond =
        std::max<std::uint64_t>(peer.accept.tickRateTicks / std::max<std::uint64_t>(peer.accept.tickRateSeconds, 1), 1);
    Behind& behind = peer.behind;
    behind.began = behind.began.value_or(tick.value);
    behind.whole = behind.whole || (!peer.joining && peer.mapped.size() > 0 && peer.unacknowledged.empty()) ||
                   tick.value - *behind.began >= Behind::kOverSeconds * kSecond;
    if (!behind.whole && !behind.toldJoining && unsent > 0 && fallenBehind.size() < 64 &&
        tick.value - *behind.began >= Behind::kLongJoinSeconds * kSecond) {
        behind.toldJoining = true;
        fallenBehind.push_back({.connection = peer.connection,
                                .waited = tick.value - *behind.began,
                                .waitingBytes = unsent,
                                .publishBytes = allowed,
                                .unanswered = allowed < peer.stateBytesPerPublish,
                                .joining = true});
    }
    // Where a budget holds what changes, a value waits for a publish or two and
    // seldom for four. Past what a client shows others behind, its player sees it.
    const bool kIsLate = behind.whole && longest > 4 && peer.waitsTicks > InterpolationSettings{}.delay;
    if (fallenBehind.size() >= 64 || !behind.notes(kIsLate, allowed < peer.stateBytesPerPublish, tick.value, kSecond)) {
        return;
    }
    FallenBehind fallen{.connection = peer.connection,
                        .waited = peer.waitsTicks,
                        .publishBytes = allowed,
                        .unanswered = behind.narrowed * 2 > behind.publishes};
    std::vector<std::size_t> bytes(settings.table.components.size());
    for (const Candidate& each : candidates) {
        if (kLate(each) > 0) {
            bytes[kept[each.present].component] += each.bytes;
            fallen.waitingBytes += each.bytes;
        }
    }
    for (std::size_t component = 0; component < bytes.size(); ++component) {
        if (bytes[component] > 0) {
            fallen.most.push_back(
                {.component = settings.table.components[component].component, .bytes = bytes[component]});
        }
    }
    std::ranges::stable_sort(fallen.most, std::ranges::greater{}, &FallenBehind::Part::bytes);
    fallen.most.resize(std::min<std::size_t>(fallen.most.size(), 3));
    fallenBehind.push_back(std::move(fallen));
}

} // namespace rawframe::world_replication
