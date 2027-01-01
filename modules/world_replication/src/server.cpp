#include "rawframe/world_replication/server.h"

#include "rawframe/base/secret.h"
#include "rawframe/schema/stable_id.h"
#include "rawframe/world/jumps.h"
#include "rawframe/world_replication/checksum.h"
#include "server_state.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <deque>
#include <map>
#include <optional>
#include <span>
#include <string>

namespace rawframe::world_replication {

namespace {

std::unexpected<result::Error> refuse(result::ErrorClass errorClass, ReplicationError error, std::string_view why) {
    return result::fail(errorClass, kReplicationDomain, code(error), why);
}

} // namespace

std::size_t ReplicationServer::State::sendDeclaration(Peer& peer, MappingRun run, bool ownedFirst) {
    frame.resize(kLargestDeclarationFrame);
    network::Writer writer{frame};
    if (!encodeMappingDeclaration(
             writer,
             MappingDeclaration{.replicationEpoch = peer.accept.replicationEpoch, .run = run, .ownedFirst = ownedFirst})
             .has_value()) {
        return 0;
    }
    static_cast<void>(sessions->sendFrame(peer.connection, network::ControlFrame::MappingDeclare, writer.written()));
    return frameBytes(network::ControlFrame::MappingDeclare, writer.written().size());
}

std::size_t ReplicationServer::State::sendRetirement(Peer& peer) {
    frame.resize(static_cast<std::size_t>(peer.accept.maximumFrame));
    network::Writer writer{frame};
    if (!encodeMappingRetirement(writer, retirement).has_value()) {
        return 0;
    }
    static_cast<void>(sessions->sendFrame(peer.connection, network::ControlFrame::MappingRetire, writer.written()));
    return frameBytes(network::ControlFrame::MappingRetire, writer.written().size());
}

void ReplicationServer::State::strike(Peer& peer) {
    ++statistics.strikes;
    if (!sessions->strike(peer.connection)) {
        peer.gone = true;
    }
}

void ReplicationServer::State::forget(world::World& world, std::map<std::uint64_t, Peer>::iterator peer) {
    if (peer->second.identity.has_value() && settings.presence != nullptr) {
        settings.presence->leaving(world, peer->second.player, *peer->second.identity);
    }
    static_cast<void>(world.destroy(peer->second.player));
    peers.erase(peer);
}

void ReplicationServer::State::onFrame(world::World& world, Peer& peer, const network::SessionEvent& event) {
    const auto kType = static_cast<network::ControlFrame>(event.frameType);
    if (kType == network::ControlFrame::MappingAck) {
        const auto kAck = decodeMappingDeclaration(event.payload);
        if (!kAck.has_value() || kAck->ownedFirst) {
            strike(peer);
            return;
        }
        // One from before the epoch changed is late, not malformed.
        if (kAck->replicationEpoch != peer.accept.replicationEpoch) {
            return;
        }
        // Each declaration is acknowledged whole and in turn, so what is
        // walked is what this server declared, once; anything else is not
        // playing by the protocol.
        if (peer.unacknowledged.empty() || peer.unacknowledged.front() != kAck->run) {
            strike(peer);
            return;
        }
        peer.unacknowledged.pop_front();
        if (!peer.answer.has_value()) {
            peer.answered(peer.declaredAt.value_or(pumpTick), pumpTick);
            peer.roundTrip.answered(peer.declaredAt.value_or(pumpTick), pumpTick, ticksASecond(peer));
        }
        const std::uint64_t kEnd = std::uint64_t{kAck->run.first.value} + kAck->run.count;
        for (auto at = peer.byNetEntity.lower_bound(kAck->run.first.value);
             at != peer.byNetEntity.end() && at->first < kEnd;
             ++at) {
            if (Mapping* const kMapping = peer.mapped.find(at->second); kMapping != nullptr) {
                kMapping->acknowledged = true;
            }
        }
        return;
    }
    // A client sending what only a server sends is not playing by the
    // protocol.
    static_cast<void>(world);
    sessions->close(peer.connection);
    peer.gone = true;
}

namespace {

Mapping* mappingOf(Peer& peer, std::uint32_t id) {
    const auto kEntity = peer.byNetEntity.find(id);
    return kEntity == peer.byNetEntity.end() ? nullptr : peer.mapped.find(kEntity->second);
}

Replica* replicaOf(Mapping* mapping, std::uint32_t component) {
    return mapping == nullptr || component >= mapping->replicas.size() ? nullptr : &mapping->replicas[component];
}

} // namespace

void ReplicationServer::State::lose(Peer& peer, SentState& sent) const {
    if (sent.acknowledged || sent.lost) {
        return;
    }
    sent.lost = true;
    peer.unanswered -= sent.bytes;
    // Once for all that was under way together.
    if (sent.tick >= peer.narrowedAt) {
        peer.joinWindow = std::max(peer.joinWindow / 2, kJoinWindow);
        peer.narrowedAt = peer.sent.back().tick + 1;
    }
    for (const auto& [id, component] : sent.records) {
        Mapping* const kMapping = mappingOf(peer, id);
        // One sent again since is under way in a newer datagram.
        if (Replica* const kReplica = replicaOf(kMapping, component);
            kReplica != nullptr && kReplica->sentAt == sent.tick) {
            kReplica->lost = true;
        }
    }
    for (const std::uint32_t id : sent.late) {
        if (Mapping* const kShown = mappingOf(peer, id); kShown != nullptr) {
            kShown->late.lost(sent.tick, true);
        }
    }
}

std::optional<std::span<const std::byte>> behindOwn(std::span<const std::byte> ticket,
                                                    std::span<const std::byte> own) noexcept {
    const auto kText = [](std::span<const std::byte> bytes) {
        return std::string_view{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    };
    if (own.empty() || ticket.size() < own.size() || !base::sameSecret(kText(ticket.first(own.size())), kText(own))) {
        return std::nullopt;
    }
    return ticket.subspan(own.size());
}

std::size_t ReplicationServer::State::mostUnderWay() const noexcept {
    return kClientHolds - std::max(kHeldForMappings, settings.mappingBytesPerPublish);
}

std::size_t ReplicationServer::State::allowed(const Peer& peer) const noexcept {
    const std::size_t kDatagram = peer.accept.maximumDatagram;
    const std::uint64_t kSeconds = std::max<std::uint64_t>(peer.accept.tickRateSeconds, 1);
    const std::uint64_t kPublishes =
        std::max<std::uint64_t>(kWindowSeconds * peer.accept.tickRateTicks / kSeconds / settings.statePeriod, 1);
    const std::size_t kMost = mostUnderWay();
    // Before the product, which a budget without bound would overflow.
    const std::size_t kWindow =
        peer.stateBytesPerPublish > kMost / kPublishes ? kMost : peer.stateBytesPerPublish * kPublishes;
    const std::size_t kLeft =
        peer.sent.size() >= kSentWindow || peer.unanswered >= kWindow ? 0 : kWindow - peer.unanswered;
    return std::min(peer.stateBytesPerPublish, std::max(kLeft, kDatagram));
}

std::uint64_t ReplicationServer::State::waitOf(const Peer& peer) const noexcept {
    const double kWait = std::ceil(peer.answer.value_or(0) + (4 * peer.answerVaries));
    return std::max(settings.resendAfter,
                    static_cast<std::uint64_t>(std::min(kWait, static_cast<double>(kLongestWait))));
}

void ReplicationServer::State::onStateAck(Peer& peer, const network::SessionEvent& event) {
    const auto kAck = decodeStateAck(event.payload);
    // Only what this server sent can be acknowledged. One that names what
    // never went out would say it heard everything, and be timed for nothing.
    if (!kAck.has_value() || kAck->latest > peer.stateSequence) {
        ++statistics.acknowledgementsRefused;
        strike(peer);
        return;
    }
    const std::uint64_t kReach = kAck->latest > kAckBits ? kAck->latest - kAckBits : 0;
    for (auto sent = std::ranges::lower_bound(peer.sent, kReach, {}, &SentState::sequence);
         sent != peer.sent.end() && sent->sequence <= kAck->latest;
         ++sent) {
        if (sent->acknowledged) {
            continue;
        }
        const std::uint64_t kBehind = kAck->latest - sent->sequence;
        if (kBehind != 0 && ((kAck->earlier >> (kBehind - 1)) & 1U) == 0) {
            if (kBehind >= kReordered) {
                lose(peer, *sent);
            }
            continue;
        }
        sent->acknowledged = true;
        peer.roundTrip.answered(sent->tick, pumpTick, ticksASecond(peer));
        if (peer.heard.empty() || peer.heard.back() < sent->tick) {
            peer.heard.push_back(sent->tick);
            while (peer.heard.front() + kInterestKept < sent->tick) {
                peer.heard.pop_front();
            }
        }
        peer.unanswered -= sent->lost ? 0 : sent->bytes;
        peer.joinWindow = std::min(peer.joinWindow + sent->bytes, mostUnderWay());
        if (kBehind == 0) {
            peer.answered(sent->tick, pumpTick);
        }
        for (const auto& [id, component] : sent->records) {
            Mapping* const kMapping = mappingOf(peer, id);
            Replica* const kReplica = replicaOf(kMapping, component);
            if (kReplica == nullptr) {
                continue;
            }
            // The answer came after all, to a value given up on and sent
            // again since.
            if (kReplica->acknowledgedAt.value_or(0) < kReplica->changedAt && kReplica->changedAt <= sent->tick &&
                kReplica->resentAt > sent->tick) {
                ++statistics.recordsResentNeedlessly;
                ++peer.recordsResentNeedlessly;
            }
            if (!kReplica->acknowledgedAt.has_value()) {
                peer.joinHeardAt = pumpTick;
            }
            kReplica->acknowledgedAt = std::max(kReplica->acknowledgedAt.value_or(0), sent->tick);
        }
        for (const std::uint32_t id :
             sent->lost ? std::span<const std::uint32_t>{sent->late} : std::span<const std::uint32_t>{}) {
            if (Mapping* const kShown = mappingOf(peer, id); kShown != nullptr) {
                kShown->late.lost(sent->tick, false);
            }
        }
    }
    // What is too far behind the newest one heard for any acknowledgement to
    // come is lost, and forgotten.
    while (!peer.sent.empty() &&
           (peer.sent.front().acknowledged || peer.sent.front().sequence + kAckOutOfOrder < kAck->latest)) {
        lose(peer, peer.sent.front());
        peer.sent.pop_front();
    }
}

void ReplicationServer::State::onInput(Peer& peer, const network::SessionEvent& event) {
    // The input ceilings, before any work on the record: one input
    // window a tick, and so many bytes a second.
    const std::uint64_t kSeconds = std::max<std::uint64_t>(peer.accept.tickRateSeconds, 1);
    const std::uint64_t kTicksPerSecond = (peer.accept.tickRateTicks + kSeconds - 1) / kSeconds;
    const std::uint64_t kWindows =
        settings.inputWindowsPerSecond != 0 ? settings.inputWindowsPerSecond : kTicksPerSecond;
    if (!peer.allowance.admit(pumpTick,
                              kTicksPerSecond,
                              event.payload.size(),
                              event.payloadType == kInputWindowPayload ? 1 : 0,
                              kWindows,
                              settings.inputBytesPerSecond)) {
        ++statistics.inputsLimited;
        return;
    }
    if (event.laneEpoch == peer.accept.inputEpoch && event.payloadType == kStateAckPayload) {
        onStateAck(peer, event);
        return;
    }
    if (event.laneEpoch == peer.accept.inputEpoch && event.payloadType == kChecksumPayload) {
        onChecksum(peer, event);
        return;
    }
    if (event.laneEpoch == peer.accept.inputEpoch && event.payloadType == kGameCommandPayload) {
        onUnreliableCommand(peer, event);
        return;
    }
    // A record from before the lane's epoch changed is late, not malformed;
    // a payload of no kind this lane carries is.
    if (!settings.input || event.laneEpoch != peer.accept.inputEpoch || event.payloadType != kInputWindowPayload) {
        ++statistics.inputsRefused;
        if (event.laneEpoch == peer.accept.inputEpoch) {
            strike(peer);
        }
        return;
    }
    const auto kWindow = decodeInputWindow(event.payload);
    if (!kWindow.has_value()) {
        ++statistics.inputsRefused;
        strike(peer);
        return;
    }
    ++statistics.inputWindows;
    statistics.inputBytes += event.payload.size();
    ++peer.inputWindows;
    peer.inputBytes += event.payload.size();
    peer.newestHeard = std::max(peer.newestHeard, kWindow->newestInputTick);
    // What the lead was since the window before counts if this one came soon
    // after it; a longer silence was a stall, and pacing a client ahead for it
    // would leave it that far early once it made up what it owed.
    // After a silence, and for the first window, the lead is what this
    // window finds as it arrives: a client sending windows further
    // apart than that, drawn at a few frames a second, is paced
    // too, where it never was and every command it sent landed on a tick
    // already played.
    if (peer.pendingLead.has_value() && pumpTick <= peer.heardAt + silenceTicks(peer)) {
        peer.leastLead = std::min(peer.leastLead.value_or(*peer.pendingLead), *peer.pendingLead);
    } else {
        const std::int64_t kArrived =
            static_cast<std::int64_t>(kWindow->newestInputTick) - static_cast<std::int64_t>(peer.nextInputTick);
        peer.leastLead = std::min(peer.leastLead.value_or(kArrived), kArrived);
    }
    peer.pendingLead.reset();
    peer.heardInput = true;
    peer.heardAt = pumpTick;
    const std::uint64_t kFirst = kWindow->newestInputTick + 1 - kWindow->commands.size();
    const std::size_t kWire = settings.input->wireSize();
    bool misshapen = false;
    for (std::size_t index = 0; index < kWindow->commands.size(); ++index) {
        const std::uint64_t kTick = kFirst + index;
        const auto kCommand = kWindow->commands[index];
        if (kTick < peer.nextInputTick) {
            continue; // already consumed: redundancy, not an error
        }
        // Each window repeats what the ones before it brought, and what is kept
        // was asked as it came.
        const auto kKept = peer.waitingInputs.find(kTick);
        if (kKept != peer.waitingInputs.end() && std::ranges::equal(kKept->second.command, kCommand)) {
            continue;
        }
        const bool kSized = settings.perception
                                ? kCommand.size() > kWire && kCommand.size() <= kWire + kMaximumPerceptionBytes &&
                                      decodePerception(kCommand.subspan(kWire)).has_value()
                                : kCommand.size() == kWire;
        const bool kShaped = kSized && settings.input->takes(kCommand.first(kWire));
        if (kTick >= peer.nextInputTick + settings.inputFutureWindow || !kShaped) {
            ++statistics.inputsRefused;
            misshapen = misshapen || !kShaped;
            continue;
        }
        peer.waitingInputs.try_emplace(kTick,
                                       Waiting{.command = {kCommand.begin(), kCommand.end()}, .arrived = pumpTick});
    }
    // One strike a window, however many of its commands are misshapen.
    if (misshapen) {
        strike(peer);
    }
}

std::uint64_t ReplicationServer::State::silenceTicks(const Peer& peer) const noexcept {
    const std::uint64_t kSeconds = std::max<std::uint64_t>(peer.accept.tickRateSeconds, 1);
    const std::uint64_t kSilence =
        (settings.inputSilenceMilliseconds * peer.accept.tickRateTicks + (1000 * kSeconds) - 1) / (1000 * kSeconds);
    return std::max(kSilence, settings.targetInputLead + kInputLeadSlack);
}

std::uint64_t ReplicationServer::State::ticksASecond(const Peer& peer) const noexcept {
    const std::uint64_t kSeconds = std::max<std::uint64_t>(peer.accept.tickRateSeconds, 1);
    return (peer.accept.tickRateTicks + kSeconds - 1) / kSeconds;
}

double ReplicationServer::State::mostLagOf(const Peer& peer) const noexcept {
    return static_cast<double>(settings.perceptionMaximumLagMilliseconds) *
           static_cast<double>(peer.accept.tickRateTicks) /
           (1000.0 * static_cast<double>(std::max<std::uint64_t>(peer.accept.tickRateSeconds, 1)));
}

double ReplicationServer::State::furthestOf(const Peer& peer) const noexcept {
    const double kMost = mostLagOf(peer);
    // Its round trip and how much its answers vary, a tick each way to the
    // next pump, and the ticks its newest state ages until the next is sent.
    // What it varies by is the client's own word too, so no more than a skew.
    const std::optional<std::uint64_t> kLeast = peer.roundTrip.least(pumpTick, ticksASecond(peer));
    const double kRound = kLeast.has_value() ? static_cast<double>(*kLeast) +
                                                   std::min(4 * peer.answerVaries, settings.perceptionSkew) + 1 +
                                                   static_cast<double>(settings.statePeriod)
                                             : kMost;
    return settings.perceptionBehind + std::min(kRound, kMost);
}

void ReplicationServer::State::applyInputs(world::World& world) {
    if (!settings.input || !input) {
        return;
    }
    const std::size_t kWire = settings.input->wireSize();
    for (auto& [id, peer] : peers) {
        std::vector<std::byte> command;
        if (peer.heardInput) {
            const std::int64_t kLead =
                static_cast<std::int64_t>(peer.newestHeard) - static_cast<std::int64_t>(peer.nextInputTick);
            peer.pendingLead = std::min(peer.pendingLead.value_or(kLead), kLead);
        }
        // Played in the tick it names, however long it waited: the client
        // predicted it there.
        const auto kWaiting = peer.waitingInputs.find(peer.nextInputTick);
        if (kWaiting != peer.waitingInputs.end()) {
            command = std::move(kWaiting->second.command);
            if (perception) {
                peer.seen = perceived(peer, command, kWire, kWaiting->second.arrived);
            }
            peer.lastCommand = command;
            peer.held = 0;
            ++statistics.inputsConsumed;
        } else if (!peer.lastCommand.empty() && peer.held < settings.inputHoldLast) {
            command = peer.lastCommand;
            ++peer.held;
            ++statistics.inputsHeld;
        } else {
            command.assign(kWire, std::byte{0});
            ++statistics.inputsNeutral;
            // A neutral command saw nothing.
            peer.seen = Perception{.viewer = peer.viewer};
        }
        if (perception) {
            // A held command keeps the moment of the one it repeats.
            auto* const kInto = static_cast<Perception*>(world.writeErased(peer.player, *perception));
            if (kInto != nullptr) {
                *kInto = peer.seen;
            }
        }
        peer.waitingInputs.erase(peer.waitingInputs.begin(), peer.waitingInputs.upper_bound(peer.nextInputTick));
        // Held or neutral, the tick is consumed all the same: a command
        // for it arriving later is too late.
        peer.consumedInputTick = peer.nextInputTick++;
        // A game may keep the input from its player for a while, as a stun
        // does. Its ticks are consumed too, or the client would be early by
        // all of them once it is back, and not heard until it had waited.
        if (auto* const kValue = static_cast<std::byte*>(world.writeErased(peer.player, *input)); kValue != nullptr) {
            network::Reader reader{command};
            const PeerNames kNames{peer};
            // Asked as it arrived; nought, what a neutral one is, is a value of
            // every kind.
            RAWFRAME_CHECK(settings.input->decode(reader, kValue, &kNames).has_value(),
                           "an input was kept that its codec does not take");
        }
    }
}

Perception ReplicationServer::State::perceived(Peer& peer,
                                               std::span<const std::byte> command,
                                               std::size_t wire,
                                               std::uint64_t arrived) {
    const auto kSeen = decodePerception(command.subspan(wire));
    if (!kSeen.has_value()) {
        return Perception{.viewer = peer.viewer};
    }
    const KeptPerception kKept = keepPerception(*kSeen, arrived, settings.perceptionSkew, furthestOf(peer), peer.lag);
    statistics.perceptionsClamped += kKept.clamped ? 1 : 0;
    // A shot is cast in the tick its command names, which a client may put far
    // off: what it waited past what it is let be ahead is not made up for, or it
    // would shoot at those who took cover meanwhile.
    const std::uint64_t kWaited = pumpTick - std::min(pumpTick, arrived);
    const std::uint64_t kLet = silenceTicks(peer);
    const std::uint64_t kPast = kKept.moment.baseTick != 0 && kWaited > kLet ? kWaited - kLet : 0;
    return Perception{
        .baseTick = kKept.moment.baseTick + kPast, .fraction = kKept.moment.fraction, .viewer = peer.viewer};
}

void ReplicationServer::State::onCommand(Peer& peer,
                                         std::uint64_t kind,
                                         std::vector<std::byte> value,
                                         bool unreliable) {
    const std::vector<ValueForm>& kForms = settings.commandForms;
    const bool kUnreliable =
        kind < settings.commandDeliveries.size() && settings.commandDeliveries[kind] != Delivery::Guaranteed;
    if (kind >= kForms.size() || value.size() != kForms[kind].size || kUnreliable != unreliable ||
        !wellFormed(kForms[kind].fields, value)) {
        strike(peer);
        return;
    }
    const bool kTurn = takesCommand(peer) && (unreliable || peer.commandsWaiting.empty());
    if (kTurn) {
        takeCommand(peer, PostedCommand{.kind = static_cast<std::uint32_t>(kind), .value = std::move(value)});
        return;
    }
    if (!unreliable && peer.commandsWaiting.size() < kMaximumCommandsWaiting &&
        peer.commandBytesWaiting + value.size() <= kMaximumCommandBytesWaiting) {
        peer.commandBytesWaiting += value.size();
        peer.commandsWaiting.push_back(
            PostedCommand{.kind = static_cast<std::uint32_t>(kind), .value = std::move(value)});
        return;
    }
    ++statistics.commandsLimited;
    if (!unreliable) {
        loseCommand(peer);
    }
}

bool ReplicationServer::State::takesCommand(Peer& peer) const noexcept {
    // A bound a tick, not a take: however often the host takes them, a
    // connection asks for at most so many a tick.
    if (peer.commandsTick != pumpTick) {
        peer.commandsTick = pumpTick;
        peer.commandsThisTick = 0;
    }
    return peer.commandsThisTick < settings.commandsPerTick;
}

void ReplicationServer::State::takeCommand(Peer& peer, PostedCommand command) {
    ++peer.commandsThisTick;
    ++statistics.commandsTaken;
    commandConnections.push_back(peer.connection.value);
    commands.push_back(ReceivedCommand{.player = peer.player,
                                       .kind = command.kind,
                                       .value = std::move(command.value),
                                       .tick = world::TickIndex{pumpTick}});
}

void ReplicationServer::State::loseCommand(Peer& peer) {
    // While the World stands its tick is the same one, which counts once.
    if (peer.commandsLostIn == pumpTick) {
        return;
    }
    if (!peer.commandsLostIn.has_value()) {
        commandsLost.push_back(peer.connection);
    }
    peer.commandsLostTicks = peer.commandsLostIn == tickBefore ? peer.commandsLostTicks + 1 : 1;
    peer.commandsLostIn = pumpTick;
    // One who sent on while the World or the server stood has more there than fits
    // at once, and is not to blame. One who sends more than is taken loses some in
    // every tick: the lane cannot keep its promise, and the connection ends.
    if (peer.commandsLostTicks > ticksASecond(peer)) {
        sessions->close(peer.connection);
        peer.gone = true;
    }
}

void ReplicationServer::State::limitCommands() {
    if (settings.commandForms.empty()) {
        return;
    }
    // A World that stands for long, as a paused game, takes none of them: a sender
    // who waited for it would give its lane up. What finds no room is lost then.
    constexpr auto kStands = execution::MonotonicDuration::fromSeconds(1);
    const bool kWait = stood < kStands;
    for (const auto& [id, peer] : peers) {
        sessions->limitLane(peer.connection,
                            kGameCommandLane,
                            kWait ? kMaximumCommandsWaiting - peer.commandsWaiting.size() : SIZE_MAX,
                            kWait ? kMaximumCommandBytesWaiting - peer.commandBytesWaiting : SIZE_MAX);
    }
}

void ReplicationServer::State::takeWaitingCommands() {
    for (auto& [id, peer] : peers) {
        while (!peer.commandsWaiting.empty() && takesCommand(peer)) {
            peer.commandBytesWaiting -= peer.commandsWaiting.front().value.size();
            takeCommand(peer, std::move(peer.commandsWaiting.front()));
            peer.commandsWaiting.pop_front();
        }
    }
}

void ReplicationServer::State::onUnreliableCommand(Peer& peer, const network::SessionEvent& event) {
    const auto kRecord = decodeGameRecord(event.payload);
    if (!kRecord.has_value()) {
        ++statistics.inputsRefused;
        strike(peer);
        return;
    }
    // A duplicated datagram is taken once; for an ordered kind, one older
    // than the newest taken is dropped.
    if (!peer.commandsSeen.take(event.sequence)) {
        ++statistics.commandsStale;
        return;
    }
    if (kRecord->kind < settings.commandDeliveries.size() &&
        settings.commandDeliveries[kRecord->kind] == Delivery::UnreliableOrdered) {
        peer.newestCommand.resize(settings.commandDeliveries.size());
        if (event.sequence <= peer.newestCommand[kRecord->kind]) {
            ++statistics.commandsStale;
            return;
        }
        peer.newestCommand[kRecord->kind] = event.sequence;
    }
    onCommand(peer, kRecord->kind, {kRecord->value.begin(), kRecord->value.end()}, true);
}

void ReplicationServer::State::onChecksum(Peer& peer, const network::SessionEvent& event) {
    const std::uint64_t kSeconds = std::max<std::uint64_t>(peer.accept.tickRateSeconds, 1);
    if (!peer.checksums.admit(
            pumpTick, (peer.accept.tickRateTicks + kSeconds - 1) / kSeconds, settings.checksumsPerSecond)) {
        ++statistics.checksumsLimited;
        return;
    }
    const auto kRecord = decodeChecksum(event.payload);
    if (!kRecord.has_value()) {
        ++statistics.inputsRefused;
        strike(peer);
        return;
    }
    const std::optional<std::uint64_t> kExpected = peer.checksums.at(kRecord->tick);
    const ChecksumBook::Verdict kVerdict = kRecord->scope != scope || predicted.empty()
                                               ? ChecksumBook::Verdict::Unverifiable
                                               : peer.checksums.check(kRecord->tick, kRecord->checksum);
    statistics.checksumsVerified += kVerdict == ChecksumBook::Verdict::Verified ? 1 : 0;
    statistics.checksumsUnverifiable += kVerdict == ChecksumBook::Verdict::Unverifiable ? 1 : 0;
    if (kVerdict == ChecksumBook::Verdict::Diverged) {
        ++statistics.checksumsDiverged;
        // Who captures them wants each.
        if (divergences.size() < 64 && (settings.captureDivergences || peer.checksums.said())) {
            divergences.push_back(Divergence{.connection = peer.connection,
                                             .count = peer.checksums.divergences,
                                             .tick = kRecord->tick,
                                             .scope = kRecord->scope,
                                             .expected = *kExpected,
                                             .received = kRecord->checksum,
                                             .committed = settings.captureDivergences
                                                              ? peer.checksums.scopeAt(kRecord->tick)
                                                              : std::vector<std::vector<std::byte>>{}});
        }
    }
}

namespace {

/// `rawframe.replication.apply_inputs`: each connection's next input into its
/// player's input component.
class ApplyInputs final : public world::System {
public:
    explicit ApplyInputs(ReplicationServer::State& state) noexcept : state_(&state) {
    }
    result::Status run(world::SystemContext& context) noexcept override {
        state_->applyInputs(context.world);
        return {};
    }

private:
    ReplicationServer::State* state_;
};

/// `rawframe.replication.publish`: committed state out to every connection.
class Publish final : public world::System {
public:
    explicit Publish(ReplicationServer::State& state) noexcept : state_(&state) {
    }
    result::Status run(world::SystemContext& context) noexcept override {
        state_->publish(context.world, context.tick);
        // The tick's mappings to peers it sent no state to go now too.
        state_->sessions->flush();
        return {};
    }

private:
    ReplicationServer::State* state_;
};

} // namespace

ReplicationServer::ReplicationServer(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

ReplicationServer::~ReplicationServer() = default;

result::Result<std::unique_ptr<ReplicationServer>> ReplicationServer::create(network::Sessions& sessions,
                                                                             ServerReplicationSettings settings) {
    for (const ComponentCodec& codec : settings.table.components) {
        if (!codec.valid()) {
            return refuse(result::ErrorClass::InvalidArgument,
                          ReplicationError::FieldUnsupported,
                          "a replicated component's field lies outside its value");
        }
        // It would never arrive, and nothing would say so.
        const std::size_t kHolds = std::min(settings.stateBytesPerPublish, sessions.maximumDatagramPayload());
        if (codec.wireSize() + kRecordHead + kStateHeaderRoom > kHolds) {
            const auto kId = schema::formatStableIdText(codec.component.value);
            return std::unexpected<result::Error>{
                refuse(result::ErrorClass::InvalidArgument,
                       ReplicationError::Malformed,
                       "a replicated component's value is larger than a publish or a datagram holds")
                    .error()
                    .clone()
                    .withContext("component", std::string_view{kId.data(), kId.size()})
                    .withContext("bytes", std::to_string(codec.wireSize()))
                    .withContext("bytesHeld",
                                 std::to_string(kHolds - std::min(kHolds, kRecordHead + kStateHeaderRoom)))};
        }
    }
    if ((settings.input && !settings.input->valid()) || (settings.perception && !settings.input) ||
        settings.maximumMapped == 0 || settings.maximumMapped > kMostMapped ||
        settings.mappingBytesPerPublish < kLargestDeclarationFrame ||
        settings.mappingBytesPerPublish > kMostMappingBytesPerPublish || settings.mappingsPerPublish == 0 ||
        settings.mappingsPerPublish > kMostMappingsPerPublish || settings.inputFutureWindow == 0 ||
        settings.paceInterval == 0 || settings.statePeriod == 0 ||
        settings.targetInputLead >= settings.inputFutureWindow ||
        (!settings.ownTicket.empty() && settings.ownStateBytesPerPublish < settings.stateBytesPerPublish)) {
        return refuse(result::ErrorClass::InvalidArgument,
                      ReplicationError::Malformed,
                      "the input codec is invalid, or a replication bound is zero or past its most");
    }
    if (settings.place && (settings.place->axes.empty() || settings.place->axes.size() > 3 ||
                           !std::ranges::all_of(settings.place->axes, [](const WireField& field) {
                               return field.kind == WireKind::F32 || field.kind == WireKind::F64;
                           }))) {
        return refuse(result::ErrorClass::InvalidArgument,
                      ReplicationError::Malformed,
                      "a place is one to three floating-point axes");
    }
    if (settings.interest) {
        const InterestSettings& interest = *settings.interest;
        const bool kAxes = !interest.axes.empty() && interest.axes.size() <= 3 &&
                           std::ranges::all_of(interest.axes, [](const WireField& field) {
                               return field.kind == WireKind::F32 || field.kind == WireKind::F64;
                           });
        // Written so that a radius that is not a number fails too.
        if (!kAxes || !(interest.radius > 0) || !(interest.leaveRadius >= interest.radius) ||
            !std::isfinite(interest.leaveRadius)) {
            return refuse(result::ErrorClass::InvalidArgument,
                          ReplicationError::Malformed,
                          "interest takes one to three floating-point axes, a positive radius, and a leaving radius "
                          "no smaller");
        }
    }
    auto state = std::make_unique<State>();
    state->sessions = &sessions;
    state->settings = std::move(settings);
    for (const ComponentCodec& codec : state->settings.table.components) {
        state->naming.push_back(codec.namesEntities() ? 1 : 0);
        state->foretold.push_back(std::ranges::contains(state->settings.predicted, codec.component) ? 1 : 0);
        state->ownOnly.push_back(std::ranges::contains(state->settings.own, codec.component) ? 1 : 0);
        const bool kShownBetween = std::ranges::contains(state->settings.interpolated, codec.component);
        if (kShownBetween && codec.component == world::Jumps::kComponentTypeId) {
            state->jumps = state->withJumps.size();
        }
        state->withJumps.push_back(kShownBetween ? 1 : 0);
    }
    for (const schema::ComponentTypeId& component : state->settings.own) {
        if (!std::ranges::contains(state->settings.table.components, component, &ComponentCodec::component)) {
            return refuse(result::ErrorClass::InvalidArgument,
                          ReplicationError::Malformed,
                          "a component sent to its own player alone is replicated");
        }
    }
    for (const schema::ComponentTypeId& component : state->settings.predicted) {
        const auto& kTable = state->settings.table.components;
        const auto kCodec = std::ranges::find(kTable, component, &ComponentCodec::component);
        if (kCodec == kTable.end()) {
            return refuse(result::ErrorClass::InvalidArgument,
                          ReplicationError::Malformed,
                          "a predicted component is not replicated");
        }
        state->predicted.push_back(static_cast<std::size_t>(kCodec - kTable.begin()));
    }
    state->scope = scopeFingerprint(state->settings.predicted);
    // A client may ask for smaller datagrams than this side's. One that no value
    // of a component goes into would never get it, and nothing would say so.
    const auto& kTable = state->settings.table.components;
    if (const auto kLargest = std::ranges::max_element(kTable, {}, &ComponentCodec::wireSize);
        kLargest != kTable.end()) {
        const std::size_t kLeast = kLargest->wireSize() + kRecordHead + kStateHeaderRoom;
        const auto kId = schema::formatStableIdText(kLargest->component.value);
        sessions.requireDatagram(kLeast,
                                 "component " + std::string{kId.data(), kId.size()} + " needs datagrams of " +
                                     std::to_string(kLeast) + " bytes, and this client asked for smaller ones");
    }
    return std::make_unique<ReplicationServer>(std::move(state));
}

result::Status ReplicationServer::declareSystems(const schema::SchemaRegistry& registry,
                                                 std::vector<world::SystemDeclaration>& systems) noexcept {
    State& state = *state_;
    state.table.clear();
    state.rows.clear();
    state.forgetValues();
    state.playerComponents.clear();
    state.inputWrites.clear();
    state.input.reset();
    state.perception.reset();
    state.positions.reset();
    state.placeAt.reset();
    for (const ComponentCodec& codec : state.settings.table.components) {
        if (state.settings.place && state.settings.place->position == codec.component) {
            state.placeAt = state.table.size();
        }
        RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kId, registry.find(codec.component));
        const schema::ComponentDescriptor& descriptor = registry.descriptor(kId);
        if (!descriptor.plainData || descriptor.size != codec.size) {
            return refuse(result::ErrorClass::InvalidArgument,
                          ReplicationError::FieldUnsupported,
                          "a replicated component is not plain data of its codec's size");
        }
        state.table.push_back(kId);
        const std::array<world::ColumnTerm, 1> kTerm = {world::ColumnTerm{kId, world::Access::Read}};
        RAWFRAME_TRY_ASSIGN(world::ColumnQuery query, world::ColumnQuery::resolve(kTerm, registry));
        state.rows.emplace_back(std::move(query));
    }
    for (const schema::ComponentTypeId kComponent : state.settings.playerComponents) {
        RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kId, registry.find(kComponent));
        state.playerComponents.push_back(kId);
    }
    if (state.settings.input) {
        RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kId, registry.find(state.settings.input->component));
        if (registry.descriptor(kId).size != state.settings.input->size) {
            return refuse(result::ErrorClass::InvalidArgument,
                          ReplicationError::FieldUnsupported,
                          "the input component is not its codec's size");
        }
        state.input = kId;
        state.inputWrites.push_back(kId);
        if (state.settings.perception) {
            RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kSeen, registry.find(Perception::kComponentTypeId));
            if (registry.descriptor(kSeen).size != sizeof(Perception)) {
                return refuse(result::ErrorClass::InvalidArgument,
                              ReplicationError::FieldUnsupported,
                              "the perception component is not the engine's");
            }
            state.perception = kSeen;
            state.inputWrites.push_back(kSeen);
        }
    }
    state.fastened.clear();
    for (const Fastening& rule : state.settings.fastenings) {
        const auto& kCodecs = state.settings.table.components;
        const auto kAttachment = std::ranges::find(kCodecs, rule.attachment, &ComponentCodec::component);
        const auto kPose = std::ranges::find(kCodecs, rule.pose, &ComponentCodec::component);
        if (kAttachment == kCodecs.end() || kPose == kCodecs.end() || kPose->namesEntities() ||
            !kAttachment->namesEntities()) {
            return refuse(result::ErrorClass::InvalidArgument,
                          ReplicationError::FieldUnsupported,
                          "an attachment that names what it hangs on, and its pose, both replicate");
        }
        state.fastened.push_back({.attachment = static_cast<std::size_t>(kAttachment - kCodecs.begin()),
                                  .pose = static_cast<std::size_t>(kPose - kCodecs.begin()),
                                  .rule = rule});
    }
    state.reads = state.table;
    if (state.settings.interest) {
        const InterestSettings& interest = *state.settings.interest;
        RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kId, registry.find(interest.position));
        const std::size_t kSize = registry.descriptor(kId).size;
        state.positionSize = kSize;
        if (!std::ranges::all_of(interest.axes, [&](const WireField& field) {
                return field.offset <= kSize && widthOf(field.kind) <= kSize - field.offset;
            })) {
            return refuse(result::ErrorClass::InvalidArgument,
                          ReplicationError::FieldUnsupported,
                          "an interest axis lies outside the position component");
        }
        const std::array<world::ColumnTerm, 1> kTerm = {world::ColumnTerm{kId, world::Access::Read}};
        RAWFRAME_TRY_ASSIGN(world::ColumnQuery query, world::ColumnQuery::resolve(kTerm, registry));
        state.positions.emplace(std::move(query));
        if (std::ranges::find(state.reads, kId) == state.reads.end()) {
            state.reads.push_back(kId);
        }
    }
    state.systems.clear();
    state.systems.push_back(std::make_unique<ApplyInputs>(state));
    state.systems.push_back(std::make_unique<Publish>(state));
    systems.push_back(world::SystemDeclaration{.identity = "rawframe.replication.apply_inputs",
                                               .phase = world::Phase::ApplyInputs,
                                               .writes = state.inputWrites,
                                               .system = state.systems[0].get()});
    // What an edited World holds still goes to its viewers.
    systems.push_back(world::SystemDeclaration{.identity = "rawframe.replication.publish",
                                               .phase = world::Phase::Replication,
                                               .reads = state.reads,
                                               .editing = true,
                                               .system = state.systems[1].get()});
    return {};
}

