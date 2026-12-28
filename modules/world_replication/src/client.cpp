#include "rawframe/world_replication/client.h"

#include "changed_rows.h"
#include "hanging.h"
#include "interpolation.h"
#include "prediction.h"
#include "rawframe/network/close.h"
#include "rawframe/world_replication/checksum.h"
#include "rawframe/world_replication/errors.h"
#include "rawframe/world_replication/records.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <deque>
#include <limits>
#include <map>
#include <utility>
#include <vector>

namespace rawframe::world_replication {

namespace {

std::unexpected<result::Error> refuse(result::ErrorClass errorClass, ReplicationError error, std::string_view why) {
    return result::fail(errorClass, kReplicationDomain, code(error), why);
}

/// The client time dilation: input more than `kInputLeadSlack`
/// ticks ahead of the target lead is brought back by leaving one sample in
/// `kDilationSamples` unlabelled (`client_dilation_max`, a fifth).
constexpr std::uint64_t kDilationSamples = 5;
/// The most a client late more than once names later ticks at a time: a
/// fifteenth of a second.
constexpr std::int64_t kJumpsASecond = 15;

struct Staged {
    std::uint32_t net = 0;
    world::EntityHandle entity;
    std::size_t component = 0;
    std::size_t offset = 0;
    Says says = Says::Value;
    std::uint64_t waited = 0;
};

/// Entities by the IDs this client mirrors them under.
class MirrorNames final : public EntityNames {
public:
    explicit MirrorNames(const std::map<std::uint32_t, world::EntityHandle>& mirrored) noexcept : mirrored_(&mirrored) {
    }
    [[nodiscard]] std::uint32_t netOf(world::EntityHandle entity) const noexcept override {
        for (const auto& [kNet, kEntity] : *mirrored_) {
            if (kEntity == entity) {
                return kNet;
            }
        }
        return 0;
    }
    [[nodiscard]] world::EntityHandle entityOf(std::uint32_t net) const noexcept override {
        const auto kFound = mirrored_->find(net);
        return kFound != mirrored_->end() ? kFound->second : world::EntityHandle{};
    }

private:
    const std::map<std::uint32_t, world::EntityHandle>* mirrored_;
};

} // namespace

struct ReplicationClient::State {
    network::Sessions* sessions = nullptr;
    world::World* world = nullptr;
    ClientReplicationSettings settings;
    std::vector<schema::ComponentRuntimeId> table;
    ClientReplicationStatistics statistics;

    std::optional<network::ConnectionId> connection;
    std::optional<network::RejectReason> rejection;
    std::string rejectionSaid;
    bool serverStopping = false;
    std::optional<network::Termination> termination;
    bool ended = false;
    std::optional<Prediction> prediction;
    std::optional<Interpolation> interpolation;
    std::optional<TickBlend> tickBlend;
    ShownInstead instead;
    /// What hangs on what, and the poses that follow from it.
    Hangers hangers;
    std::vector<Hangers::Shown> shown;
    /// Table indices of the neighborhood components, and scratch.
    std::vector<std::size_t> neighborhood;
    std::vector<NeighborValue> neighborValues;
    /// By table index: which predicted component it is, if any.
    std::vector<std::optional<std::size_t>> predictedIndex;
    /// Each predicted component's table index, and the scope's fingerprint.
    std::vector<std::size_t> predictedTable;
    std::uint64_t scope = 0;
    std::uint64_t checksumsSent = 0;
    /// The latest checksum records sent, for a development capture.
    std::deque<ChecksumCapture> captures;

    /// What this client knows of one admitted session, made anew for the
    /// next: a server that started again counts everything from nought, and
    /// one that did not still counts a new session's records from nought.
    struct Session {
        std::optional<network::Accept> accept;
        std::map<std::uint32_t, world::EntityHandle> mirrored;
        /// The same the other way, by the entity's slot.
        std::vector<std::pair<world::EntityHandle, std::uint32_t>> netAt;
        /// The server tick each entity's component was last applied at.
        std::map<std::pair<std::uint32_t, std::size_t>, std::uint64_t> appliedAt;
        world::EntityHandle owned;
        std::uint32_t ownedNet = 0;
        std::uint64_t confirmations = 0;
        std::uint64_t serverTick = 0;
        std::uint64_t shownTick = 0;
        std::optional<double> shownMoment;
        bool stateHeard = false;
        /// Whether a state had anything of the World it joined, the last ID
        /// declared by then, how many up to it are unheard of and how many came
        /// since, the last of them at the server's tick `joinedAt`.
        bool joined = false;
        std::uint32_t joinedLast = 0;
        std::uint32_t unheardOf = 0;
        std::uint32_t arrived = 0;
        std::uint64_t joinedAt = 0;
        std::uint64_t stateSequence = 0;
        std::uint64_t consumedInputTick = 0;
        /// State datagrams received, for the next acknowledgement.
        StateAck received;
        bool acknowledgementDue = false;
        /// The oldest received since the last acknowledgement, while one is
        /// due.
        std::uint64_t oldestUnsaid = 0;

        // Input: commands for consecutive input ticks not yet consumed.
        std::uint64_t nextInputTick = 0;
        std::uint64_t paceSequence = 0;
        /// Samples still to leave unlabelled, and those labelled since the
        /// last.
        std::uint64_t holdBack = 0;
        std::uint64_t sinceHeld = 0;
        /// Whether every sample is left so, not one in a few: so far ahead
        /// that the server refuses its commands.
        bool unheard = false;
        /// Samples left unlabelled since the last pace.
        std::uint64_t heldSince = 0;
        /// Whether the next pace measured mostly before the last jump ahead;
        /// and the lead the last signal measured, or the one a jump made.
        bool jumped = false;
        std::optional<std::int64_t> lastLead;
        std::map<std::uint64_t, std::vector<std::byte>> unconsumed;
        std::uint64_t inputSequence = 0;
        /// The unreliable game messages taken, by sequence and, for an
        /// ordered kind, the newest of each kind.
        SequenceWindow messagesSeen;
        std::vector<std::uint64_t> newestMessage;
    };
    Session session;
    MirrorNames names{session.mirrored};

    std::vector<network::SessionEvent> events;
    std::vector<std::byte> staging;
    std::vector<Staged> staged;
    std::vector<std::byte> scratch;
    /// The rows of each component shown between states or ticks, by its place
    /// in the table: what tells of a write that was not the showing's own.
    std::vector<std::pair<std::size_t, ChangedRows>> shownRows;

