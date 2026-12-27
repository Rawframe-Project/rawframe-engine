// Publishing: committed state out to every connection once a state period,
// within its interest and its byte budget, the connection's own player first,
// with the server's checksum of its predicted
// scope kept every tick.
// Each connection looks only at the interest cells around its player and at
// what it already holds, so its work follows its interest, not the World,
// and at what changed since it was last published to and what it
// was not yet known to hold, not at every value it holds. A
// component the game keeps to its holder goes to that player's connection
// alone.

#include "rawframe/world_replication/checksum.h"
#include "server_state.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <span>

namespace rawframe::world_replication {

namespace {

/// Cells are a hundredth wider than the entering radius and the reach
/// they hold: a viewer and an entity within reach of each other then land
/// in the same cell or the next despite rounding.
constexpr double kCellSlack = 1.01;

/// The farthest an entity a cell holds may reach, as a share of the
/// entering radius. One that reaches farther (a floor, a wall) is looked at
/// by every connection; few do, and cells stay little wider for the many
/// that do not.
constexpr double kCelledReach = 0.25;

/// How wide cells are under an entering radius of `radius`.
double cellWidth(double radius) noexcept {
    return radius * (1 + kCelledReach) * kCellSlack;
}

/// A reach as interest uses it: one that is not a positive number is none.
double saneReach(double reach) noexcept {
    return reach > 0 ? reach : 0;
}

/// What a state record takes whose value is `length` bytes.
std::size_t recordBytes(NetEntityId entity, std::size_t component, std::size_t length) noexcept {
    return network::varintSize(entity.value) + network::varintSize(component) + length;
}

/// The cell a finite coordinate is in, for cells `width` wide. Far out,
/// cells are clamped, which keeps coordinates in the same cell or the next
/// where they were.
std::int64_t cellOf(double coordinate, double width) noexcept {
    constexpr double kFar = 1099511627776.0;
    return static_cast<std::int64_t>(std::clamp(std::floor(coordinate / width), -kFar, kFar));
}

/// A cell's bucket among `mask` + 1: any mix does, since a bucket's
/// entities are only candidates, each checked by distance.
std::size_t bucketFor(const std::array<std::int64_t, 3>& cell, std::size_t mask) noexcept {
    std::uint64_t mixed = (static_cast<std::uint64_t>(cell[0]) * 0x9e3779b97f4a7c15U) ^
                          (static_cast<std::uint64_t>(cell[1]) * 0xc2b2ae3d27d4eb4fU) ^
                          (static_cast<std::uint64_t>(cell[2]) * 0x165667b19e3779f9U);
    mixed ^= mixed >> 29U;
    return static_cast<std::size_t>(mixed) & mask;
}

bool finite(const std::array<double, 3>& at) noexcept {
    return std::isfinite(at[0]) && std::isfinite(at[1]) && std::isfinite(at[2]);
}

double apart(const std::array<double, 3>& left, const std::array<double, 3>& right) noexcept {
    double squared = 0;
    for (std::size_t axis = 0; axis < left.size(); ++axis) {
        const double kDelta = left[axis] - right[axis];
        squared += kDelta * kDelta;
    }
    return std::sqrt(squared);
}

/// The part of a distance by which one is taken for shorter, against rounding.
constexpr double kRounding = 1e-9;

/// What it costs to ask about one entity and to note when to ask again, in
/// entities asked about in one walk over all of them.
constexpr std::size_t kAskedCost = 4;

/// Past this many runs in order, a list is sorted rather than merged.
constexpr int kMostRuns = 8;

/// Puts entities in order where they are a few runs already in order, each
/// merged in a pass; past `kMostRuns` runs they are sorted.
void orderRuns(std::vector<world::EntityHandle>& entities) {
    auto ordered = std::ranges::is_sorted_until(entities);
    for (int runs = 1; ordered != entities.end(); ++runs) {
        if (runs == kMostRuns) {
            std::ranges::sort(entities);
            return;
        }
        const auto kRunEnd = std::is_sorted_until(ordered, entities.end());
        std::inplace_merge(entities.begin(), ordered, kRunEnd);
        ordered = kRunEnd;
    }
}

} // namespace

void ReplicationServer::State::forgetValues() noexcept {
    // Together, or what stands would never be found again.
    kept.clear();
    std::ranges::for_each(rows, &ChangedRows::forget);
    if (positions) {
        positions->forget();
    }
    changed.clear();
    places.clear();
    moved.clear();
    entities.clear();
    reachVersion.reset();
    filed.clear();
    buckets.clear();
    filedCount = 0;
    unitAt.clear();
    unitsVersion.reset();
}

void ReplicationServer::State::publish(world::World& world, world::TickIndex tick) {
    ++publishes;
    // Kept for as many publishes as a connection may go between being
    // published to; one looked at less often looks at everything.
    Changed newest;
    if (changed.size() > settings.statePeriod) {
        newest = std::move(changed.front());
        changed.pop_front();
        newest.entities.clear();
        newest.appeared.clear();
        newest.gone.clear();
        newest.moved.clear();
    }
    newest.publish = publishes;
    const KeptValues::Counts kCounts = kept.update(world, rows, settings.table.components, naming, newest);
    statistics.valuesEncoded += kCounts.encoded;
    statistics.valuesDormant += kCounts.dormant;
    locate(world, newest);
    changed.push_back(std::move(newest));
    if (settings.interest && settings.units != nullptr) {
        readUnits();
    }
    heldMark.resize(kept.slots(), 0);
    // A connection has its turn once in `statePeriod` ticks, and may then have
    // what came together since.
    const auto kEach = static_cast<std::int64_t>(settings.joinBytesPerTick);
    joinLeft = std::min(joinLeft + kEach, kEach * std::max<std::int64_t>(settings.statePeriod, 1));
    turns.clear();
    for (auto& [id, peer] : peers) {
        turns.push_back(&peer);
    }
    // Who went longest without goes first: those who joined before, and in a
    // game with an interest always come upon more, do not take it all.
    if (!std::ranges::is_sorted(turns, {}, &Peer::joinedAt)) {
        std::ranges::stable_sort(turns, {}, &Peer::joinedAt);
    }
    for (Peer* const kPeer : turns) {
        publishTo(*kPeer, tick);
    }
}

void ReplicationServer::State::locate(world::World& world, Changed& newest) {
    entities.resize(kept.slots());
    for (const world::EntityHandle kAppeared : newest.appeared) {
        moved.add(kAppeared.slot);
    }
    for (const world::EntityHandle kGone : newest.gone) {
        moved.add(kGone.slot);
    }
    if (positions) {
        readPlaces(world);
    }
    moved.drain([&](std::uint32_t slot) {
        if (slot >= entities.size()) {
            return;
        }
        PresentEntity& entity = entities[slot];
        entity = {.entity = kept.entityIn(slot)};
        if (const std::array<double, 3>* const kAt = locationOf(entity.entity); kAt != nullptr) {
            entity.located = true;
            entity.at = *kAt;
            entity.reach = settings.reach != nullptr ? saneReach(settings.reach->reach(entity.entity)) : 0;
        }
        if (settings.interest) {
            file(slot);
            if (!entity.entity.isNull()) {
                newest.moved.push_back(entity.entity);
            }
        }
    });
    // A shape may grow where it stands.
    if (settings.interest && settings.reach != nullptr && reachVersion != settings.reach->version()) {
        reachVersion = settings.reach->version();
        for (std::size_t slot = 0; slot < entities.size(); ++slot) {
            PresentEntity& entity = entities[slot];
            const double kReach = entity.located ? saneReach(settings.reach->reach(entity.entity)) : 0;
            if (entity.located && kReach != entity.reach) {
                entity.reach = kReach;
                file(slot);
                newest.moved.push_back(entity.entity);
            }
        }
    }
}

namespace {

/// The coordinates of a component's value in memory.
std::array<double, 3> coordinates(const std::byte* value, std::span<const WireField> axes) noexcept {
    std::array<double, 3> at{};
    for (std::size_t axis = 0; axis < std::min(axes.size(), at.size()); ++axis) {
        if (axes[axis].kind == WireKind::F32) {
            float read = 0;
            std::memcpy(&read, value + axes[axis].offset, sizeof read);
            at[axis] = read;
        } else {
            std::memcpy(&at[axis], value + axes[axis].offset, sizeof at[axis]);
        }
    }
    return at;
}

} // namespace

void ReplicationServer::State::readPlaces(world::World& world) {
    const InterestSettings& interest = *settings.interest;
    positions->walk(world, [&](const world::ColumnChunk& chunk, std::size_t first, std::size_t end, bool wrote) {
        for (std::size_t row = first; wrote && row < end; ++row) {
            const std::byte* const kValue = chunk.columns[0] + (row * positionSize);
            const Place place{
                .entity = chunk.entities[row], .at = coordinates(kValue, interest.axes), .seen = publishes};
            if (place.entity.slot >= places.size()) {
                places.resize(std::size_t{place.entity.slot} + 1);
            }
            places[place.entity.slot] = place;
            moved.add(place.entity.slot);
        }
    });
    // One that left its row is in another by now, or has no position more.
    for (const world::EntityHandle kLeft : positions->left()) {
        if (Place& place = places[kLeft.slot]; place.entity == kLeft && place.seen != publishes) {
            place = {};
            moved.add(kLeft.slot);
        }
    }
}

void ReplicationServer::State::file(std::size_t slot) {
    filed.resize(std::max(filed.size(), entities.size()));
    const PresentEntity& kEntity = entities[slot];
    const bool kFiling = !kEntity.entity.isNull();
    if (kFiling && filed[slot].bucket == kNowhere && (filedCount + 1) * 2 + 1 > buckets.size()) {
        // All of them anew, into twice as many as there are.
        buckets.assign(std::bit_ceil(std::max<std::size_t>((filedCount + 1) * 2, 16)) + 1, kNowhere);
        filedCount = 0;
        std::ranges::fill(filed, Filed{});
        for (std::size_t other = 0; other < entities.size(); ++other) {
            if (other != slot && !entities[other].entity.isNull()) {
                file(other);
            }
        }
    }
    std::size_t bucket = kNowhere;
    if (kFiling) {
        const double kWidth = cellWidth(settings.interest->radius);
        const bool kCelled =
            kEntity.located && finite(kEntity.at) && kEntity.reach <= settings.interest->radius * kCelledReach;
        bucket =
            kCelled ? bucketFor(
                          {cellOf(kEntity.at[0], kWidth), cellOf(kEntity.at[1], kWidth), cellOf(kEntity.at[2], kWidth)},
                          buckets.size() - 2)
                    : buckets.size() - 1;
    }
    Filed& entry = filed[slot];
    if (entry.bucket == bucket) {
        return;
    }
    if (entry.bucket != kNowhere) {
        (entry.previous != kNowhere ? filed[entry.previous].next : buckets[entry.bucket]) = entry.next;
        if (entry.next != kNowhere) {
            filed[entry.next].previous = entry.previous;
        }
        --filedCount;
    }
    entry = {.bucket = bucket};
    if (bucket != kNowhere) {
        entry.next = std::exchange(buckets[bucket], slot);
        if (entry.next != kNowhere) {
            filed[entry.next].previous = slot;
        }
        ++filedCount;
    }
}

void ReplicationServer::State::readUnits() {
    if (unitsVersion == settings.units->version()) {
        return;
    }
    unitsVersion = settings.units->version();
    unitAt.clear();
    const std::span<const StreamedUnit> kUnits = settings.units->units();
    for (std::size_t unit = 0; unit < kUnits.size(); ++unit) {
        for (const world::EntityHandle kMember : kUnits[unit].entities) {
            if (kMember.slot >= unitAt.size()) {
                unitAt.resize(std::size_t{kMember.slot} + 1);
            }
            unitAt[kMember.slot] = {.entity = kMember, .unit = unit};
        }
    }
}

void ReplicationServer::State::reach(const std::array<double, 3>& viewer) {
    reachable.clear();
    if (buckets.empty()) {
        return;
    }
    const auto kTake = [this](std::size_t bucket) {
        for (std::size_t slot = buckets[bucket]; slot != kNowhere; slot = filed[slot].next) {
            reachable.push_back(slot);
        }
    };
    // Those no cell holds, for every viewer.
    kTake(buckets.size() - 1);
    if (!finite(viewer)) {
        // Rare enough to look at everything, and never in reach of what is.
        reachable.resize(entities.size());
        for (std::size_t index = 0; index < entities.size(); ++index) {
            reachable[index] = index;
        }
        return;
    }
    const std::array<std::int64_t, 3> kAt = cellAt(viewer);
    // One to three axes: the cells around the viewer's along each, and its
    // own along the axes interest does not use, where every entity is at
    // nought. Each bucket once, however many of those cells it holds.
    const std::size_t kAxes = settings.interest->axes.size();
    const std::int64_t kSpan[3] = {1, kAxes > 1 ? 1 : 0, kAxes > 2 ? 1 : 0};
    std::array<std::size_t, 27> around{};
    std::size_t count = 0;
    for (std::int64_t x = -kSpan[0]; x <= kSpan[0]; ++x) {
        for (std::int64_t y = -kSpan[1]; y <= kSpan[1]; ++y) {
            for (std::int64_t z = -kSpan[2]; z <= kSpan[2]; ++z) {
                around[count++] = bucketFor({kAt[0] + x, kAt[1] + y, kAt[2] + z}, buckets.size() - 2);
            }
        }
    }
    std::sort(around.begin(), around.begin() + static_cast<std::ptrdiff_t>(count));
    for (std::size_t at = 0; at < count; ++at) {
        if (at == 0 || around[at] != around[at - 1]) {
            kTake(around[at]);
        }
    }
}

std::array<std::int64_t, 3> ReplicationServer::State::cellAt(const std::array<double, 3>& at) const noexcept {
    const double kWidth = cellWidth(settings.interest->radius);
    return {cellOf(at[0], kWidth), cellOf(at[1], kWidth), cellOf(at[2], kWidth)};
}

bool ReplicationServer::State::askFew(Peer& peer, const std::array<double, 3>* viewer, bool unitsChanged) {
    Nearness& nearness = peer.nearness;
    std::size_t moving = 0;
    for (const Changed& kChanged : changed) {
        moving += peer.lookedAt.has_value() && kChanged.publish > *peer.lookedAt ? kChanged.moved.size() : 0;
    }
    nearness.many = moving * kAskedCost > peer.mapped.size() + nearness.around;
    if (nearness.many || viewer == nullptr || !finite(*viewer) || !nearness.at.has_value() ||
        nearness.viewer != peer.player || nearness.cell != cellAt(*viewer) || unitsChanged ||
        !peer.lookedAt.has_value() || changed.empty() || changed.front().publish > *peer.lookedAt + 1) {
        return false;
    }
    nearness.travelled += apart(*nearness.at, *viewer);
    nearness.at = *viewer;
    if (!std::isfinite(nearness.travelled)) {
        return false;
    }
    asked.assign(nearness.undone.begin(), nearness.undone.end());
    for (std::uint32_t slot = 0; nearness.due.take(nearness.travelled, slot);) {
        if (const world::EntityHandle kDue = kept.entityIn(slot); !kDue.isNull()) {
            asked.push_back(kDue);
        }
    }
    for (const Changed& kChanged : changed) {
        if (kChanged.publish > *peer.lookedAt) {
            for (const auto* const kWhich : {&kChanged.gone, &kChanged.moved}) {
                asked.insert(asked.end(), kWhich->begin(), kWhich->end());
            }
        }
    }
    std::ranges::sort(asked);
    asked.erase(std::ranges::unique(asked).begin(), asked.end());
    return true;
}

void ReplicationServer::State::noteNearness(Peer& peer, const std::array<double, 3>* viewer, bool everything) {
    Nearness& nearness = peer.nearness;
    nearness.around = everything ? reachable.size() : nearness.around;
    if (nearness.many || viewer == nullptr || !finite(*viewer)) {
        nearness.at.reset();
        return;
    }
    const auto kNote = [&](std::size_t index) {
        const PresentEntity& kEntity = entities[index];
        const auto kSlot = static_cast<std::uint32_t>(index);
        // For the others the distance decides nothing; nor for any that could
        // enter while the client holds all it may.
        if ((nearness.full && heldMark[index] != markNow) || kEntity.entity.isNull() || !kEntity.located ||
            !finite(kEntity.at) || kEntity.entity == peer.player || unitOf(kEntity.entity) != kNowhere) {
            nearness.due.remove(kSlot);
            return;
        }
        const double kApart = apart(kEntity.at, *viewer);
        const double kLimit =
            (heldMark[index] == markNow ? settings.interest->leaveRadius : settings.interest->radius) + kEntity.reach;
        // A little before it can be, as distances and their sum are rounded.
        const double kAt =
            nearness.travelled + std::abs(kApart - kLimit) - ((kApart + kLimit + nearness.travelled) * kRounding);
        // A reach without end, or a distance past what its square can hold,
        // has no margin: asked about every time.
        nearness.due.set(kSlot, std::isfinite(kAt) ? kAt : 0);
    };
    if (!everything) {
        for (const world::EntityHandle kAsked : asked) {
            if (kAsked.slot < entities.size()) {
                kNote(kAsked.slot);
            }
        }
        return;
    }
    nearness.at = *viewer;
    nearness.viewer = peer.player;
    nearness.cell = cellAt(*viewer);
    nearness.travelled = 0;
    nearness.due.clear();
    for (const std::size_t kIndex : reachable) {
        kNote(kIndex);
    }
    for (const auto& [entity, mapping] : peer.mapped) {
        if (const std::size_t kIndex = presentIndex(entity); kIndex != kNowhere) {
            kNote(kIndex);
        }
    }
}

const std::array<double, 3>* ReplicationServer::State::locationOf(world::EntityHandle entity) const noexcept {
    return !entity.isNull() && entity.slot < places.size() && places[entity.slot].entity == entity
               ? &places[entity.slot].at
               : nullptr;
}

std::size_t ReplicationServer::State::presentIndex(world::EntityHandle entity) const noexcept {
    return kept.holds(entity) ? entity.slot : kNowhere;
}

bool ReplicationServer::State::relevant(const Peer& peer,
                                        const std::array<double, 3>* viewer,
                                        const PresentEntity& entity,
                                        bool mapped) const noexcept {
    if (!settings.interest || entity.entity == peer.player) {
        return true;
    }
    if (const std::size_t kUnit = unitOf(entity.entity); kUnit != kNowhere) {
        return peer.unitsIn[kUnit];
    }
    if (!entity.located) {
        return true;
    }
    if (viewer == nullptr) {
        return false;
    }
    double distance = 0;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const double kDelta = entity.at[axis] - (*viewer)[axis];
        distance += kDelta * kDelta;
    }
    // Measured to the nearest of its shape: its position, less its reach.
    const double kLimit = (mapped ? settings.interest->leaveRadius : settings.interest->radius) + entity.reach;
    // A position that is not a number is never within reach.
    return distance <= kLimit * kLimit;
}