void ReplicationServer::forgetWorld() noexcept {
    State& state = *state_;
    for (auto& [id, peer] : state.peers) {
        state.sessions->close(peer.connection);
    }
    state.peers.clear();
    state.forgetValues();
}

void ReplicationServer::pump(world::World& world, world::TickIndex tick) {
    State& state = *state_;
    // The time between two pumps counts for a tenth of a second at most: a server
    // that stood still itself has not seen the World stand.
    const auto kSince = std::exchange(state.pumped, state.sessions->now());
    state.stood = state.stood + std::min(state.pumped - kSince, execution::MonotonicDuration::fromMilliseconds(100));
    if (tick.value != state.pumpTick) {
        state.tickBefore = std::exchange(state.pumpTick, tick.value);
        state.stood = {};
    }
    state.sessions->setTickOrigin(tick.value);
    state.takeWaitingCommands();
    state.limitCommands();
    state.events.clear();
    state.sessions->pump(state.events);
    for (network::SessionEvent& event : state.events) {
        const auto kPeer = state.peers.find(event.connection.value);
        switch (event.kind) {
        case network::SessionEventKind::Admitted: {
            // A connection whose frames cannot hold one mapping frame
            // could be told of nothing.
            if (event.accept.maximumFrame < kLeastFramePayload) {
                state.sessions->close(event.connection);
                break;
            }
            // No system runs between ticks, so the player is made directly.
            auto player = world.create();
            bool made = player.has_value();
            for (const schema::ComponentRuntimeId kId : state.playerComponents) {
                if (!made) {
                    break;
                }
                std::vector<std::byte> zero(world.registry().descriptor(kId).size);
                made = world.insertErased(*player, kId, zero.data()).has_value();
            }
            if (!made) {
                if (player.has_value()) {
                    static_cast<void>(world.destroy(*player));
                }
                state.sessions->close(event.connection);
                break;
            }
            // Input ticks start after the origin, so "consumed through the
            // origin" names nothing consumed yet.
            const auto kIdentity = world_runtime::playerIdentity(event.requestedSession);
            const bool kOwn = behindOwn(event.ticket, state.settings.ownTicket).has_value();
            state.peers[event.connection.value] =
                Peer{.connection = event.connection,
                     .accept = event.accept,
                     .player = *player,
                     .identity = kIdentity,
                     .stateBytesPerPublish =
                         kOwn ? state.settings.ownStateBytesPerPublish : state.settings.stateBytesPerPublish,
                     .viewer = ++state.lastViewer,
                     .nextInputTick = event.accept.tickOrigin + 1,
                     .consumedInputTick = event.accept.tickOrigin,
                     .own = kOwn};
            if (state.settings.perception) {
                // The fastenings were found right as the server was made.
                static_cast<void>(state.peers[event.connection.value].hangers.prepare(
                    state.settings.fastenings, state.settings.table.components, true));
            }
            if (kIdentity.has_value() && state.settings.presence != nullptr) {
                state.settings.presence->joined(world, *player, *kIdentity);
            }
            break;
        }
        case network::SessionEventKind::Event:
            // The command lane is the only one a client sends on:
            // its sessions refuse a stream on any other.
            if (kPeer != state.peers.end() && event.eventLane == kGameCommandLane) {
                state.onCommand(kPeer->second, event.payloadType, std::move(event.payload), false);
                if (kPeer->second.gone) {
                    state.forget(world, kPeer);
                }
            }
            break;
        case network::SessionEventKind::Frame:
            if (kPeer != state.peers.end()) {
                state.onFrame(world, kPeer->second, event);
                if (kPeer->second.gone) {
                    state.forget(world, kPeer);
                }
            }
            break;
        case network::SessionEventKind::Datagram:
            if (kPeer != state.peers.end()) {
                state.onInput(kPeer->second, event);
                if (kPeer->second.gone) {
                    state.forget(world, kPeer);
                }
            }
            break;
        case network::SessionEventKind::Ended:
            if (kPeer != state.peers.end()) {
                state.forget(world, kPeer);
            }
            break;
        case network::SessionEventKind::Rejected:
            break;
        }
    }
}