    void acknowledge(MappingRun run) {
        scratch.resize(32);
        network::Writer writer{scratch};
        if (encodeMappingDeclaration(
                writer, MappingDeclaration{.replicationEpoch = session.accept->replicationEpoch, .run = run})
                .has_value()) {
            static_cast<void>(sessions->sendFrame(*connection, network::ControlFrame::MappingAck, writer.written()));
        }
    }

    /// A declaration: each of its IDs mirrored by a new entity, none of
    /// them held already and no more than the bound in all.
    void declare(const MappingDeclaration& declaration) {
        const MappingRun kRun = declaration.run;
        const std::uint64_t kEnd = std::uint64_t{kRun.first.value} + kRun.count;
        const auto kHeld = session.mirrored.lower_bound(kRun.first.value);
        if (kRun.count > settings.maximumMapped - session.mirrored.size() ||
            (kHeld != session.mirrored.end() && kHeld->first < kEnd)) {
            sessions->close(*connection);
            return;
        }
        for (std::uint64_t id = kRun.first.value; id < kEnd; ++id) {
            auto entity = world->create();
            if (!entity.has_value()) {
                sessions->close(*connection);
                return;
            }
            session.mirrored.emplace_hint(session.mirrored.end(), static_cast<std::uint32_t>(id), *entity);
            session.netAt.resize(std::max(session.netAt.size(), std::size_t{entity->slot} + 1));
            session.netAt[entity->slot] = {*entity, static_cast<std::uint32_t>(id)};
            if (declaration.ownedFirst && id == kRun.first.value) {
                session.owned = *entity;
                session.ownedNet = kRun.first.value;
            }
        }
        acknowledge(kRun);
    }

    /// Whether `net` is of the World this client joined and nothing of it came.
    [[nodiscard]] bool awaits(std::uint32_t net) const {
        if (session.unheardOf == 0 || net > session.joinedLast) {
            return false;
        }
        const auto kFirst = session.appliedAt.lower_bound({net, 0});
        return kFirst == session.appliedAt.end() || kFirst->first.first != net;
    }

    /// A retirement: what of each run it holds, let go. Only what is held
    /// is walked, whatever a run's count.
    void retire(const MappingRetirement& retirement) {
        for (const MappingRun& kRun : retirement.runs) {
            const std::uint64_t kEnd = std::uint64_t{kRun.first.value} + kRun.count;
            auto at = session.mirrored.lower_bound(kRun.first.value);
            while (at != session.mirrored.end() && at->first < kEnd) {
                session.unheardOf -= awaits(at->first) ? 1 : 0;
                static_cast<void>(world->destroy(at->second));
                if (at->second == session.owned) {
                    session.owned = {};
                    session.ownedNet = 0;
                    if (prediction) {
                        prediction->reset();
                    }
                }
                if (interpolation) {
                    interpolation->retire(at->first);
                }
                if (tickBlend) {
                    tickBlend->retire(at->first);
                }
                at = session.mirrored.erase(at);
            }
            hangers.retire(kRun.first.value, kEnd);
            // IDs are never reused in an epoch, so nothing late can reach a
            // replacement; what is kept of the retired ones can go.
            session.appliedAt.erase(session.appliedAt.lower_bound({kRun.first.value, 0}),
                                    kEnd > std::numeric_limits<std::uint32_t>::max()
                                        ? session.appliedAt.end()
                                        : session.appliedAt.lower_bound({static_cast<std::uint32_t>(kEnd), 0}));
        }
    }

    /// Shows what lies between states and ticks. A value at rest is left as it
    /// was shown, but where something else wrote it since, as a clip that moves
    /// its field or a present system may: then it is shown again.
    void show() {
        for (auto& [component, rows] : shownRows) {
            const auto kWake = [&, index = component](world::EntityHandle entity) {
                if (entity.slot < session.netAt.size() && session.netAt[entity.slot].first == entity) {
                    const std::uint32_t kNet = session.netAt[entity.slot].second;
                    if (interpolation) {
                        interpolation->wake(kNet, index);
                    }
                    if (tickBlend) {
                        tickBlend->wake(kNet, index);
                    }
                }
            };
            rows.walk(*world, [&](const world::ColumnChunk& chunk, std::size_t first, std::size_t end, bool changed) {
                if (changed) {
                    std::ranges::for_each(chunk.entities.subspan(first, end - first), kWake);
                }
            });
            std::ranges::for_each(rows.left(), kWake);
        }
        if (interpolation) {
            interpolation->show(*world, session.mirrored, table);
        }
        if (tickBlend) {
            tickBlend->show(*world, session.mirrored, table);
        }
        // What this wrote is as it should be.
        for (auto& [component, rows] : shownRows) {
            rows.walk(*world, [](const world::ColumnChunk&, std::size_t, std::size_t, bool) {});
        }
    }

    /// Nothing mirrored stays, and the next session starts from nothing.
    void forget() {
        for (const auto& [id, entity] : session.mirrored) {
            static_cast<void>(world->destroy(entity));
        }
        if (prediction) {
            prediction->reset();
        }
        if (interpolation) {
            interpolation->reset();
        }
        if (tickBlend) {
            tickBlend->reset();
        }
        session = Session{};
        hangers.reset();
    }

    /// The session is over. The ticks it reached are still read.
    void end() {
        ended = true;
        const std::uint64_t kServerTick = session.serverTick;
        const std::uint64_t kShownTick = session.shownTick;
        forget();
        session.serverTick = kServerTick;
        session.shownTick = kShownTick;
    }

    void onFrame(const network::SessionEvent& event) {
        const auto kType = static_cast<network::ControlFrame>(event.frameType);
        if (kType == network::ControlFrame::GracefulClose) {
            serverStopping =
                serverStopping || network::decodeGracefulClose(event.payload) == network::CloseNotice::ServerStopping;
            return;
        }
        if (kType == network::ControlFrame::MappingDeclare) {
            const auto kDeclaration = decodeMappingDeclaration(event.payload);
            if (kDeclaration.has_value() && kDeclaration->replicationEpoch == session.accept->replicationEpoch) {
                declare(*kDeclaration);
            }
            return;
        }
        if (kType == network::ControlFrame::MappingRetire) {
            const auto kRetirement = decodeMappingRetirement(event.payload);
            if (kRetirement.has_value() && kRetirement->replicationEpoch == session.accept->replicationEpoch) {
                retire(*kRetirement);
            }
        }
    }