bool ReplicationServer::State::unitsFor(Peer& peer, const std::array<double, 3>* viewer) {
    bool differs = false;
    const std::span<const StreamedUnit> kUnits = settings.units->units();
    if (peer.unitsVersion != settings.units->version() || peer.unitsIn.size() != kUnits.size()) {
        peer.unitsIn.assign(kUnits.size(), false);
        peer.unitsVersion = settings.units->version();
        differs = true;
    }
    for (std::size_t unit = 0; unit < kUnits.size(); ++unit) {
        const bool kWasIn = peer.unitsIn[unit];
        if (kUnits[unit].persistent || viewer == nullptr) {
            peer.unitsIn[unit] = kUnits[unit].persistent;
            differs = differs || kWasIn != kUnits[unit].persistent;
            continue;
        }
        // Near any of its entities, held to the leaving radius once in.
        const double kLimit = kWasIn ? settings.interest->leaveRadius : settings.interest->radius;
        peer.unitsIn[unit] = std::ranges::any_of(kUnits[unit].entities, [&](world::EntityHandle member) {
            const std::size_t kIndex = presentIndex(member);
            if (kIndex == kNowhere || !entities[kIndex].located) {
                return false;
            }
            double distance = 0;
            for (std::size_t axis = 0; axis < 3; ++axis) {
                const double kDelta = entities[kIndex].at[axis] - (*viewer)[axis];
                distance += kDelta * kDelta;
            }
            const double kWithin = kLimit + entities[kIndex].reach;
            return distance <= kWithin * kWithin;
        });
        differs = differs || kWasIn != peer.unitsIn[unit];
    }
    return differs;
}