std::optional<std::uint64_t>
ReplicationServer::sentSince(std::uint32_t viewer, world::EntityHandle entity, std::uint64_t tick) const noexcept {
    for (const auto& [id, peer] : state_->peers) {
        if (peer.viewer != viewer) {
            continue;
        }
        if (entity == peer.player) {
            return 0;
        }
        const Mapping* const kMapped = peer.mapped.find(entity);
        if (kMapped != nullptr && kMapped->firstSent.has_value()) {
            // Retiring, it was seen until it went out of interest, as a
            // retired one was.
            return !kMapped->retiringSince.has_value() || tick < *kMapped->retiringSince ? kMapped->firstSent
                                                                                         : std::nullopt;
        }
        const auto kThen = std::ranges::find_if(peer.retired, [&](const Sent& gone) {
            return gone.entity == entity && gone.from <= tick && tick < gone.until;
        });
        return kThen != peer.retired.end() ? std::optional{kThen->from} : std::nullopt;
    }
    return std::nullopt;
}

world::EntityHandle ReplicationServer::playerOf(std::uint32_t viewer) const noexcept {
    const auto kFound = std::ranges::find_if(state_->peers, [viewer](const auto& each) {
        return each.second.viewer == viewer;
    });
    return kFound != state_->peers.end() ? kFound->second.player : world::EntityHandle{};
}