    /// The server says how early this client's input arrives; a client that
    /// is late labels its next commands further ahead at once, and one far
    /// early, as a client is that stalled, was paced ahead, and made up what
    /// it owed, leaves samples unlabelled until it is not: one in five, or
    /// all of them where it stays past the greatest lead, whose commands the
    /// server refuses. A predicting client steps again for each state as many
    /// ticks as its lead.
    /// A client late after a stall is making up the ticks it owed,
    /// over a frame or a few, and a jump for that left it as far early once
    /// it had, for as long as the fifths took: so a client jumps only for a
    /// lateness two signals in a row find, the second no less late, and
    /// not while it shrinks as the owed ticks are made up; and then never
    /// by more than a fifteenth of a second, lateness left over being
    /// the next signal's. The first signal, on admission, late for the way
    /// there, jumps all of it at once. A tick once labelled keeps its
    /// command.
    void onPace(const network::SessionEvent& event) {
        const auto kPace = decodePace(event.payload);
        if (!kPace.has_value()) {
            ++statistics.datagramsRefused;
            return;
        }
        if (event.sequence <= session.paceSequence) {
            return;
        }
        session.paceSequence = event.sequence;
        // The pace after a jump measured the ticks before it took effect.
        if (std::exchange(session.jumped, false)) {
            return;
        }
        const auto kTarget = static_cast<std::int64_t>(kPace->targetLead);
        // While it stands still a newer pace may end that sooner, as when the
        // server makes up ticks it owed, never later: those on the way measured
        // what it holds back already.
        if (session.unheard) {
            const auto kStill = static_cast<std::uint64_t>(std::max<std::int64_t>(kPace->measuredLead - kTarget, 0));
            session.holdBack = std::min(session.holdBack, kStill);
            if (session.holdBack > 0) {
                return;
            }
            session.unheard = false;
            session.lastLead.reset();
            return;
        }
        const std::optional<std::int64_t> kBefore = std::exchange(session.lastLead, kPace->measuredLead);
        const auto kHeld = static_cast<std::int64_t>(std::exchange(session.heldSince, 0));
        if (kPace->measuredLead < kTarget) {
            session.holdBack = 0;
            // Late: at once on admission, with no signal before; else only
            // when the signal before was late too and this one no less, as
            // it is while the ticks owed are made up. The server leaves out
            // what it measured while a client was silent.
            if (!kBefore.has_value() || (*kBefore < kTarget && kPace->measuredLead <= *kBefore)) {
                const std::int64_t kTicks = session.accept->tickRateTicks;
                const std::int64_t kRoom = std::max<std::int64_t>(
                    kTicks / (kJumpsASecond * std::max<std::int64_t>(session.accept->tickRateSeconds, 1)),
                    static_cast<std::int64_t>(kInputLeadSlack));
                const std::int64_t kLate = kTarget - kPace->measuredLead;
                const std::int64_t kJump = kBefore.has_value() ? std::min(kLate, kRoom) : kLate;
                session.nextInputTick += static_cast<std::uint64_t>(kJump);
                session.jumped = true;
                // The next signal is weighed against the lead the jump
                // makes.
                session.lastLead = kPace->measuredLead + kJump;
            }
        } else if (kPace->measuredLead > kTarget + static_cast<std::int64_t>(kInputLeadSlack)) {
            // Set, not added: the paces in flight measure the same lead.
            session.holdBack = static_cast<std::uint64_t>(kPace->measuredLead - kTarget);
            // Only for a lead that two signals find and that shrinks by no
            // more than what was held back: a server that stood for a moment
            // makes its ticks up, and such a client is right by itself.
            const auto kGreatest = static_cast<std::int64_t>(kPace->greatestLead);
            session.unheard = kPace->measuredLead > kGreatest && kBefore.has_value() && *kBefore > kGreatest &&
                              kPace->measuredLead + kHeld >= *kBefore;
        } else {
            session.holdBack = 0;
        }
    }

    /// Notes a state datagram as received: the newest sequence, and a bit per
    /// earlier one within the acknowledgement's reach. What was received is
    /// said before a newer one puts it out of that reach, so a pump that takes
    /// more than an acknowledgement covers sends several.
    void receive(std::uint64_t sequence) {
        constexpr std::uint64_t kBits = 64;
        if (session.acknowledgementDue && sequence > session.oldestUnsaid + kBits) {
            sendAcknowledgement();
        }
        session.oldestUnsaid = session.acknowledgementDue ? std::min(session.oldestUnsaid, sequence) : sequence;
        if (sequence > session.received.latest) {
            const std::uint64_t kShift = sequence - session.received.latest;
            const std::uint64_t kKept = kShift >= kBits ? 0 : session.received.earlier << kShift;
            const std::uint64_t kOld =
                session.received.latest != 0 && kShift <= kBits ? std::uint64_t{1} << (kShift - 1) : 0;
            session.received.earlier = kKept | kOld;
            session.received.latest = sequence;
        } else if (sequence < session.received.latest && session.received.latest - sequence <= kBits) {
            session.received.earlier |= std::uint64_t{1} << (session.received.latest - sequence - 1);
        }
        session.acknowledgementDue = true;
    }

    void sendAcknowledgement() {
        session.acknowledgementDue = false;
        scratch.resize(32);
        network::Writer writer{scratch};
        if (encodeStateAck(writer, session.received).has_value() &&
            sessions
                ->sendDatagram(*connection,
                               network::DatagramRecord{.lane = network::DatagramLane::Input,
                                                       .laneEpoch = session.accept->inputEpoch,
                                                       .sequence = ++session.inputSequence,
                                                       .payloadType = kStateAckPayload,
                                                       .payload = writer.written()})
                .has_value()) {
            ++statistics.acknowledgementsSent;
        }
    }

    /// A game message sent unreliably: delivered once, and for an ordered
    /// kind only when newer than the newest of its kind delivered.
    void onGameMessage(const network::SessionEvent& event) {
        const auto kRecord = decodeGameRecord(event.payload);
        const std::vector<Delivery>& kDeliveries = settings.messageDeliveries;
        if (!kRecord.has_value() || settings.messages == nullptr || kRecord->kind >= kDeliveries.size() ||
            kDeliveries[kRecord->kind] == Delivery::Guaranteed || !session.messagesSeen.take(event.sequence)) {
            ++statistics.messagesDropped;
            return;
        }
        if (kDeliveries[kRecord->kind] == Delivery::UnreliableOrdered) {
            session.newestMessage.resize(kDeliveries.size());
            if (event.sequence <= session.newestMessage[kRecord->kind]) {
                ++statistics.messagesDropped;
                return;
            }
            session.newestMessage[kRecord->kind] = event.sequence;
        }
        ++statistics.messagesReceived;
        settings.messages->deliver(
            ReceivedMessage{.kind = kRecord->kind, .value = {kRecord->value.begin(), kRecord->value.end()}});
    }