std::size_t ReplicationServer::State::unitOf(world::EntityHandle entity) const noexcept {
    return entity.slot < unitAt.size() && unitAt[entity.slot].entity == entity ? unitAt[entity.slot].unit : kNowhere;
}

bool ReplicationServer::State::isPresent(world::EntityHandle entity) const noexcept {
    return presentIndex(entity) != kNowhere;
}

void ReplicationServer::State::sendPace(Peer& peer) {
    if (!peer.leastLead.has_value()) {
        return;
    }
    std::array<std::byte, 24> payload{};
    network::Writer writer{payload};
    const Pace kPace{.measuredLead = *peer.leastLead,
                     .targetLead = settings.targetInputLead,
                     .greatestLead = std::min(settings.inputFutureWindow - 1, kMaximumPaceLead)};
    peer.leastLead.reset();
    if (encodePace(writer, kPace).has_value()) {
        static_cast<void>(sessions->sendDatagram(peer.connection,
                                                 network::DatagramRecord{.lane = network::DatagramLane::State,
                                                                         .laneEpoch = peer.accept.replicationEpoch,
                                                                         .sequence = ++peer.stateSequence,
                                                                         .payloadType = kPacePayload,
                                                                         .payload = writer.written()}));
    }
}

void ReplicationServer::State::keepChecksum(Peer& peer, world::TickIndex tick) {
    if (predicted.empty()) {
        return;
    }
    scopeValues.assign(predicted.size(), {});
    if (isPresent(peer.player)) {
        const auto [kFirst, kEnd] = kept.valuesOf(peer.player);
        for (std::size_t at = kFirst; at != kEnd; ++at) {
            const auto kPlace = std::ranges::find(predicted, kept[at].component);
            if (kPlace != predicted.end() && !kept[at].gone) {
                scopeValues[static_cast<std::size_t>(kPlace - predicted.begin())] = kept.bytesOf(kept[at]);
            }
        }
    }
    peer.checksums.keep(tick.value, predictedChecksum(scopeValues));
    if (settings.captureDivergences) {
        peer.checksums.keepScope(tick.value, scopeValues);
    }
}