StatesSeen ReplicationServer::statesSeen(const Perception& seen) const noexcept {
    const auto kFound = std::ranges::find_if(state_->peers, [&](const auto& each) {
        return each.second.viewer == seen.viewer;
    });
    if (kFound == state_->peers.end()) {
        return {.from = seen.baseTick, .ticks = 1, .fraction = seen.fraction};
    }
    const Peer& peer = kFound->second;
    // Between two states it answered for, those lost between them passed over.
    // What it has not answered for yet counts as come, at the ticks
    // `publishTo` publishes at; and so does all of a longer gap, since what a
    // client answers for is its own word, and leaving states out would take
    // every body back as far as it likes.
    const std::uint64_t kPeriod = state_->settings.statePeriod;
    std::uint64_t from = seen.baseTick - std::min((seen.baseTick + peer.connection.value) % kPeriod, seen.baseTick);
    std::uint64_t until = from + kPeriod;
    if (const auto kLater = std::ranges::upper_bound(peer.heard, seen.baseTick);
        kLater != peer.heard.begin() && kLater != peer.heard.end() &&
        *kLater - *std::prev(kLater) <= (kLostInARow + 1) * kPeriod) {
        from = *std::prev(kLater);
        until = *kLater;
    }
    const std::uint64_t kTicks = until - from;
    return {.from = from,
            .ticks = static_cast<std::uint32_t>(kTicks),
            .fraction = static_cast<std::uint16_t>((((seen.baseTick - from) * 65536) + seen.fraction) / kTicks)};
}