    void onState(const network::SessionEvent& event) {
        if (event.laneEpoch == session.accept->replicationEpoch && event.payloadType == kPacePayload) {
            onPace(event);
            return;
        }
        if (event.laneEpoch == session.accept->replicationEpoch && event.payloadType == kGameMessagePayload) {
            onGameMessage(event);
            return;
        }
        if (event.laneEpoch != session.accept->replicationEpoch || event.payloadType != kStatePayload) {
            ++statistics.datagramsRefused;
            return;
        }
        // Decode it all first; apply only a datagram that decodes whole.
        network::Reader reader{event.payload};
        const auto kHeader = decodeStateHeader(reader);
        if (!kHeader.has_value()) {
            ++statistics.datagramsRefused;
            return;
        }
        staging.clear();
        staged.clear();
        std::uint64_t unmapped = 0;
        for (std::uint64_t index = 0; index < kHeader->recordCount; ++index) {
            const auto kHead = decodeStateRecordHead(reader, settings.table.components.size());
            if (!kHead.has_value()) {
                ++statistics.datagramsRefused;
                return;
            }
            const ComponentCodec& codec = settings.table.components[kHead->component];
            const std::size_t kOffset = staging.size();
            const bool kValued = kHead->says != Says::Gone;
            staging.resize(kOffset + (kValued ? codec.size : 0));
            // Only a pose hangs.
            if ((kHead->says == Says::Hangs && !hangers.poses(kHead->component)) ||
                (kValued && !codec.decode(reader, staging.data() + kOffset, &names).has_value())) {
                ++statistics.datagramsRefused;
                return;
            }
            const auto kMirror = session.mirrored.find(kHead->entity.value);
            if (kMirror == session.mirrored.end()) {
                ++unmapped;
                continue;
            }
            const auto kApplied = session.appliedAt.find({kHead->entity.value, kHead->component});
            if (kApplied != session.appliedAt.end() && kApplied->second > kHeader->serverTick) {
                ++statistics.recordsStale;
                continue;
            }
            staged.push_back(Staged{.net = kHead->entity.value,
                                    .entity = kMirror->second,
                                    // Checked against the table as it was read.
                                    .component = static_cast<std::size_t>(kHead->component),
                                    .offset = kOffset,
                                    .says = kHead->says,
                                    .waited = kHead->waited});
        }
        if (reader.remaining() != 0) {
            ++statistics.datagramsRefused;
            return;
        }
        ++statistics.stateDatagrams;
        statistics.recordsUnmapped += unmapped;
        receive(event.sequence);
        if (interpolation) {
            interpolation->heard(kHeader->serverTick);
        }
        if (tickBlend) {
            tickBlend->heard(kHeader->serverTick);
        }
        if (!session.joined && !staged.empty()) {
            session.joined = true;
            session.joinedLast = session.mirrored.rbegin()->first;
            session.unheardOf = static_cast<std::uint32_t>(session.mirrored.size());
        }
        for (const Staged& record : staged) {
            if (awaits(record.net)) {
                --session.unheardOf;
                ++session.arrived;
                session.joinedAt = std::max(session.joinedAt, kHeader->serverTick);
            }
            session.appliedAt[{record.net, record.component}] = kHeader->serverTick;
            ++statistics.recordsApplied;
            const std::optional<std::span<const std::byte>> kStaged = valueOf(record);
            if (hangers.attaches(record.component)) {
                const world::EntityHandle kCarrier =
                    kStaged.has_value() ? hangers.carrierOf(record.component, kStaged->data()) : world::EntityHandle{};
                hangers.attached(
                    record.net, record.component, kHeader->serverTick, kStaged, netOf(kCarrier), record.waited);
            } else if (hangers.poses(record.component)) {
                hangers.posed(record.net, record.component, kHeader->serverTick, record.says, kStaged, record.waited);
                continue;
            }
            take(record.net, record.entity, record.component, kHeader->serverTick, kStaged, record.waited);
        }
        shown.clear();
        hangers.settle(session.ownedNet, shown);
        for (const Hangers::Shown& each : shown) {
            if (const auto kMirror = session.mirrored.find(each.net); kMirror != session.mirrored.end()) {
                take(each.net, kMirror->second, each.component, each.tick, each.value, each.waited);
            }
            statistics.posesWorkedOut += each.workedOut ? 1 : 0;
        }
        session.serverTick = std::max(session.serverTick, kHeader->serverTick);
        session.stateSequence = std::max(session.stateSequence, event.sequence);
        session.stateHeard = true;
        session.consumedInputTick = std::max(session.consumedInputTick, kHeader->consumedInputTick);
        if (prediction) {
            reconcile(kHeader->consumedInputTick, kHeader->serverTick, kHeader->playerWhole);
        }
    }

    /// The ID this client mirrors an entity under, or nought.
    [[nodiscard]] std::uint32_t netOf(world::EntityHandle entity) const noexcept {
        return !entity.isNull() && entity.slot < session.netAt.size() && session.netAt[entity.slot].first == entity
                   ? session.netAt[entity.slot].second
                   : 0;
    }

    /// Takes what an entity's component is from `tick` on, none where it is gone,
    /// to be shown in its time; `waited` as its record says.
    void take(std::uint32_t net,
              world::EntityHandle entity,
              std::size_t component,
              std::uint64_t tick,
              std::optional<std::span<const std::byte>> value,
              std::uint64_t waited = 0) {
        if (interpolation && interpolation->interpolates(component) && net != session.ownedNet) {
            // Shown when the moment shown reaches it.
            interpolation->sample(net, component, tick, value, waited);
            return;
        }
        if (tickBlend && tickBlend->blends(component) &&
            !(net == session.ownedNet && predictedIndex[component].has_value())) {
            // Shown a tick late, once the pump ends.
            tickBlend->sample(net, component, tick, value, TickBlend::Kind::Heard);
            return;
        }
        const schema::ComponentRuntimeId kId = table[component];
        if (!value.has_value()) {
            takeOff(*world, entity, kId);
            return;
        }
        if (void* const kValue = world->writeErased(entity, kId); kValue != nullptr) {
            std::memcpy(kValue, value->data(), value->size());
        } else {
            scratch.assign(value->begin(), value->end());
            static_cast<void>(world->insertErased(entity, kId, scratch.data()));
        }
    }