std::size_t ReplicationServer::State::retireLeaving(Peer& peer, world::TickIndex tick, bool& unretired) {
    // In ID order, so what was declared together goes as one run, as many
    // as the budget and the frames hold: a frame holds no more than the
    // connection's frames may, and its runs start again from nothing.
    std::ranges::sort(leaving);
    const auto kFrame = [](std::size_t payload) {
        return frameBytes(network::ControlFrame::MappingRetire, payload);
    };
    const std::size_t kFrameRoom = static_cast<std::size_t>(peer.accept.maximumFrame);
    const std::size_t kHead = network::varintSize(peer.accept.replicationEpoch);
    retirement = MappingRetirement{.replicationEpoch = peer.accept.replicationEpoch};
    std::size_t sent = 0;
    std::size_t payload = kHead;
    std::uint64_t after = 0;
    std::size_t taken = 0;
    for (; taken < leaving.size(); ++taken) {
        const std::uint32_t kId = leaving[taken].first;
        const bool kExtends = !retirement.runs.empty() && kId == after;
        std::size_t more = kExtends ? network::varintSize(retirement.runs.back().count + 1) -
                                          network::varintSize(retirement.runs.back().count)
                                    : network::varintSize(kId - after) + 1;
        if (payload + more > kFrameRoom && !retirement.runs.empty()) {
            sent += sendRetirement(peer);
            retirement.runs.clear();
            payload = kHead;
            after = 0;
            more = network::varintSize(kId) + 1;
        }
        if (payload + more > kFrameRoom || sent + kFrame(payload + more) > settings.mappingBytesPerPublish) {
            break;
        }
        if (!retirement.runs.empty() && kId == after) {
            ++retirement.runs.back().count;
        } else {
            retirement.runs.push_back(MappingRun{.first = NetEntityId{kId}, .count = 1});
        }
        payload += more;
        after = std::uint64_t{kId} + 1;
    }
    if (!retirement.runs.empty()) {
        sent += sendRetirement(peer);
    }
    // The ID is never used again in this epoch. A mapping past the budget
    // stays, retiring: it counts against the bound on mappings and is sent
    // nothing more, and an entity that comes back while it does is
    // declared anew only once it went.
    retiredNow.clear();
    for (std::size_t index = 0; index < leaving.size(); ++index) {
        const auto& [id, entity] = leaving[index];
        Mapping* const kMapping = peer.mapped.find(entity);
        if (index >= taken) {
            kMapping->retiringSince = kMapping->retiringSince.value_or(tick.value);
            unretired = true;
            continue;
        }
        if (kMapping->firstSent.has_value()) {
            peer.retired.push_back(Sent{
                .entity = entity, .from = *kMapping->firstSent, .until = kMapping->retiringSince.value_or(tick.value)});
        }
        peer.byNetEntity.erase(id);
        retiredNow.push_back(entity);
    }
    std::ranges::sort(retiredNow);
    peer.mapped.erase(retiredNow);
    return sent;
}

void ReplicationServer::State::tieJumps(std::span<Candidate> values, std::size_t room) const {
    const auto kComponentOf = [this](const Candidate& candidate) {
        return kept[candidate.present].component;
    };
    if (!jumps.has_value() || !std::ranges::contains(values, *jumps, kComponentOf)) {
        return;
    }
    const auto kTied = [&](const Candidate& candidate) {
        return withJumps[kComponentOf(candidate)] != 0;
    };
    // From the place of the one that waited longest.
    const auto kFirst = std::ranges::find_if(values, kTied);
    const auto kEnd = std::stable_partition(kFirst, values.end(), kTied);
    std::size_t bytes = 0;
    for (auto each = kFirst; each != kEnd; ++each) {
        bytes += each->bytes;
    }
    if (bytes <= room) {
        kFirst->together = static_cast<std::size_t>(kEnd - kFirst);
    }
}