std::optional<StatesSeen> ReplicationServer::lateStatesSeen(const Perception& seen,
                                                            world::EntityHandle entity) const noexcept {
    const State& state = *state_;
    const auto kFound = std::ranges::find_if(state.peers, [&](const auto& each) {
        return each.second.viewer == seen.viewer;
    });
    const Mapping* const kMapping = kFound != state.peers.end() ? kFound->second.mapped.find(entity) : nullptr;
    if (kMapping == nullptr || kMapping->late.empty()) {
        return std::nullopt;
    }
    const std::uint32_t kBehind = state.settings.perceptionBehind;
    const double kSeen = static_cast<double>(seen.baseTick) + (seen.fraction / 65536.0);
    // As far back as the longest link is made up for, and not further.
    const double kLeast =
        std::max(static_cast<double>(state.pumpTick) - kBehind - state.mostLagOf(kFound->second), 0.0);
    const double kAt = std::max(kMapping->late.momentOf(kSeen, kBehind), std::min(kLeast, kSeen));
    if (const auto kWay = kMapping->late.wayAt(kAt, kBehind); kWay.has_value()) {
        // Nor to where it stood longer ago than that, waiting for a state: which
        // of them never came is the client's own word.
        const auto kTicks = static_cast<double>(kWay->to - kWay->from);
        const double kAlong = std::max(kWay->along, (kLeast - static_cast<double>(kWay->from)) / kTicks);
        if (kAlong >= 1) {
            return StatesSeen{.from = kWay->to, .ticks = 1};
        }
        return StatesSeen{.from = kWay->from,
                          .ticks = static_cast<std::uint32_t>(kWay->to - kWay->from),
                          .fraction = static_cast<std::uint16_t>(kAlong * 65536)};
    }
    if (kAt == kSeen) {
        return std::nullopt;
    }
    const double kBase = std::floor(kAt);
    return statesSeen({.baseTick = static_cast<std::uint64_t>(kBase),
                       .fraction = static_cast<std::uint16_t>((kAt - kBase) * 65536),
                       .viewer = seen.viewer});
}

