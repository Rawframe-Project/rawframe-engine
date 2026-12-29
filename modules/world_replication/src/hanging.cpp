// What hangs on another entity, on both sides (fastening.h): the server finds
// which poses a client works out, and the client works them out.

#include "hanging.h"

#include "rawframe/network/wire.h"
#include "rawframe/world_replication/errors.h"
#include "server_state.h"

#include <algorithm>
#include <utility>

namespace rawframe::world_replication {

namespace {

/// The value of a held entity's component, or null where it has none.
[[nodiscard]] const KeptValues::Value*
valueIn(const KeptValues& kept, world::EntityHandle entity, std::size_t component) noexcept {
    if (!kept.holds(entity)) {
        return nullptr;
    }
    const auto [kFrom, kTo] = kept.valuesOf(entity);
    for (std::size_t at = kFrom; at != kTo; ++at) {
        if (kept[at].component == component) {
            return kept[at].gone ? nullptr : &kept[at];
        }
    }
    return nullptr;
}

} // namespace

bool ReplicationServer::State::fits(world::EntityHandle entity, std::size_t kind) {
    fit.resize(std::max(fit.size(), kept.slots() * fastened.size()));
    Fit& known = fit[(std::size_t{entity.slot} * fastened.size()) + kind];
    if (known.publish == publishes) {
        return known.fits;
    }
    known = {.publish = publishes, .fits = false};
    const Fastened& kKind = fastened[kind];
    const ComponentCodec& pose = settings.table.components[kKind.pose];
    // What is its own carrier in the end hangs on nothing.
    world::EntityHandle at = entity;
    for (std::size_t link = 0;; ++link) {
        const KeptValues::Value* const kAttachment = valueIn(kept, at, kKind.attachment);
        const world::EntityHandle kCarrier =
            kAttachment == nullptr ? world::EntityHandle{} : kKind.rule.carrierOf(kAttachment->source);
        if (kCarrier.isNull() || kCarrier == at) {
            break;
        }
        if (link == kMostLinks) {
            return false;
        }
        at = kCarrier;
    }
    const KeptValues::Value* const kAttachment = valueIn(kept, entity, kKind.attachment);
    const KeptValues::Value* const kOwn = valueIn(kept, entity, kKind.pose);
    const KeptValues::Value* const kCarrier =
        kAttachment == nullptr ? nullptr : valueIn(kept, kKind.rule.carrierOf(kAttachment->source), kKind.pose);
    if (kOwn == nullptr || kCarrier == nullptr) {
        return false;
    }
    std::vector<std::byte> values(2 * pose.size);
    std::vector<std::byte> wire(pose.wireSize());
    std::byte* const kPlaced = values.data() + pose.size;
    network::Reader reader{kept.bytesOf(*kCarrier)};
    network::Writer writer{wire};
    if (!pose.decode(reader, values.data()).has_value()) {
        return false;
    }
    kKind.rule.place(values.data(), kAttachment->source, kPlaced);
    known.fits = pose.encode(kPlaced, writer).has_value() && std::ranges::equal(wire, kept.bytesOf(*kOwn));
    return known.fits;
}

std::optional<ReplicationServer::State::Hanging>
ReplicationServer::State::hangs(const Peer& peer, world::EntityHandle entity, const Mapping& held) {
    for (std::size_t kind = 0; kind < fastened.size(); ++kind) {
        const Fastened& kKind = fastened[kind];
        const KeptValues::Value* const kAttachment = valueIn(kept, entity, kKind.attachment);
        const world::EntityHandle kCarrier =
            kAttachment == nullptr ? world::EntityHandle{} : kKind.rule.carrierOf(kAttachment->source);
        if (kCarrier.isNull() || kCarrier == entity) {
            continue;
        }
        const Mapping* const kTheirs = peer.mapped.find(kCarrier);
        const bool kKnown =
            kTheirs != nullptr && kTheirs->acknowledged && !kTheirs->retiringSince.has_value() && kept.holds(kCarrier);
        if (!kKnown || kKind.pose >= kTheirs->replicas.size() ||
            !kTheirs->replicas[kKind.pose].acknowledgedAt.has_value() || !fits(entity, kind)) {
            continue;
        }
        const Replica& kAttached = held.replicas[kKind.attachment];
        const Replica& kPose = held.replicas[kKind.pose];
        return Hanging{.pose = kKind.pose,
                       .left = held.carrier == kCarrier && kAttached.acknowledgedAt.has_value() &&
                               *kAttached.acknowledgedAt >= held.carrierSince && kPose.says == Says::Hangs &&
                               kPose.acknowledgedAt.has_value() && *kPose.acknowledgedAt >= kPose.hangsSince};
    }
    return std::nullopt;
}

void ReplicationServer::State::noteCarrier(const Peer& peer,
                                           Mapping& mapping,
                                           const KeptValues::Value& value,
                                           world::TickIndex tick) const {
    const auto kKind = std::ranges::find(fastened, value.component, &Fastened::attachment);
    if (kKind == fastened.end()) {
        return;
    }
    world::EntityHandle carrier = value.gone ? world::EntityHandle{} : kKind->rule.carrierOf(value.source);
    // Until the client knows the carrier, an attachment names none to it.
    const Mapping* const kTheirs = carrier.isNull() ? nullptr : peer.mapped.find(carrier);
    carrier = kTheirs != nullptr && kTheirs->acknowledged ? carrier : world::EntityHandle{};
    if (mapping.carrier != carrier) {
        mapping.carrier = carrier;
        mapping.carrierSince = tick.value;
    }
}

std::uint64_t ReplicationServer::State::waitsHungSince(const Peer& peer,
                                                       const Mapping& held,
                                                       std::size_t pose,
                                                       std::uint64_t since) const {
    // The first up the chain whose pose is sent: the client has all below by it.
    const Mapping* root = &held;
    for (std::size_t link = 0; link < kMostLinks && root->replicas[pose].says == Says::Hangs; ++link) {
        const Mapping* const kNext = root->carrier.isNull() ? nullptr : peer.mapped.find(root->carrier);
        if (kNext == nullptr || pose >= kNext->replicas.size()) {
            break;
        }
        root = kNext;
    }
    const Replica& kRoot = root->replicas[pose];
    const std::uint64_t kWaits = std::min(since, kRoot.waitsSince.value_or(since));
    return std::max(kWaits, std::max(held.replicas[pose].sentAt, kRoot.sentAt) + settings.statePeriod);
}

void ReplicationServer::State::noteLate(Peer& peer, world::TickIndex tick) {
    // As `Interpolation::sample` does.
    const auto kNote = [&](Mapping& mapping, bool place, std::uint64_t waited, std::uint64_t before) {
        if (tick.value > mapping.shownLater) {
            mapping.shownEarlier = std::exchange(mapping.shownLater, tick.value);
        }
        // A second one of a tick takes the place of the first and nothing more.
        if (waited > 0 && tick.value > before) {
            mapping.late.tell(tick.value, waited, mapping.shownEarlier, settings.perceptionBehind);
            if (place) {
                mapping.late.tellPlace(tick.value, waited, before);
            }
            lateInDatagram.push_back(mapping.id.value);
        }
    };
    for (const Between& each : betweenInDatagram) {
        kNote(*each.mapping, each.place, each.waited, each.before);
    }
    betweenInDatagram.clear();
    const Mapping* const kPlayer = peer.mapped.find(peer.player);
    hungShown.clear();
    peer.hangers.settle(kPlayer != nullptr ? kPlayer->id.value : 0, hungShown);
    for (const Hangers::Shown& each : hungShown) {
        const auto kEntity = each.tick == tick.value ? peer.byNetEntity.find(each.net) : peer.byNetEntity.end();
        if (Mapping* const kMapping = kEntity != peer.byNetEntity.end() ? peer.mapped.find(kEntity->second) : nullptr;
            kMapping != nullptr) {
            kNote(*kMapping, true, each.waited, each.before);
        }
    }
}

result::Status Hangers::prepare(std::span<const Fastening> rules, std::span<const ComponentCodec> table, bool bare) {
    bare_ = bare;
    roles_.assign(table.size(), {});
    for (const Fastening& rule : rules) {
        const auto kAttachment = std::ranges::find(table, rule.attachment, &ComponentCodec::component);
        const auto kPose = std::ranges::find(table, rule.pose, &ComponentCodec::component);
        if (kAttachment == table.end() || kPose == table.end()) {
            return result::fail(result::ErrorClass::InvalidArgument,
                                kReplicationDomain,
                                code(ReplicationError::FieldUnsupported),
                                "an attachment and its pose both replicate");
        }
        const auto kKind = static_cast<std::uint32_t>(kinds_.size());
        roles_[static_cast<std::size_t>(kAttachment - table.begin())].attachmentOf = kKind;
        roles_[static_cast<std::size_t>(kPose - table.begin())].poseOf = kKind;
        kinds_.push_back(
            {.rule = rule, .pose = static_cast<std::size_t>(kPose - table.begin()), .poseSize = kPose->size});
    }
    return {};
}

void Hangers::attached(std::uint32_t net,
                       std::size_t component,
                       std::uint64_t tick,
                       std::optional<std::span<const std::byte>> value,
                       std::uint32_t carrier,
                       std::uint64_t waited) {
    const std::uint32_t kKind = roles_[component].attachmentOf;
    Known& known = due({kKind, net});
    if (known.carrier != carrier) {
        byCarrier_.erase({kKind, known.carrier, net});
        known.carrier = carrier;
        if (carrier != 0) {
            byCarrier_.insert({kKind, carrier, net});
        }
    }
    known.attachedAt = tick;
    known.attachedWaited = waited;
    known.attachment.clear();
    known.hangs = value.has_value();
    if (value.has_value()) {
        known.attachment.assign(value->begin(), value->end());
    }
}

void Hangers::posed(std::uint32_t net,
                    std::size_t component,
                    std::uint64_t tick,
                    Says says,
                    std::optional<std::span<const std::byte>> value,
                    std::uint64_t waited) {
    Known& known = due({roles_[component].poseOf, net});
    known.spoken = turn_;
    known.says = says;
    known.toldAt = tick;
    known.toldWaited = waited;
    known.told.clear();
    if (value.has_value()) {
        known.told.assign(value->begin(), value->end());
    }
}

Hangers::Known& Hangers::due(Key key) {
    Known& known = known_[key];
    if (std::exchange(known.due, turn_) != turn_) {
        due_.push_back(key);
    }
    return known;
}

void Hangers::retire(std::uint32_t first, std::uint64_t end) {
    for (std::uint32_t kind = 0; kind < kinds_.size(); ++kind) {
        const auto kFrom = known_.lower_bound({kind, first});
        const auto kTo = end > std::numeric_limits<std::uint32_t>::max()
                             ? known_.lower_bound({kind + 1, 0})
                             : known_.lower_bound({kind, static_cast<std::uint32_t>(end)});
        for (auto at = kFrom; at != kTo; ++at) {
            byCarrier_.erase({kind, at->second.carrier, at->first.second});
        }
        known_.erase(kFrom, kTo);
    }
}

void Hangers::reset() noexcept {
    known_.clear();
    byCarrier_.clear();
    due_.clear();
}

void Hangers::settle(std::uint32_t except, std::vector<Shown>& into) {
    // What hangs on one that is due is due too, each once.
    for (std::size_t each = 0; each < due_.size(); ++each) {
        const auto [kKind, kCarrier] = due_[each];
        for (auto at = byCarrier_.lower_bound({kKind, kCarrier, 0});
             at != byCarrier_.end() && std::get<0>(*at) == kKind && std::get<1>(*at) == kCarrier;
             ++at) {
            static_cast<void>(due({kKind, std::get<2>(*at)}));
        }
    }
    for (const Key& kKey : due_) {
        // Its carriers first, as far up as they are due. In a ring the walk ends
        // where it began, or after `kMostLinks`.
        chain_.clear();
        for (Key key = kKey; chain_.size() <= kMostLinks;) {
            const auto kFound = known_.find(key);
            if (kFound == known_.end() || kFound->second.due != turn_ || kFound->second.settled == turn_) {
                break;
            }
            kFound->second.settled = turn_;
            chain_.push_back(kFound);
            key.second = kFound->second.carrier;
        }
        for (; !chain_.empty(); chain_.pop_back()) {
            auto& [key, known] = *chain_.back();
            const Kind& kKind = kinds_[key.first];
            const auto kCarrier = known_.find({key.first, known.carrier});
            const bool kPlaceable = known.says == Says::Hangs && key.second != except && known.hangs &&
                                    kCarrier != known_.end() && kCarrier->second.there;
            bool there = false;
            const std::uint64_t kPlacedAt = kPlaceable ? std::max(known.attachedAt, kCarrier->second.at) : 0;
            if (kPlacedAt > known.toldAt) {
                placed_.assign(bare_ ? 0 : kKind.poseSize, std::byte{});
                if (!bare_) {
                    kKind.rule.place(kCarrier->second.pose.data(), known.attachment.data(), placed_.data());
                }
                there = true;
                known.at = kPlacedAt;
                known.waited = std::max(kCarrier->second.at == kPlacedAt ? kCarrier->second.waited : 0,
                                        known.attachedAt == kPlacedAt ? known.attachedWaited : 0);
            } else if (kPlaceable || known.spoken == turn_) {
                placed_ = known.told;
                there = known.says != Says::Gone;
                known.at = known.toldAt;
                known.waited = known.toldWaited;
            } else {
                // Its carrier is gone: it stays where it was until the server
                // says more.
                continue;
            }
            // Without poses, one placed anew is taken to be elsewhere than before.
            if (known.spoken != turn_ && placed_ == known.pose && (!bare_ || known.at <= known.shownFor)) {
                continue;
            }
            known.pose = placed_;
            known.there = there;
            const std::uint64_t kBefore = std::exchange(known.shownFor, std::max(known.shownFor, known.at));
            into.push_back({.net = key.second,
                            .component = kKind.pose,
                            .tick = known.shownFor,
                            .before = kBefore,
                            .value = there ? std::optional{std::span<const std::byte>{known.pose}} : std::nullopt,
                            .waited = known.shownFor == known.at ? known.waited : 0,
                            .workedOut = kPlacedAt > known.toldAt});
        }
    }
    due_.clear();
    ++turn_;
}

} // namespace rawframe::world_replication