void ReplicationServer::State::publishTo(Peer& peer, world::TickIndex tick) {
    keepChecksum(peer, tick);
    std::erase_if(peer.retired, [&](const Sent& gone) {
        return gone.until + kInterestKept < tick.value;
    });
    if (settings.input && peer.heardInput && tick.value % settings.paceInterval == 0) {
        sendPace(peer);
    }
    // Each connection on its own tick of the period, so the work of a
    // period is spread across its ticks.
    if ((tick.value + peer.connection.value) % settings.statePeriod != 0) {
        return;
    }
    const std::array<double, 3>* const kViewer = locationOf(peer.player);
    const bool kUnitsChanged = settings.units != nullptr && settings.interest && unitsFor(peer, kViewer);
    // Without interest, what a connection holds changes only as entities
    // come and go: it retires those gone and declares those that
    // appeared since its last turn, unless those are no longer kept or the
    // bounds on mappings left some undone. Where it holds all it may, there is
    // nothing to declare. Otherwise every entity is looked at.
    const bool kGoings = !settings.interest && !peer.retiring && peer.lookedAt.has_value() && !changed.empty() &&
                         changed.front().publish <= *peer.lookedAt + 1;
    const bool kComings = kGoings && !peer.bounded;
    const auto kComing = [&](std::vector<world::EntityHandle> Changed::* which) {
        comings.clear();
        for (const Changed& kChanged : changed) {
            if (kChanged.publish > *peer.lookedAt) {
                comings.insert(comings.end(), (kChanged.*which).begin(), (kChanged.*which).end());
            }
        }
        std::ranges::sort(comings);
        comings.erase(std::ranges::unique(comings).begin(), comings.end());
    };
    // Retire what is gone or out of interest, then declare what entered,
    // within the bytes a publish may send of either: a mass removal goes
    // over several publishes, never more at once than the client's
    // transport holds between its reads. Retirements go first, as the
    // client holds a mapping until its retirement arrives and counts it
    // against its bound. What stays is marked as held for this connection.
    ++markNow;
    leaving.clear();
    const auto kStays = [&](world::EntityHandle entity, const Mapping& mapping) {
        const std::size_t kIndex = presentIndex(entity);
        const bool kPresent = kIndex != kNowhere;
        const bool kRetiring = mapping.retiringSince.has_value();
        if (kPresent && !kRetiring && relevant(peer, kViewer, entities[kIndex], true)) {
            heldMark[kIndex] = markNow;
            return;
        }
        statistics.interestLeft += kPresent && !kRetiring ? 1 : 0;
        leaving.emplace_back(mapping.id.value, entity);
    };
    // With interest, only what may be nearer or farther than it was at the
    // last look, where that can be told.
    const bool kFew = settings.interest && askFew(peer, kViewer, kUnitsChanged);
    if (kGoings) {
        kComing(&Changed::gone);
        for (const world::EntityHandle kGone : comings) {
            if (const Mapping* const kMapping = peer.mapped.find(kGone); kMapping != nullptr) {
                leaving.emplace_back(kMapping->id.value, kGone);
            }
        }
    } else if (kFew) {
        for (const world::EntityHandle kAsked : asked) {
            if (const Mapping* const kMapping = peer.mapped.find(kAsked); kMapping != nullptr) {
                kStays(kAsked, *kMapping);
            }
        }
    } else {
        for (const auto& [entity, mapping] : peer.mapped) {
            kStays(entity, mapping);
        }
    }
    bool unretired = false;
    std::size_t mappingBytes = retireLeaving(peer, tick, unretired);
    peer.nearness.undone.clear();
    for (std::size_t index = 0; unretired && index < leaving.size(); ++index) {
        if (peer.mapped.contains(leaving[index].second)) {
            peer.nearness.undone.push_back(leaving[index].second);
        }
    }
    if (peer.retired.size() > kMaximumTombstones) {
        peer.retired.erase(peer.retired.begin(),
                           peer.retired.begin() +
                               static_cast<std::ptrdiff_t>(peer.retired.size() - kMaximumTombstones));
    }
    // Declare what is new, before any state names it: the connection's
    // own player first, whatever the bound on mappings. What a publish
    // declares takes the next IDs in turn, so it goes as one run.
    const std::size_t kSettled = peer.mapped.size();
    std::optional<MappingRun> declaring;
    bool ownedFirst = false;
    const auto kDeclare = [&](world::EntityHandle entity) {
        // A retiring entity is not held, so it is not declared a second
        // time only because retirements filling the budget leave no room
        // for any declaration but the player's.
        RAWFRAME_ASSERT(!unretired || entity == peer.player, "a declaration follows a retirement left waiting");
        const NetEntityId kId{peer.nextNetEntity++};
        peer.mapped.add(entity, Mapping{.id = kId});
        peer.unsettled.push_back(entity);
        peer.byNetEntity[kId.value] = entity;
        if (!declaring.has_value()) {
            declaring = MappingRun{.first = kId};
            ownedFirst = entity == peer.player;
        }
        ++declaring->count;
    };
    if (!peer.mapped.contains(peer.player) && isPresent(peer.player) && peer.nextNetEntity != 0) {
        kDeclare(peer.player);
        heldMark[presentIndex(peer.player)] = markNow;
    }
    // What enters, declared in entity order up to the bound: few a tick,
    // so only they are put in order.
    entering.clear();
    // Room again after a client that held all it may: who enters may be any,
    // but for those it holds still.
    const bool kFull = peer.mapped.size() >= settings.maximumMapped;
    const bool kOpened = !kFull && peer.nearness.full;
    if (kOpened || (kGoings && !kComings && !kFull)) {
        for (const auto& [entity, mapping] : peer.mapped) {
            if (const std::size_t kIndex = presentIndex(entity);
                kIndex != kNowhere && !mapping.retiringSince.has_value()) {
                heldMark[kIndex] = markNow;
            }
        }
    }
    const auto kConsider = [&](std::size_t index) {
        if (!entities[index].entity.isNull() && heldMark[index] != markNow &&
            relevant(peer, kViewer, entities[index], false)) {
            entering.push_back(index);
        }
    };
    if (kComings) {
        kComing(&Changed::appeared);
        for (const world::EntityHandle kAppeared : comings) {
            const std::size_t kIndex = presentIndex(kAppeared);
            if (kIndex != kNowhere && kAppeared != peer.player && !peer.mapped.contains(kAppeared)) {
                entering.push_back(kIndex);
            }
        }
    } else if (kFull && (kGoings || settings.interest)) {
        // Each stays undeclared, whichever they are.
        reachable.clear();
    } else if (!settings.interest) {
        for (std::size_t index = 0; index < entities.size(); ++index) {
            kConsider(index);
        }
    } else if (kFew && !kOpened) {
        for (const world::EntityHandle kAsked : asked) {
            if (const std::size_t kIndex = presentIndex(kAsked); kIndex != kNowhere) {
                kConsider(kIndex);
            }
        }
    } else if (kViewer != nullptr) {
        reach(*kViewer);
        for (const std::size_t kIndex : reachable) {
            kConsider(kIndex);
        }
    } else {
        for (std::size_t slot = buckets.empty() ? kNowhere : buckets.back(); slot != kNowhere;
             slot = filed[slot].next) {
            kConsider(slot);
        }
    }
    // Every entity of a district in interest, wherever it stands.
    if (!unitAt.empty() && (!kFew || kOpened) && !kFull) {
        const std::span<const StreamedUnit> kUnits = settings.units->units();
        for (std::size_t unit = 0; unit < kUnits.size(); ++unit) {
            for (const world::EntityHandle kMember :
                 peer.unitsIn[unit] ? std::span{kUnits[unit].entities} : std::span<const world::EntityHandle>{}) {
                if (const std::size_t kIndex = presentIndex(kMember); kIndex != kNowhere) {
                    kConsider(kIndex);
                }
            }
        }
    }
    std::ranges::sort(entering);
    entering.erase(std::ranges::unique(entering).begin(), entering.end());
    peer.retiring = unretired;
    peer.bounded = unretired || (kGoings && !kComings && kFull);
    // A declaration costs its frame's bytes whatever its count, so the
    // count is bounded apart: it is what the client makes in one pump.
    for (std::size_t next = 0; next < entering.size(); ++next) {
        if (peer.mapped.size() >= settings.maximumMapped || peer.nextNetEntity == 0 ||
            peer.unacknowledged.size() >= kMostUnacknowledgedDeclarations ||
            (declaring.has_value() && declaring->count >= settings.mappingsPerPublish) ||
            mappingBytes + kLargestDeclarationFrame > settings.mappingBytesPerPublish) {
            peer.bounded = true;
            for (; peer.mapped.size() < settings.maximumMapped && next < entering.size(); ++next) {
                peer.nearness.undone.push_back(entities[entering[next]].entity);
            }
            break;
        }
        heldMark[entering[next]] = markNow;
        kDeclare(entities[entering[next]].entity);
    }
    if (declaring.has_value()) {
        peer.unacknowledged.push_back(*declaring);
        peer.declaredAt = peer.declaredAt.value_or(tick.value);
        peer.roundTrip.sent(tick.value);
        mappingBytes += sendDeclaration(peer, *declaring, ownedFirst);
    }
    peer.mapped.settle(kSettled);
    if (settings.interest) {
        peer.nearness.full = peer.mapped.size() >= settings.maximumMapped;
        noteNearness(peer, kViewer, !kFew || kOpened);
    }
    // State for acknowledged mappings, as many datagrams as the byte
    // budget allows.
    const std::size_t kRoom = static_cast<std::size_t>(peer.accept.maximumDatagram);
    records.resize(kRoom);
    network::Writer recordWriter{records};
    std::uint64_t count = 0;
    std::size_t used = 0;
    const std::size_t kAllowed = allowed(peer);
    const std::uint64_t kWait = waitOf(peer);
    inDatagram.clear();
    std::uint64_t flushed = 0;
    // Whether the client's player is mapped and acknowledged; how many of its
    // values the client does not hold; and how many of those are in the
    // datagram being made. It is known whole when all of them are.
    bool playerMapped = false;
    std::size_t playerPending = 0;
    std::size_t playerWritten = 0;
    // A datagram of what the records hold, or, with `empty`, of none.
    const auto kFlush = [&](bool empty = false) {
        if (count == 0 && !empty) {
            return;
        }
        datagram.resize(kRoom + kStateHeaderRoom);
        network::Writer writer{datagram};
        if (encodeStateHeader(writer,
                              StateHeader{.serverTick = tick.value,
                                          .consumedInputTick = peer.consumedInputTick,
                                          .playerWhole = playerMapped && playerWritten == playerPending,
                                          .recordCount = count})
                .has_value() &&
            writer.bytes(std::span{records}.first(used)).has_value() && writer.written().size() <= kRoom) {
            const network::DatagramRecord kState{.lane = network::DatagramLane::State,
                                                 .laneEpoch = peer.accept.replicationEpoch,
                                                 .sequence = ++peer.stateSequence,
                                                 .payloadType = kStatePayload,
                                                 .payload = writer.written()};
            if (sessions->sendDatagram(peer.connection, kState).has_value()) {
                ++flushed;
                ++statistics.stateDatagrams;
                statistics.stateBytes += writer.written().size();
                ++peer.stateDatagrams;
                peer.roundTrip.sent(tick.value);
                peer.stateBytes += writer.written().size();
                if (peer.sent.size() < kSentWindow) {
                    peer.unanswered += writer.written().size();
                    peer.sent.push_back(SentState{.sequence = peer.stateSequence,
                                                  .tick = tick.value,
                                                  .bytes = writer.written().size(),
                                                  .records = std::move(inDatagram)});
                }
            }
        }
        count = 0;
        used = 0;
        playerWritten = 0;
        recordWriter = network::Writer{records};
        inDatagram.clear();
    };

    // What needs sending: not known to be held, and not sent so recently
    // that its acknowledgement may still be on the way.
    // The values of the entities looked at, in entity order, each found
    // among the present values.
    candidates.clear();
    entitiesWaiting.clear();
    unsentWaiting.clear();
    std::uint64_t unsentFor = 0;
    named.clear();
    const PeerNames kNames{peer};
    const auto kValueOf = [this](std::size_t index, std::size_t namedAt) {
        const KeptValues::Value& value = kept[index];
        return naming[value.component] != 0 && !value.gone
                   ? std::span<const std::byte>{named}.subspan(namedAt, value.length)
                   : kept.bytesOf(value);
    };
    // Only what may need sending is looked at: what changed since
    // the connection was last looked at, and what it was not then known to
    // hold, its player always. Every mapping, in order, when those changes
    // are no longer kept, or when there are more of them than mappings, as
    // where most of a large World moves and a connection's interest holds
    // a part of it.
    looking.clear();
    bool everything = !peer.lookedAt.has_value() || changed.empty() || changed.front().publish > *peer.lookedAt + 1;
    std::size_t since = peer.unsettled.size();
    for (const Changed& kChanged : changed) {
        if (!everything && kChanged.publish > *peer.lookedAt) {
            since += kChanged.entities.size();
        }
    }
    everything = everything || since >= peer.mapped.size();
    if (!everything) {
        looking.assign(peer.unsettled.begin(), peer.unsettled.end());
        for (const Changed& kChanged : changed) {
            if (kChanged.publish > *peer.lookedAt) {
                looking.insert(looking.end(), kChanged.entities.begin(), kChanged.entities.end());
            }
        }
        looking.push_back(peer.player);
        // Each part is in entity order: what stayed unsettled was walked
        // in order and what was declared since was declared in order, and
        // each publish's changes are in slot order. During a large first
        // sending thousands stay unsettled, and sorting them every turn
        // was most of a connection's cost.
        orderRuns(looking);
        looking.erase(std::ranges::unique(looking).begin(), looking.end());
    }
    peer.lookedAt = publishes;
    unsettling.clear();
    peer.joining = false;
    const auto kLook = [&](world::EntityHandle entity, Mapping& held) {
        // A retiring mapping is sent nothing more.
        if (held.retiringSince.has_value()) {
            return;
        }
        if (!held.acknowledged || !isPresent(entity)) {
            unsettling.push_back(entity);
            return;
        }
        bool settled = true;
        // Whether a value of every component arrived, and whether one that did
        // not is to go now: never sent, or lost. A change of one that is under
        // way is the play's.
        bool arrived = true;
        bool unsent = false;
        const bool kPlayer = entity == peer.player;
        playerMapped = playerMapped || kPlayer;
        held.replicas.resize(settings.table.components.size());
        EntityWaiting group{.first = candidates.size()};
        // Until the client is known to hold the count of jumps, whatever goes of
        // the values shown between two states takes along all of them it is not
        // known to hold, though they were sent just now: each datagram it hears
        // then leaves it with the entity as it was at one tick. Else the count
        // of a jump that was lost would come without its place, or the place
        // without its count, and the jump be slid through.
        bool jumpOwed = false;
        resting.clear();
        const auto kAdd = [&](const Candidate& candidate) {
            group.bytes += candidate.bytes;
            candidates.push_back(candidate);
        };
        const auto [kFrom, kTo] = kept.valuesOf(entity);
        for (std::size_t kIndex = kFrom; kIndex != kTo; ++kIndex) {
            const KeptValues::Value& value = kept[kIndex];
            // Another's own values are never this connection's.
            if (!kPlayer && ownOnly[value.component] != 0) {
                continue;
            }
            Replica& replica = held.replicas[value.component];
            ++statistics.valuesLookedAt;
            // Who was never sent it has nothing to take off.
            if (value.gone && !replica.sent) {
                continue;
            }
            // An entity it names goes by this connection's name for it.
            const ComponentCodec& codec = settings.table.components[value.component];
            const std::size_t kNamedAt = named.size();
            if (naming[value.component] != 0 && !value.gone) {
                named.resize(named.size() + value.length);
                network::Writer writer{std::span{named}.subspan(kNamedAt)};
                static_cast<void>(codec.encode(value.source, writer, &kNames));
            }
            const std::span<const std::byte> kValue = kValueOf(kIndex, kNamedAt);
            if (replica.held(kValue, value.gone)) {
                ++statistics.recordsHeld;
                continue;
            }
            playerPending += kPlayer ? 1 : 0;
            settled = false;
            arrived = arrived && replica.acknowledgedAt.has_value();
            jumpOwed = jumpOwed || (jumps == value.component && !value.gone);
            // The player's own do not wait for a far client's answer: until
            // they arrive, nothing confirms what it predicts. And a change of
            // what it predicts goes in the next state as well: where it is
            // lost, each state after it is one that the client cannot arrive
            // at, and corrects.
            const bool kOnceMore = kPlayer && foretold[value.component] != 0 && replica.sentAt == replica.changedAt;
            const std::uint64_t kRests = !kPlayer ? kWait : kOnceMore ? 1 : settings.resendAfter;
            const Candidate kCandidate{
                .priority = replica.priority + (kPlayer ? kOwnedPriority : 1),
                .present = kIndex,
                .named = kNamedAt,
                .bytes = recordBytes(
                    held.id, value.component + (value.gone ? settings.table.components.size() : 0), value.length),
                .mapping = &held};
            if (replica.sent && !replica.lost && tick.value - replica.sentAt < kRests &&
                replica.same(kValue, value.gone)) {
                if (withJumps[value.component] != 0) {
                    resting.push_back(kCandidate);
                }
                continue;
            }
            unsent = unsent || (!replica.acknowledgedAt.has_value() &&
                                (!replica.sent || replica.lost || tick.value - replica.sentAt >= kRests));
            replica.priority = kCandidate.priority;
            kAdd(kCandidate);
        }
        if (jumpOwed && std::ranges::any_of(std::span{candidates}.subspan(group.first), [this](const Candidate& each) {
                return withJumps[kept[each.present].component] != 0;
            })) {
            std::ranges::for_each(resting, kAdd);
        }
        held.arrived = held.arrived || arrived;
        peer.joining = peer.joining || !held.arrived;
        group.count = candidates.size() - group.first;
        if (group.count > 0) {
            // The order they go in where not all of them fit, and are counted
            // in for what goes beside them.
            const std::span<Candidate> kIts = std::span{candidates}.subspan(group.first);
            const auto kFirst = [](const Candidate& left, const Candidate& right) {
                return left.priority != right.priority ? left.priority > right.priority : left.present < right.present;
            };
            // Most were sent together and wait for as long.
            if (!std::ranges::is_sorted(kIts, kFirst)) {
                std::ranges::sort(kIts, kFirst);
            }
            tieJumps(kIts, std::min(kRoom - kStateHeaderRoom, peer.stateBytesPerPublish - kStateHeaderRoom));
            if (unsent && !held.arrived && !kPlayer && settings.joinBytesPerTick > 0) {
                held.apart = held.apart.has_value() ? held.apart : apartOf(entity, peer.player);
                group.apart = *held.apart;
                unsentFor = std::max(unsentFor, kIts.front().priority);
                unsentWaiting.push_back(group);
            } else {
                entitiesWaiting.push_back(group);
            }
        }
        if (!settled) {
            unsettling.push_back(entity);
        }
    };
    if (everything) {
        for (auto& [entity, held] : peer.mapped) {
            kLook(entity, held);
        }
    } else {
        for (const world::EntityHandle kEntity : looking) {
            if (Mapping* const kHeld = peer.mapped.find(kEntity); kHeld != nullptr) {
                kLook(kEntity, *kHeld);
            }
        }
    }
    peer.unsettled.swap(unsettling);
    // The publish is laid out first, value by value, and then written as it was
    // laid out. So what finds room is asked in one place, and what is weighed
    // for one value holds for what goes.
    struct Filled {
        // The bytes of the datagram being laid out, and of those before it.
        std::size_t used = 0;
        std::size_t spent = 0;
    };
    Filled filled;
    laid.clear();
    std::size_t room = kAllowed;
    const auto kNext = [](Filled& into) {
        into.spent += into.used > 0 ? into.used + kStateHeaderRoom : 0;
        into.used = 0;
    };
    // Adds a record where the publish has room for it, and else nothing: not
    // the datagram either that it would have begun.
    const auto kPut = [&](Filled& into, std::size_t bytes) {
        Filled with = into;
        if (with.used + bytes + kStateHeaderRoom > kRoom) {
            kNext(with);
        }
        if (bytes + kStateHeaderRoom > kRoom || with.spent + with.used + bytes + kStateHeaderRoom > room) {
            return false;
        }
        with.used += bytes;
        into = with;
        return true;
    };
    // The values from the first of `rest` on that go together, and their bytes.
    const auto kPieceOf = [](std::span<Candidate> rest) {
        return rest.first(rest.front().together);
    };
    const auto kBytesOf = [](std::span<const Candidate> piece) {
        std::size_t bytes = 0;
        for (const Candidate& kEach : piece) {
            bytes += kEach.bytes;
        }
        return bytes;
    };
    const auto kFits = [&](Filled into, std::span<const Candidate> piece) {
        return kPut(into, kBytesOf(piece));
    };
    const auto kValuesOf = [this](const EntityWaiting& entity) {
        return std::span{candidates}.subspan(entity.first, entity.count);
    };
    const auto kLayPiece = [&](std::span<const Candidate> piece) {
        const std::size_t kBytes = kBytesOf(piece);
        if (!kPut(filled, kBytes)) {
            return false;
        }
        for (const Candidate& kEach : piece) {
            laid.push_back({.candidate = &kEach, .begins = &kEach == &piece.front() && filled.used == kBytes});
        }
        return true;
    };
    // All the pieces of an entity up to the first that finds no room, or with
    // `each` every one that does. Whether all did.
    const auto kLayPieces = [&](std::span<Candidate> rest, bool each) {
        bool all = true;
        while (!rest.empty() && (all || each)) {
            const std::span<Candidate> kPiece = kPieceOf(rest);
            all = kLayPiece(kPiece) && all;
            rest = rest.subspan(kPiece.size());
        }
        return all;
    };
    // An entity whole where the publish holds it. Else, where it may go in
    // parts, what fits of it, what waited longest first.
    const auto kLay = [&](const EntityWaiting& entity, bool inParts) {
        const Filled kBefore = filled;
        const std::size_t kLaid = laid.size();
        // Where all of it goes in one datagram, but not in what is left of this
        // one, it begins the next, so none of it is lost alone.
        if (filled.used + entity.bytes + kStateHeaderRoom > kRoom && entity.bytes + kStateHeaderRoom <= kRoom) {
            kNext(filled);
        }
        if (kLayPieces(kValuesOf(entity), false)) {
            return;
        }
        filled = kBefore;
        laid.resize(kLaid);
        if (inParts) {
            static_cast<void>(kLayPieces(kValuesOf(entity), true));
        }
    };
    // The rule: in every publish, the value that waited longest among those
    // that find room beside the player's does go, with what else waits of its
    // entity where that fits. One that finds none, and waited longer than that
    // one and for a second, goes before the player's, which follow it if they
    // can: never in two publishes in a row, so the player's wait for one more at
    // the most. Whatever goes begins to wait anew. So of all values the one that
    // waited longest goes, once a second has passed, in the next publish or the
    // one after it, and none waits for more than those before it.
    EntityWaiting* own = nullptr;
    for (EntityWaiting& each : entitiesWaiting) {
        if (kept[candidates[each.first].present].entity == peer.player) {
            own = &each;
            kLay(each, true);
        }
    }
    const auto kLonger = [](const Candidate& left, const Candidate* right) {
        return right == nullptr || left.priority > right->priority;
    };
    EntityWaiting* first = nullptr;
    EntityWaiting* tooLarge = nullptr;
    const Candidate* longest = nullptr;
    Candidate* longestTooLarge = nullptr;
    for (EntityWaiting& each : entitiesWaiting) {
        if (&each == own) {
            continue;
        }
        for (std::span<Candidate> rest = kValuesOf(each); !rest.empty(); rest = rest.subspan(kPieceOf(rest).size())) {
            Candidate& value = rest.front();
            if (kFits(filled, kPieceOf(rest))) {
                each.priority = value.priority;
                if (kLonger(value, longest)) {
                    longest = &value;
                    first = &each;
                }
                // The rest of it waited for no longer, so none of them goes
                // before this one.
                break;
            }
            if (kLonger(value, longestTooLarge) && kFits({}, kPieceOf(rest))) {
                longestTooLarge = &value;
                tooLarge = &each;
            }
        }
    }
    const std::uint64_t kSecond = std::max<std::uint64_t>(
        peer.accept.tickRateTicks / std::max<std::uint64_t>(peer.accept.tickRateSeconds, 1) / settings.statePeriod, 1);
    peer.stoodAside = tooLarge != nullptr && longestTooLarge->priority >= kSecond &&
                      kLonger(*longestTooLarge, longest) && !peer.stoodAside;
    if (peer.stoodAside) {
        first = tooLarge;
        // Before the rest of its entity, which could leave it no room again.
        const std::span<Candidate> kValues = kValuesOf(*tooLarge);
        const auto kIts = kValues.begin() + (longestTooLarge - kValues.data());
        std::rotate(kValues.begin(), kIts, kIts + static_cast<std::ptrdiff_t>(longestTooLarge->together));
        filled = {};
        laid.clear();
        kLay(*tooLarge, true);
        kLay(*own, true);
    } else if (first != nullptr) {
        kLay(*first, true);
    }
    // The others whole, longest waiting first, ties in entity order, so a run
    // repeats. Taken in that order from a heap, and only while there is room
    // for the least that is waited for: the rest are deferred unsorted, as a
    // large first sending defers thousands a turn.
    std::size_t smallest = std::numeric_limits<std::size_t>::max();
    for (EntityWaiting& each : entitiesWaiting) {
        // Those that went are taken last and passed over.
        if (&each == own || &each == first) {
            each.count = 0;
            each.priority = 0;
        } else {
            smallest = std::min(smallest, each.bytes);
        }
    }
    const auto kAfter = [](const EntityWaiting& left, const EntityWaiting& right) {
        return left.priority != right.priority ? left.priority < right.priority : left.first > right.first;
    };
    std::ranges::make_heap(entitiesWaiting, kAfter);
    auto rest = entitiesWaiting.end();
    while (rest != entitiesWaiting.begin() && filled.spent + filled.used + smallest + kStateHeaderRoom <= kAllowed) {
        std::pop_heap(entitiesWaiting.begin(), rest, kAfter);
        --rest;
        if (rest->count > 0) {
            kLay(*rest, false);
        }
    }
    // Then what has not arrived there, beside its budget, the nearest first:
    // what is whole goes whole, and one larger than all of the room in parts.
    if (!unsentWaiting.empty()) {
        const std::size_t kBefore = filled.spent + filled.used;
        room = std::max(kAllowed, kBefore + joinRoom(peer, unsentFor));
        const auto kFarther = [](const EntityWaiting& left, const EntityWaiting& right) {
            return left.apart != right.apart ? left.apart > right.apart : left.first > right.first;
        };
        std::ranges::make_heap(unsentWaiting, kFarther);
        auto last = unsentWaiting.end();
        for (bool all = true; all && last != unsentWaiting.begin();) {
            std::pop_heap(unsentWaiting.begin(), last, kFarther);
            --last;
            const std::size_t kLaid = laid.size();
            kLay(*last, last + 1 == unsentWaiting.end());
            all = laid.size() - kLaid == last->count;
        }
        // What its budget had room for besides is no share of the join's rate.
        if (const std::size_t kWent = filled.spent + filled.used; kWent > kAllowed && !peer.own) {
            joinLeft -= static_cast<std::int64_t>(kWent - std::max(kBefore, kAllowed));
            peer.joinedAt = ++joinTurns;
        }
    } else if (!peer.joining) {
        peer.joinWindow = kJoinWindow;
    }
    const std::size_t kDeferred = candidates.size() - laid.size();
    statistics.recordsDeferred += kDeferred;
    peer.recordsDeferred += kDeferred;
    for (const Laid& kEach : laid) {
        if (kEach.begins) {
            kFlush();
        }
        const Candidate& candidate = *kEach.candidate;
        const KeptValues::Value& value = kept[candidate.present];
        Replica& replica = candidate.mapping->replicas[value.component];
        const std::span<const std::byte> kValue = kValueOf(candidate.present, candidate.named);
        [[maybe_unused]] const bool kWritten =
            encodeStateRecordHead(recordWriter,
                                  {.entity = candidate.mapping->id, .component = value.component, .gone = value.gone},
                                  settings.table.components.size())
                .has_value() &&
            recordWriter.bytes(kValue).has_value();
        RAWFRAME_ASSERT(kWritten, "a record laid out for a datagram finds its room there");
        if (!replica.sent || !replica.same(kValue, value.gone)) {
            replica.lastSent.assign(kValue);
            replica.gone = value.gone;
            replica.changedAt = tick.value;
            replica.sent = true;
        } else if (value.entity != peer.player || foretold[value.component] == 0 ||
                   replica.sentAt != replica.changedAt || replica.lost) {
            ++statistics.recordsResent;
            ++peer.recordsResent;
            replica.resentAt = tick.value;
        }
        replica.sentAt = tick.value;
        replica.lost = false;
        replica.priority = 0;
        candidate.mapping->firstSent = candidate.mapping->firstSent.value_or(tick.value);
        inDatagram.emplace_back(candidate.mapping->id.value, static_cast<std::uint32_t>(value.component));
        playerWritten += value.entity == peer.player ? 1 : 0;
        used = recordWriter.written().size();
        ++count;
        ++statistics.recordsSent;
        ++peer.recordsSent;
    }
    kFlush();
    noteWaiting(peer, tick, kAllowed, kDeferred > 0);
    // Nothing changed, yet the client still needs to hear which of its
    // input the server consumed: without it an idle player's predictions
    // are never confirmed, fill their window, and the first move after
    // waits for a state. Only while the client holds every value of
    // its player, so what its mirror holds is the server's state.
    if (flushed == 0 && settings.input && peer.heardInput && playerMapped && playerPending == 0) {
        kFlush(true);
    }
}