ServerReplicationStatistics ReplicationServer::statistics() const noexcept {
    return state_->statistics;
}

namespace {

template <typename Vector> std::size_t capacityBytes(const Vector& vector) noexcept {
    return vector.capacity() * sizeof(typename Vector::value_type);
}

/// What a map's node holds beside its entry: three links and a color.
constexpr std::size_t kNodeOverhead = 32;

} // namespace

std::size_t ReplicationServer::heldBytes() const noexcept {
    const State& state = *state_;
    std::size_t bytes = state.kept.heldBytes() + capacityBytes(state.named) + capacityBytes(state.places) +
                        (state.positions ? state.positions->heldBytes() : 0) + state.moved.heldBytes() +
                        capacityBytes(state.entities) + capacityBytes(state.filed) + capacityBytes(state.buckets) +
                        capacityBytes(state.unitAt) + capacityBytes(state.asked) + capacityBytes(state.reachable) +
                        capacityBytes(state.entering) + capacityBytes(state.heldMark) +
                        capacityBytes(state.candidates) + capacityBytes(state.records) + capacityBytes(state.datagram) +
                        capacityBytes(state.frame) + capacityBytes(state.inDatagram) + capacityBytes(state.looking) +
                        capacityBytes(state.unsettling) + capacityBytes(state.comings) + capacityBytes(state.fit);
    for (const ChangedRows& kRows : state.rows) {
        bytes += kRows.heldBytes();
    }
    for (const State::Changed& kChanged : state.changed) {
        bytes += sizeof(State::Changed) + capacityBytes(kChanged.entities) + capacityBytes(kChanged.appeared) +
                 capacityBytes(kChanged.gone) + capacityBytes(kChanged.moved);
    }
    for (const auto& [id, peer] : state.peers) {
        bytes += sizeof(Peer) + kNodeOverhead + capacityBytes(peer.retired) + capacityBytes(peer.lastCommand) +
                 (peer.byNetEntity.size() * (sizeof(std::pair<std::uint32_t, world::EntityHandle>) + kNodeOverhead));
        bytes += peer.mapped.capacity() * sizeof(Mappings::Entry) + capacityBytes(peer.unsettled) +
                 peer.hangers.heldBytes() + peer.nearness.due.heldBytes() + capacityBytes(peer.nearness.undone);
        for (const auto& [entity, mapping] : peer.mapped) {
            bytes += capacityBytes(mapping.replicas) + mapping.late.heldBytes();
            for (const Replica& replica : mapping.replicas) {
                bytes += replica.lastSent.heapBytes();
            }
        }
        bytes += (peer.commandsWaiting.size() * sizeof(PostedCommand)) + peer.commandBytesWaiting;
        for (const auto& [tick, waiting] : peer.waitingInputs) {
            bytes += sizeof(Waiting) + kNodeOverhead + capacityBytes(waiting.command);
        }
        for (const SentState& sent : peer.sent) {
            bytes += sizeof(SentState) + capacityBytes(sent.records) + capacityBytes(sent.late);
        }
    }
    return bytes;
}