    /// What a staged record says: the value in memory layout, or none where the
    /// component is gone.
    [[nodiscard]] std::optional<std::span<const std::byte>> valueOf(const Staged& record) const noexcept {
        return record.says == Says::Gone ? std::nullopt
                                         : std::optional{std::span<const std::byte>{staging}.subspan(
                                               record.offset, settings.table.components[record.component].size)};
    }

    /// Hands the server's values for the player's predicted components, as
    /// staged from this datagram, to the prediction, and shows its result.
    /// With `whole`, the server says the player's values not here are the
    /// ones this client holds, so a state without them still confirms,
    /// and a confirmation is of the whole state, the only kind a
    /// checksum is sent for.
    void reconcile(std::uint64_t consumed, std::uint64_t tick, bool whole) {
        std::vector<Told> values(prediction->count());
        bool any = false;
        for (const Staged& record : staged) {
            const auto& kIndex = predictedIndex[record.component];
            if (record.net == session.ownedNet && session.ownedNet != 0 && kIndex.has_value()) {
                values[*kIndex].emplace(valueOf(record));
                any = true;
            }
        }
        // A state from before the player's entity was let go may come after it.
        if (session.ownedNet != 0 && (any || whole)) {
            const std::uint32_t kInterval = settings.prediction->checksumInterval;
            const bool kConfirmed = prediction->authoritative(consumed, values, whole);
            if (kConfirmed && whole && kInterval != 0 && ++session.confirmations % kInterval == 0) {
                sendChecksum(tick);
            }
            present(true);
        }
    }

    /// The checksum record of the whole predicted scope at the
    /// confirmed server tick `tick`, each value in its codec's wire form.
    void sendChecksum(std::uint64_t tick) {
        const auto& kConfirmed = prediction->confirmed();
        std::vector<std::byte> wire;
        std::vector<std::size_t> ends;
        for (std::size_t index = 0; index < kConfirmed.size() && index < predictedTable.size(); ++index) {
            const ComponentCodec& codec = settings.table.components[predictedTable[index]];
            const std::size_t kAt = wire.size();
            wire.resize(kAt + codec.wireSize());
            network::Writer writer{std::span{wire}.subspan(kAt)};
            // One the player does not have hashes as nothing, as the server has it.
            if (!kConfirmed[index].has_value()) {
                wire.resize(kAt);
                ends.push_back(kAt);
                continue;
            }
            if (kConfirmed[index]->size() != codec.size ||
                !codec.encode(kConfirmed[index]->data(), writer).has_value()) {
                return;
            }
            ends.push_back(wire.size());
        }
        if (settings.prediction->divergenceDrill && !wire.empty()) {
            wire[0] ^= std::byte{1};
        }
        std::vector<std::span<const std::byte>> values;
        for (std::size_t index = 0; index < ends.size(); ++index) {
            const std::size_t kFrom = index == 0 ? 0 : ends[index - 1];
            values.push_back(std::span{wire}.subspan(kFrom, ends[index] - kFrom));
        }
        const std::uint64_t kChecksum = predictedChecksum(values);
        if (settings.prediction->captureChecksums) {
            ChecksumCapture& kept = captures.emplace_back(ChecksumCapture{.tick = tick, .checksum = kChecksum});
            for (const std::span<const std::byte> kValue : values) {
                kept.values.emplace_back(kValue.begin(), kValue.end());
            }
            if (captures.size() > kChecksumsCaptured) {
                captures.pop_front();
            }
        }
        scratch.resize(32);
        network::Writer writer{scratch};
        if (encodeChecksum(writer, ChecksumRecord{.tick = tick, .scope = scope, .checksum = kChecksum}).has_value() &&
            sessions
                ->sendDatagram(*connection,
                               network::DatagramRecord{.lane = network::DatagramLane::Input,
                                                       .laneEpoch = session.accept->inputEpoch,
                                                       .sequence = ++session.inputSequence,
                                                       .payloadType = kChecksumPayload,
                                                       .payload = writer.written()})
                .has_value()) {
            ++checksumsSent;
        }
    }

    /// Every other mirrored entity's neighborhood values as last heard, for
    /// the predictor: the newest state for an interpolated component, not
    /// the one shown.
    void placeNeighbors() {
        neighborValues.clear();
        for (const auto& [net, entity] : session.mirrored) {
            if (net == session.ownedNet) {
                continue;
            }
            for (const std::size_t kIndex : neighborhood) {
                const ComponentCodec& codec = settings.table.components[kIndex];
                std::optional<std::span<const std::byte>> value;
                if (interpolation && interpolation->interpolates(kIndex)) {
                    value = interpolation->newest(net, kIndex);
                } else if (const Told kLate =
                               tickBlend && tickBlend->blends(kIndex) ? tickBlend->newest(net, kIndex) : std::nullopt;
                           kLate.has_value()) {
                    value = *kLate;
                } else if (world->hasErased(entity, table[kIndex])) {
                    value =
                        std::span{static_cast<const std::byte*>(world->getErased(entity, table[kIndex])), codec.size};
                }
                if (value.has_value()) {
                    neighborValues.push_back(
                        NeighborValue{.entity = net, .component = codec.component, .value = *value});
                }
            }
        }
        static_cast<void>(settings.prediction->predictor->place(neighborValues));
    }