std::optional<std::array<double, 3>> ReplicationServer::State::standsAt(world::EntityHandle entity) {
    const std::size_t kIndex = presentIndex(entity);
    if (kIndex != kNowhere && entities[kIndex].located) {
        return entities[kIndex].at;
    }
    if (!placeAt.has_value() || !kept.holds(entity)) {
        return std::nullopt;
    }
    const auto [kFrom, kTo] = kept.valuesOf(entity);
    for (std::size_t index = kFrom; index != kTo; ++index) {
        const KeptValues::Value& value = kept[index];
        if (value.component == *placeAt && !value.gone) {
            const ComponentCodec& codec = settings.table.components[*placeAt];
            placed.assign(codec.size, std::byte{});
            network::Reader reader{kept.bytesOf(value)};
            if (codec.decode(reader, placed.data()).has_value()) {
                return coordinates(placed.data(), settings.place->axes);
            }
        }
    }
    return std::nullopt;
}

double ReplicationServer::State::apartOf(world::EntityHandle entity, world::EntityHandle player) {
    const auto kAt = standsAt(entity);
    if (!kAt.has_value()) {
        return -1;
    }
    const std::array<double, 3> kFrom = standsAt(player).value_or(*kAt);
    double sum = 0;
    for (std::size_t axis = 0; axis < kFrom.size(); ++axis) {
        sum += ((*kAt)[axis] - kFrom[axis]) * ((*kAt)[axis] - kFrom[axis]);
    }
    return std::isfinite(sum) ? sum : std::numeric_limits<double>::max();
}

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
    // seldom for four. A quarter of a second is longer than a client shows
    // others behind.
    const bool kIsLate = behind.whole && longest > 4 && peer.waitsTicks * 4 >= kSecond;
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