std::size_t ReplicationServer::connections() const noexcept {
    return state_->peers.size();
}

bool ReplicationServer::playing(world_runtime::PlayerIdentity identity) const noexcept {
    return std::ranges::any_of(state_->peers, [identity](const auto& entry) {
        return entry.second.identity == identity;
    });
}

void ReplicationServer::leaveAll(world::World& world) noexcept {
    if (state_->settings.presence == nullptr) {
        return;
    }
    for (const auto& [id, peer] : state_->peers) {
        if (peer.identity.has_value() && world.alive(peer.player)) {
            state_->settings.presence->leaving(world, peer.player, *peer.identity);
        }
    }
}

void ReplicationServer::noticeStopping() noexcept {
    std::array<std::byte, 8> bytes{};
    network::Writer writer{bytes};
    if (!network::encodeGracefulClose(writer, network::CloseNotice::ServerStopping).has_value()) {
        return;
    }
    for (auto& [id, peer] : state_->peers) {
        if (!peer.toldStopping) {
            peer.toldStopping =
                state_->sessions->sendFrame(peer.connection, network::ControlFrame::GracefulClose, writer.written())
                    .has_value();
        }
    }
}

void ReplicationServer::post(const world::World& world, const PostedMessage& message) noexcept {
    State& state = *state_;
    const Delivery kDelivery = message.kind < state.settings.messageDeliveries.size()
                                   ? state.settings.messageDeliveries[message.kind]
                                   : Delivery::Guaranteed;
    // A record the transport cannot keep on the game's lane ends its
    // connection there, which the next pump hears of: nothing sent reliably
    // is dropped. One sent unreliably goes in a datagram of its own.
    std::array<std::byte, kMaximumUnreliableValue + 8> datagram{};
    std::span<const std::byte> record;
    if (kDelivery != Delivery::Guaranteed) {
        network::Writer writer{datagram};
        if (!encodeGameRecord(writer, GameRecord{.kind = message.kind, .value = message.value}).has_value()) {
            ++state.statistics.messagesUndelivered;
            return;
        }
        record = writer.written();
    }
    const auto kSend = [&](Peer& peer) {
        const bool kSent =
            kDelivery == Delivery::Guaranteed
                ? state.sessions->sendEvent(peer.connection, kGameMessageLane, message.kind, message.value).has_value()
                : state.sessions
                      ->sendDatagram(peer.connection,
                                     network::DatagramRecord{.lane = network::DatagramLane::State,
                                                             .laneEpoch = peer.accept.replicationEpoch,
                                                             .sequence = ++peer.gameSequence,
                                                             .payloadType = kGameMessagePayload,
                                                             .payload = record})
                      .has_value();
        ++(kSent ? state.statistics.messagesSent : state.statistics.messagesUndelivered);
    };
    if (message.audience == Audience::Player) {
        const auto kPeer = std::ranges::find_if(state.peers, [&](const auto& peer) {
            return !peer.second.gone && peer.second.player == message.player;
        });
        if (kPeer == state.peers.end()) {
            ++state.statistics.messagesUndelivered;
            return;
        }
        kSend(kPeer->second);
        return;
    }
    std::optional<schema::ComponentRuntimeId> holding;
    if (message.audience == Audience::Holding) {
        const auto kFound = world.registry().find(message.holding);
        if (!kFound.has_value()) {
            ++state.statistics.messagesUndelivered;
            return;
        }
        holding = *kFound;
    }
    const auto kReaches = [&](const Peer& peer) {
        switch (message.audience) {
        case Audience::Player:
        case Audience::Everyone:
            return true;
        case Audience::Seeing: {
            if (peer.player == message.player) {
                return true;
            }
            // Seen once its first value went out, until it began to retire.
            const Mapping* const kMapped = peer.mapped.find(message.player);
            return kMapped != nullptr && kMapped->firstSent.has_value() && !kMapped->retiringSince.has_value();
        }
        case Audience::Holding:
            return world.hasErased(peer.player, *holding);
        }
        return false;
    };
    for (auto& [id, peer] : state.peers) {
        if (!peer.gone && kReaches(peer)) {
            kSend(peer);
        }
    }
}