    /// The player shows what is predicted for it, not the older server state.
    /// A blended component's newest prediction goes to tick blending; after
    /// a `correction`, one it changed is shown at once.
    void present(bool correction = false) {
        if (session.owned.isNull()) {
            return;
        }
        // The newest input tick predicted, which a correction leaves as it is.
        const std::uint64_t kTick = session.nextInputTick == 0 ? 0 : session.nextInputTick - 1;
        for (std::size_t index = 0; index < predictedIndex.size(); ++index) {
            if (!predictedIndex[index].has_value()) {
                continue;
            }
            const Told kTold = prediction->current(*predictedIndex[index]);
            if (!kTold.has_value()) {
                continue;
            }
            const std::optional<std::span<const std::byte>> kValue = *kTold;
            if (kValue.has_value() && kValue->size() != settings.table.components[index].size) {
                continue;
            }
            if (tickBlend && tickBlend->blends(index)) {
                const Told kHeld = tickBlend->newest(session.ownedNet, index);
                const bool kSame = kHeld.has_value() && kHeld->has_value() == kValue.has_value() &&
                                   (!kValue.has_value() || std::ranges::equal(**kHeld, *kValue));
                if (!correction || !kSame) {
                    tickBlend->sample(session.ownedNet,
                                      index,
                                      kTick,
                                      kValue,
                                      correction ? TickBlend::Kind::Corrected : TickBlend::Kind::Predicted);
                }
                continue;
            }
            if (!kValue.has_value()) {
                takeOff(*world, session.owned, table[index]);
                continue;
            }
            void* const kInto = world->writeErased(session.owned, table[index]);
            if (kInto != nullptr) {
                std::memcpy(kInto, kValue->data(), kValue->size());
            } else {
                std::vector<std::byte> copy(kValue->begin(), kValue->end());
                static_cast<void>(world->insertErased(session.owned, table[index], copy.data()));
            }
        }
    }
};

ReplicationClient::ReplicationClient(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

ReplicationClient::~ReplicationClient() = default;

result::Result<std::unique_ptr<ReplicationClient>>
ReplicationClient::create(network::Sessions& sessions, world::World& world, ClientReplicationSettings settings) {
    auto state = std::make_unique<State>();
    for (const ComponentCodec& codec : settings.table.components) {
        RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kId, world.registry().find(codec.component));
        const schema::ComponentDescriptor& descriptor = world.registry().descriptor(kId);
        if (!codec.valid() || !descriptor.plainData || descriptor.size != codec.size) {
            return refuse(result::ErrorClass::InvalidArgument,
                          ReplicationError::FieldUnsupported,
                          "a replicated component is not plain data of its codec's size");
        }
        state->table.push_back(kId);
    }
    RAWFRAME_TRY(state->hangers.prepare(settings.fastenings, settings.table.components));
    if (settings.input && !settings.input->valid()) {
        return refuse(
            result::ErrorClass::InvalidArgument, ReplicationError::FieldUnsupported, "an invalid input codec");
    }
    if (settings.maximumMapped == 0 || settings.maximumMapped > kMostMapped) {
        return refuse(result::ErrorClass::InvalidArgument,
                      ReplicationError::Malformed,
                      "a client mirrors at least one entity and at most 65,536");
    }
    state->predictedIndex.resize(settings.table.components.size());
    if (settings.prediction) {
        const PredictionSettings& kPrediction = *settings.prediction;
        if (kPrediction.predictor == nullptr || !settings.input || kPrediction.predicted.empty() ||
            kPrediction.window == 0) {
            return refuse(result::ErrorClass::InvalidArgument,
                          ReplicationError::FieldUnsupported,
                          "prediction needs a predictor, input, predicted components, and a window");
        }
        for (std::size_t index = 0; index < kPrediction.predicted.size(); ++index) {
            const auto kIn = std::find_if(
                settings.table.components.begin(), settings.table.components.end(), [&](const ComponentCodec& codec) {
                    return codec.component == kPrediction.predicted[index];
                });
            if (kIn == settings.table.components.end()) {
                return refuse(result::ErrorClass::InvalidArgument,
                              ReplicationError::FieldUnsupported,
                              "a predicted component does not replicate");
            }
            state->predictedIndex[static_cast<std::size_t>(kIn - settings.table.components.begin())] = index;
            state->predictedTable.push_back(static_cast<std::size_t>(kIn - settings.table.components.begin()));
        }
        state->scope = scopeFingerprint(settings.prediction->predicted);
        const auto kInput = std::ranges::find(kPrediction.predicted, settings.input->component);
        const auto kAt = static_cast<std::size_t>(kInput - kPrediction.predicted.begin());
        state->prediction.emplace(kPrediction,
                                  settings.input->size,
                                  kInput != kPrediction.predicted.end() ? std::optional{kAt} : std::nullopt);
    }
    if (settings.interpolation) {
        const InterpolationSettings& kInterpolation = *settings.interpolation;
        std::vector<bool> interpolated(settings.table.components.size());
        for (const schema::ComponentTypeId kComponent : kInterpolation.interpolated) {
            const auto kIn = std::ranges::find(settings.table.components, kComponent, &ComponentCodec::component);
            if (kIn == settings.table.components.end()) {
                return refuse(result::ErrorClass::InvalidArgument,
                              ReplicationError::FieldUnsupported,
                              "an interpolated component does not replicate");
            }
            interpolated[static_cast<std::size_t>(kIn - settings.table.components.begin())] = true;
        }
        if (kInterpolation.clock == nullptr || kInterpolation.maximumSpan == 0 || kInterpolation.samples < 2) {
            return refuse(result::ErrorClass::InvalidArgument,
                          ReplicationError::FieldUnsupported,
                          "interpolation needs a clock, a span, and room for two states");
        }
        state->interpolation.emplace(kInterpolation, settings.table.components, std::move(interpolated));
    }
    if (settings.tickBlend) {
        const TickBlendSettings& kBlend = *settings.tickBlend;
        std::vector<bool> blended(settings.table.components.size());
        for (const schema::ComponentTypeId kComponent : kBlend.blended) {
            const auto kIn = std::ranges::find(settings.table.components, kComponent, &ComponentCodec::component);
            if (kIn == settings.table.components.end()) {
                return refuse(result::ErrorClass::InvalidArgument,
                              ReplicationError::FieldUnsupported,
                              "a blended component does not replicate");
            }
            blended[static_cast<std::size_t>(kIn - settings.table.components.begin())] = true;
        }
        if (kBlend.clock == nullptr || kBlend.maximumSpan == 0) {
            return refuse(result::ErrorClass::InvalidArgument,
                          ReplicationError::FieldUnsupported,
                          "tick blending needs a clock and a span");
        }
        state->tickBlend.emplace(kBlend, settings.table.components, std::move(blended));
    }
    if (settings.prediction) {
        for (const schema::ComponentTypeId kComponent : settings.prediction->neighborhood) {
            const auto kIn = std::ranges::find(settings.table.components, kComponent, &ComponentCodec::component);
            if (kIn == settings.table.components.end()) {
                return refuse(result::ErrorClass::InvalidArgument,
                              ReplicationError::FieldUnsupported,
                              "a neighborhood component does not replicate");
            }
            state->neighborhood.push_back(static_cast<std::size_t>(kIn - settings.table.components.begin()));
        }
    }
    for (std::size_t index = 0; index < settings.table.components.size(); ++index) {
        if ((state->interpolation && state->interpolation->interpolates(index)) ||
            (state->tickBlend && state->tickBlend->blends(index))) {
            const world::ColumnTerm kTerm{.component = state->table[index]};
            RAWFRAME_TRY_ASSIGN(world::ColumnQuery query,
                                world::ColumnQuery::resolve(std::span{&kTerm, 1}, world.registry()));
            state->shownRows.emplace_back(index, ChangedRows{std::move(query)});
        }
    }
    state->sessions = &sessions;
    state->world = &world;
    state->settings = std::move(settings);
    if (state->prediction && !state->neighborhood.empty()) {
        state->prediction->neighbors([raw = state.get()] {
            raw->placeNeighbors();
        });
    }
    return std::make_unique<ReplicationClient>(std::move(state));
}

result::Status ReplicationClient::connect(const network::Endpoint& endpoint, const network::Hello& hello) {
    RAWFRAME_TRY_ASSIGN(const network::ConnectionId kConnection, state_->sessions->connect(endpoint, hello));
    state_->connection = kConnection;
    // Asked again, what the server said before is no longer the answer, nor
    // an attempt that ended unanswered.
    state_->rejection.reset();
    state_->rejectionSaid.clear();
    state_->termination.reset();
    state_->serverStopping = false;
    state_->ended = false;
    return {};
}

void ReplicationClient::pump() {
    State& state = *state_;
    state.instead.putBack(*state.world);
    state.events.clear();
    state.sessions->pump(state.events);
    for (const network::SessionEvent& event : state.events) {
        if (!state.connection || !(event.connection == *state.connection)) {
            continue;
        }
        switch (event.kind) {
        case network::SessionEventKind::Admitted:
            state.forget();
            state.session.accept = event.accept;
            state.session.consumedInputTick = event.accept.tickOrigin;
            state.session.nextInputTick = event.accept.tickOrigin + 1;
            if (state.interpolation) {
                state.interpolation->admitted(event.accept.tickRateTicks, event.accept.tickRateSeconds);
            }
            if (state.tickBlend) {
                state.tickBlend->admitted(event.accept.tickRateTicks, event.accept.tickRateSeconds);
            }
            if (state.prediction) {
                if (const auto kRate = world::TickRate::of(static_cast<std::uint32_t>(event.accept.tickRateTicks),
                                                           static_cast<std::uint32_t>(event.accept.tickRateSeconds))) {
                    state.settings.prediction->predictor->rate(*kRate);
                }
                state.prediction->ticksPerSecond((event.accept.tickRateTicks + event.accept.tickRateSeconds - 1) /
                                                 std::max<std::uint64_t>(event.accept.tickRateSeconds, 1));
            }
            break;
        case network::SessionEventKind::Frame:
            if (state.session.accept) {
                state.onFrame(event);
            }
            break;
        case network::SessionEventKind::Datagram:
            if (state.session.accept) {
                state.onState(event);
            }
            break;
        case network::SessionEventKind::Event:
            // The engine's lane says the session is over: this side closes
            // and forgets the connection, as when it ends.
            if (state.session.accept && event.eventLane == network::kEngineLane &&
                event.payloadType == network::kSessionTerminated) {
                if (auto termination = network::decodeTermination(event.payload)) {
                    state.termination = std::move(*termination);
                }
                state.sessions->close(event.connection);
                state.end();
                break;
            }
            // The game's lane is the one a client declares, and only when
            // it has somewhere to put what arrives.
            if (state.session.accept && event.eventLane == kGameMessageLane && state.settings.messages != nullptr &&
                event.payloadType <= std::numeric_limits<std::uint32_t>::max()) {
                ++state.statistics.messagesReceived;
                state.settings.messages->deliver(
                    ReceivedMessage{.kind = static_cast<std::uint32_t>(event.payloadType), .value = event.payload});
            }
            break;
        case network::SessionEventKind::Rejected:
            state.rejection = event.reject.reason;
            state.rejectionSaid = event.reject.message;
            break;
        case network::SessionEventKind::Ended:
            state.end();
            break;
        }
    }
    // One acknowledgement for what the pump received since the last: all of it,
    // unless it was more than one covers.
    if (state.session.accept && state.session.acknowledgementDue) {
        state.sendAcknowledgement();
    }
    // The pump's acknowledgements and mapping answers, together.
    state.sessions->flush();
    if (state.session.accept) {
        state.show();
    }
    if (state.session.accept && state.session.stateHeard) {
        // Interpolation's moment goes on while no state arrives, and what
        // it shows stands at the newest: so does the moment told.
        const auto kNewest = static_cast<double>(state.session.serverTick);
        const double kShown = std::clamp(perceivedTick().value_or(kNewest), 0.0, kNewest);
        state.session.shownMoment = kShown;
        state.session.shownTick = std::max(state.session.shownTick, static_cast<std::uint64_t>(kShown));
    }
}

bool ReplicationClient::admitted() const noexcept {
    return state_->session.accept.has_value();
}

std::optional<network::RejectReason> ReplicationClient::rejection() const noexcept {
    return state_->rejection;
}

std::string_view ReplicationClient::rejectionSaid() const noexcept {
    return state_->rejectionSaid;
}

bool ReplicationClient::serverStopping() const noexcept {
    return state_->serverStopping;
}

const std::optional<network::Termination>& ReplicationClient::termination() const noexcept {
    return state_->termination;
}

const std::optional<network::Accept>& ReplicationClient::accept() const noexcept {
    return state_->session.accept;
}

bool ReplicationClient::ended() const noexcept {
    return state_->ended;
}

world::EntityHandle ReplicationClient::owned() const noexcept {
    return state_->session.owned;
}

std::uint64_t ReplicationClient::serverTick() const noexcept {
    return state_->session.serverTick;
}

Joining ReplicationClient::joining() const noexcept {
    const State::Session& session = state_->session;
    if (!session.joined) {
        return {.awaited = 1};
    }
    // What is shown between states is shown a little after it came.
    const bool kShown =
        session.shownMoment.has_value() && !(*session.shownMoment < static_cast<double>(session.joinedAt));
    return {.awaited = std::max(session.unheardOf, kShown ? 0U : 1U), .arrived = session.arrived};
}

std::uint64_t ReplicationClient::shownTick() const noexcept {
    return state_->session.shownTick;
}

std::optional<double> ReplicationClient::shownMoment() const noexcept {
    return state_->session.shownMoment;
}

result::Status ReplicationClient::sendCommand(const PostedCommand& command) {
    State& state = *state_;
    if (!state.session.accept || !state.connection) {
        return refuse(result::ErrorClass::FailedPrecondition,
                      ReplicationError::InputRefused,
                      "a command needs an admitted session");
    }
    if (command.kind < state.settings.commandDeliveries.size() &&
        state.settings.commandDeliveries[command.kind] != Delivery::Guaranteed) {
        // In a datagram of its own on the input lane, under its sequence.
        std::array<std::byte, kMaximumUnreliableValue + 8> datagram{};
        network::Writer writer{datagram};
        RAWFRAME_TRY(encodeGameRecord(writer, GameRecord{.kind = command.kind, .value = command.value}));
        RAWFRAME_TRY(state.sessions->sendDatagram(*state.connection,
                                                  network::DatagramRecord{.lane = network::DatagramLane::Input,
                                                                          .laneEpoch = state.session.accept->inputEpoch,
                                                                          .sequence = ++state.session.inputSequence,
                                                                          .payloadType = kGameCommandPayload,
                                                                          .payload = writer.written()}));
    } else {
        RAWFRAME_TRY(state.sessions->sendEvent(*state.connection, kGameCommandLane, command.kind, command.value));
    }
    ++state.statistics.commandsSent;
    return {};
}

result::Status ReplicationClient::submitInput(std::span<const std::byte> value) {
    RAWFRAME_TRY(sampleInput(value));
    return sendInputWindow();
}

std::uint64_t ReplicationClient::consumedInputTick() const noexcept {
    return state_->session.consumedInputTick;
}

bool ReplicationClient::paced() const noexcept {
    return state_->session.paceSequence != 0;
}

std::uint64_t ReplicationClient::nextInputTick() const noexcept {
    return state_->session.nextInputTick;
}

void ReplicationClient::skipInputTo(std::uint64_t tick) noexcept {
    state_->session.nextInputTick = std::max(state_->session.nextInputTick, tick);
}

ShownInstead& ReplicationClient::instead() noexcept {
    return state_->instead;
}

result::Status ReplicationClient::sampleInput(std::span<const std::byte> value) {
    State& state = *state_;
    state.instead.putBack(*state.world);
    if (!state.session.accept || !state.settings.input || value.size() != state.settings.input->size) {
        return refuse(result::ErrorClass::FailedPrecondition,
                      ReplicationError::InputRefused,
                      "input needs an admitted session and a value of the input component's size");
    }
    // Commands the server consumed are done.
    state.session.unconsumed.erase(state.session.unconsumed.begin(),
                                   state.session.unconsumed.upper_bound(state.session.consumedInputTick));
    // Far early: this sample is left unlabelled and unpredicted, so the
    // input's lead shrinks by a tick; the window goes out as ever.
    if (state.session.holdBack > 0 && (state.session.unheard || state.session.sinceHeld + 1 >= kDilationSamples)) {
        --state.session.holdBack;
        ++state.session.heldSince;
        if (state.session.unheard && state.session.holdBack == 0) {
            // The next pace measured mostly before this.
            state.session.unheard = false;
            state.session.jumped = true;
            state.session.lastLead.reset();
        }
        state.session.sinceHeld = 0;
        ++state.statistics.samplesHeldBack;
        return {};
    }
    ++state.session.sinceHeld;
    std::vector<std::byte> wire(state.settings.input->wireSize() +
                                (state.settings.perception ? kMaximumPerceptionBytes : 0));
    network::Writer commandWriter{wire};
    RAWFRAME_TRY(state.settings.input->encode(value.data(), commandWriter, &state.names));
    if (state.settings.perception) {
        // What is shown now: between two states, or the newest, which goes on
        // being shown while the one after it is late.
        PerceptionContext seen{.baseTick = state.session.serverTick, .fraction = 0};
        if (const auto kShown = state.interpolation ? state.interpolation->perceivedTick() : std::nullopt;
            kShown.has_value() && *kShown > 0) {
            const double kAt = std::min(*kShown, static_cast<double>(state.session.serverTick));
            seen.baseTick = static_cast<std::uint64_t>(kAt);
            seen.fraction = static_cast<std::uint16_t>((kAt - static_cast<double>(seen.baseTick)) * 65536.0);
        }
        RAWFRAME_TRY(encodePerception(commandWriter, seen));
    }
    wire.resize(commandWriter.written().size());
    const std::uint64_t kTick = state.session.nextInputTick++;
    state.session.unconsumed[kTick] = std::move(wire);
    if (state.prediction) {
        state.prediction->command(kTick, value);
        state.present();
    }
    while (state.session.unconsumed.size() > kMaximumInputWindow) {
        state.session.unconsumed.erase(state.session.unconsumed.begin());
    }
    return {};
}

result::Status ReplicationClient::sendInputWindow() {
    State& state = *state_;
    if (!state.session.accept || !state.connection || state.session.unconsumed.empty()) {
        return {};
    }
    InputWindow window{.newestInputTick = state.session.unconsumed.rbegin()->first,
                       .ackedStateSequence = state.session.stateSequence,
                       .ackedServerTick = state.session.serverTick,
                       .commands = {}};
    for (const auto& [tick, command] : state.session.unconsumed) {
        window.commands.emplace_back(command);
    }
    state.scratch.resize(2048);
    network::Writer writer{state.scratch};
    RAWFRAME_TRY(encodeInputWindow(writer, window));
    RAWFRAME_TRY(state.sessions->sendDatagram(*state.connection,
                                              network::DatagramRecord{.lane = network::DatagramLane::Input,
                                                                      .laneEpoch = state.session.accept->inputEpoch,
                                                                      .sequence = ++state.session.inputSequence,
                                                                      .payloadType = kInputWindowPayload,
                                                                      .payload = writer.written()}));
    ++state.statistics.inputWindowsSent;
    return {};
}

ClientReplicationStatistics ReplicationClient::statistics() const noexcept {
    return state_->statistics;
}

PredictionStatistics ReplicationClient::predictionStatistics() const noexcept {
    if (!state_->prediction) {
        return {};
    }
    PredictionStatistics statistics = state_->prediction->statistics();
    statistics.checksumsSent = state_->checksumsSent;
    return statistics;
}

std::vector<ChecksumCapture> ReplicationClient::checksumCaptures() const {
    return {state_->captures.begin(), state_->captures.end()};
}

std::optional<double> ReplicationClient::perceivedTick() const noexcept {
    return state_->interpolation ? state_->interpolation->perceivedTick() : std::nullopt;
}

InterpolationStatistics ReplicationClient::interpolationStatistics() const noexcept {
    InterpolationStatistics statistics =
        state_->interpolation ? state_->interpolation->statistics() : InterpolationStatistics{};
    if (state_->tickBlend) {
        state_->tickBlend->count(statistics);
    }
    return statistics;
}

} // namespace rawframe::world_replication