bool ReplicationServer::terminate(world::World& world,
                                  world::EntityHandle player,
                                  const network::Termination& termination) noexcept {
    State& state = *state_;
    const auto kPeer = std::ranges::find_if(state.peers, [&](const auto& peer) {
        return !peer.second.gone && peer.second.player == player;
    });
    if (kPeer == state.peers.end()) {
        return false;
    }
    std::array<std::byte, network::kMaximumEngineRecord> record{};
    network::Writer writer{record};
    // What cannot be sent is not waited for: the session ends either way.
    if (network::encodeTermination(writer, termination).has_value()) {
        static_cast<void>(state.sessions->sendEvent(
            kPeer->second.connection, network::kEngineLane, network::kSessionTerminated, writer.written()));
    }
    state.sessions->closeAfterSending(kPeer->second.connection);
    state.forget(world, kPeer);
    ++state.statistics.terminated;
    return true;
}

void ReplicationServer::takeCommands(std::vector<ReceivedCommand>& into) {
    State& state = *state_;
    // A connection that ended, struck out, or was terminated since took its
    // player out of the World: what it asked for goes with it, as a message
    // to it would.
    for (std::size_t index = 0; index < state.commands.size(); ++index) {
        if (state.peers.contains(state.commandConnections[index])) {
            into.push_back(std::move(state.commands[index]));
        }
    }
    state.commands.clear();
    state.commandConnections.clear();
}

world::EntityHandle ReplicationServer::player(network::ConnectionId connection) const noexcept {
    const auto kPeer = state_->peers.find(connection.value);
    return kPeer == state_->peers.end() ? world::EntityHandle{} : kPeer->second.player;
}

std::vector<Divergence> ReplicationServer::takeDivergences() {
    return std::exchange(state_->divergences, {});
}

std::vector<network::ConnectionId> ReplicationServer::takeCommandsLost() {
    return std::exchange(state_->commandsLost, {});
}

std::vector<FallenBehind> ReplicationServer::takeFallenBehind() {
    return std::exchange(state_->fallenBehind, {});
}

std::vector<ConnectionTraffic> ReplicationServer::connectionTraffic() const {
    std::vector<ConnectionTraffic> made;
    made.reserve(state_->peers.size());
    for (const auto& [kId, kPeer] : state_->peers) {
        made.push_back(ConnectionTraffic{
            .connection = kPeer.connection,
            .player = kPeer.player,
            .mapped = kPeer.mapped.size(),
            .stateDatagrams = kPeer.stateDatagrams,
            .stateBytes = kPeer.stateBytes,
            .recordsSent = kPeer.recordsSent,
            .recordsResent = kPeer.recordsResent,
            .recordsResentNeedlessly = kPeer.recordsResentNeedlessly,
            .recordsDeferred = kPeer.recordsDeferred,
            .waitsTicks = kPeer.waitsTicks,
            .inputWindows = kPeer.inputWindows,
            .inputBytes = kPeer.inputBytes,
            .unacknowledged = static_cast<std::size_t>(std::ranges::count(kPeer.sent, false, &SentState::acknowledged)),
            .lagTicks = kPeer.lag,
            .divergences = kPeer.checksums.divergences});
    }
    return made;
}

std::uint64_t ReplicationServer::divergences(network::ConnectionId connection) const noexcept {
    const auto kPeer = state_->peers.find(connection.value);
    return kPeer == state_->peers.end() ? 0 : kPeer->second.checksums.divergences;
}

} // namespace rawframe::world_replication
