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
#include <tuple>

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

void ReplicationServer::State::publish(world::World& world, world::TickIndex tick) {
    // The publish before's values are kept to compare with.
    std::swap(present, previousPresent);
    std::swap(encoded, previousEncoded);
    std::swap(gathered, previousGathered);
    std::swap(blocks, previousBlocks);
    ++publishes;
    gathered.clear();
    encoded.clear();
    blocks.clear();
    std::uint32_t slots = 0;
    std::size_t before = 0;
    for (std::size_t index = 0; index < queries.size(); ++index) {
        const ComponentCodec& codec = settings.table.components[index];
        const std::size_t kWire = codec.wireSize();
        queries[index].forEachChunk(world, [&](const world::ColumnChunk& chunk) {
            for (std::size_t first = 0; first < chunk.entities.size(); first += world::ColumnChunk::kBlockRows) {
                const std::size_t kBlock = first / world::ColumnChunk::kBlockRows;
                // The same block in the publish before, both lists in table,
                // archetype, then row order.
                BlockSeen seen{.component = index,
                               .archetype = chunk.archetype,
                               .block = kBlock,
                               .version = chunk.version(kBlock),
                               .first = gathered.size(),
                               .count = 0};
                const auto kPlace = [](const BlockSeen& each) {
                    return std::tuple{each.component, each.archetype, each.block};
                };
                while (before < previousBlocks.size() && kPlace(previousBlocks[before]) < kPlace(seen)) {
                    ++before;
                }
                if (before < previousBlocks.size() && kPlace(previousBlocks[before]) == kPlace(seen) &&
                    previousBlocks[before].version == seen.version) {
                    // Nothing wrote it and none of its rows came or went: its
                    // values are the publish before's, bytes and all, but for
                    // where they lie, which moves as the archetype grows.
                    const BlockSeen& kThen = previousBlocks[before];
                    for (std::size_t at = kThen.first; at < kThen.first + kThen.count; ++at) {
                        PresentValue value = previousGathered[at];
                        const std::size_t kOffset = encoded.size();
                        encoded.insert(encoded.end(),
                                       previousEncoded.begin() + static_cast<std::ptrdiff_t>(value.offset),
                                       previousEncoded.begin() +
                                           static_cast<std::ptrdiff_t>(value.offset + value.length));
                        value.offset = kOffset;
                        value.source = chunk.columns[0] + (value.row * codec.size);
                        value.dormant = true;
                        slots = std::max(slots, value.entity.slot + 1);
                        gathered.push_back(value);
                    }
                    statistics.valuesDormant += kThen.count;
                    seen.count = kThen.count;
                    blocks.push_back(seen);
                    continue;
                }
                const std::size_t kEnd = std::min(first + world::ColumnChunk::kBlockRows, chunk.entities.size());
                for (std::size_t row = first; row < kEnd; ++row) {
                    const std::size_t kOffset = encoded.size();
                    encoded.resize(kOffset + kWire);
                    network::Writer writer{std::span{encoded}.subspan(kOffset)};
                    if (!codec.encode(chunk.columns[0] + (row * codec.size), writer).has_value()) {
                        encoded.resize(kOffset);
                        continue;
                    }
                    slots = std::max(slots, chunk.entities[row].slot + 1);
                    gathered.push_back(PresentValue{.entity = chunk.entities[row],
                                                    .component = index,
                                                    .offset = kOffset,
                                                    .length = kWire,
                                                    .source = chunk.columns[0] + (row * codec.size),
                                                    .row = row,
                                                    .dormant = false});
                    ++statistics.valuesEncoded;
                }
                seen.count = gathered.size() - seen.first;
                blocks.push_back(seen);
            }
        });
    }
    // Into entity then component order without comparing: a World has one
    // live entity in a slot, so slot order is entity order, and a counting
    // sort by slot keeps the component order the values were gathered in.
    valuesAt.assign(std::size_t{slots} + 1, 0);
    for (const PresentValue& value : gathered) {
        ++valuesAt[value.entity.slot + 1];
    }
    for (std::size_t slot = 1; slot < valuesAt.size(); ++slot) {
        valuesAt[slot] += valuesAt[slot - 1];
    }
    present.resize(gathered.size());
    filling.assign(valuesAt.begin(), valuesAt.end() - 1);
    for (const PresentValue& value : gathered) {
        present[filling[value.entity.slot]++] = value;
    }
    entities.clear();
    entityAt.assign(slots, kNowhere);
    for (std::uint32_t slot = 0; slot < slots; ++slot) {
        if (valuesAt[slot] != valuesAt[slot + 1]) {
            entityAt[slot] = entities.size();
            entities.push_back(
                PresentEntity{.entity = present[valuesAt[slot]].entity, .located = false, .at = {}, .reach = 0});
        }
    }
    noteChanges();
    locate(world);
    if (settings.interest) {
        cellEntities();
    }
    unitAt.clear();
    if (settings.interest && settings.units != nullptr) {
        unitAt.assign(slots, kNowhere);
        const std::span<const StreamedUnit> kUnits = settings.units->units();
        for (std::size_t unit = 0; unit < kUnits.size(); ++unit) {
            for (const world::EntityHandle kMember : kUnits[unit].entities) {
                if (isPresent(kMember)) {
                    unitAt[kMember.slot] = unit;
                }
            }
        }
    }
    heldMark.assign(entities.size(), 0);
    markNow = 0;
    for (auto& [id, peer] : peers) {
        publishTo(peer, tick);
    }
}

void ReplicationServer::State::noteChanges() {
    // Kept for as many publishes as a connection may go between being
    // published to; one looked at less often looks at everything.
    Changed newest;
    if (changed.size() > settings.statePeriod) {
        newest = std::move(changed.front());
        changed.pop_front();
    }
    newest.publish = publishes;
    newest.entities.clear();
    newest.appeared.clear();
    newest.gone.clear();
    // The entities, both in slot order: one in a slot the publish before
    // held another in, or none, appeared; the other is gone.
    std::size_t earlier = 0;
    for (const PresentEntity& kNow : entities) {
        while (earlier < previousEntities.size() && previousEntities[earlier].slot < kNow.entity.slot) {
            newest.gone.push_back(previousEntities[earlier++]);
        }
        if (earlier < previousEntities.size() && previousEntities[earlier] == kNow.entity) {
            ++earlier;
            continue;
        }
        if (earlier < previousEntities.size() && previousEntities[earlier].slot == kNow.entity.slot) {
            newest.gone.push_back(previousEntities[earlier++]);
        }
        newest.appeared.push_back(kNow.entity);
    }
    newest.gone.insert(
        newest.gone.end(), previousEntities.begin() + static_cast<std::ptrdiff_t>(earlier), previousEntities.end());
    previousEntities.clear();
    for (const PresentEntity& kNow : entities) {
        previousEntities.push_back(kNow.entity);
    }
    // Both in slot, then table, order: walked together.
    std::size_t before = 0;
    const auto kEarlier = [](const PresentValue& left, const PresentValue& right) {
        return left.entity.slot != right.entity.slot ? left.entity.slot < right.entity.slot
                                                     : left.component < right.component;
    };
    for (const PresentValue& value : present) {
        while (before < previousPresent.size() && kEarlier(previousPresent[before], value)) {
            ++before;
        }
        // A value that names entities is encoded again for each
        // connection, whose names for them may have changed: always looked
        // at. A dormant one is the publish before's.
        const bool kSame =
            naming[value.component] == 0 &&
            (value.dormant || (before < previousPresent.size() && previousPresent[before].entity == value.entity &&
                               previousPresent[before].component == value.component &&
                               sameBytes(std::span<const std::byte>{previousEncoded}.subspan(
                                             previousPresent[before].offset, previousPresent[before].length),
                                         std::span<const std::byte>{encoded}.subspan(value.offset, value.length))));
        if (!kSame && (newest.entities.empty() || newest.entities.back() != value.entity)) {
            newest.entities.push_back(value.entity);
        }
    }
    changed.push_back(std::move(newest));
}

void ReplicationServer::State::locate(world::World& world) {
    located.clear();
    locatedAt.clear();
    if (!positions) {
        return;
    }
    const InterestSettings& interest = *settings.interest;
    positions->forEachChunk(world, [&](const world::ColumnChunk& chunk) {
        for (std::size_t row = 0; row < chunk.entities.size(); ++row) {
            const std::byte* const kValue = chunk.columns[0] + (row * positionSize);
            Located entry{.entity = chunk.entities[row]};
            for (std::size_t axis = 0; axis < std::min(interest.axes.size(), entry.at.size()); ++axis) {
                const WireField& field = interest.axes[axis];
                if (field.kind == WireKind::F32) {
                    float value = 0;
                    std::memcpy(&value, kValue + field.offset, sizeof value);
                    entry.at[axis] = value;
                } else {
                    double value = 0;
                    std::memcpy(&value, kValue + field.offset, sizeof value);
                    entry.at[axis] = value;
                }
            }
            if (entry.entity.slot >= locatedAt.size()) {
                locatedAt.resize(std::size_t{entry.entity.slot} + 1, kNowhere);
            }
            locatedAt[entry.entity.slot] = located.size();
            located.push_back(entry);
            if (const std::size_t kIndex = presentIndex(entry.entity); kIndex != kNowhere) {
                entities[kIndex].located = true;
                entities[kIndex].at = entry.at;
                entities[kIndex].reach = settings.reach != nullptr ? saneReach(settings.reach->reach(entry.entity)) : 0;
            }
        }
    });
}

void ReplicationServer::State::cellEntities() {
    unplaced.clear();
    const std::size_t kBuckets = std::bit_ceil(std::max<std::size_t>(entities.size() * 2, 16));
    bucketMask = kBuckets - 1;
    bucketAt.assign(kBuckets + 1, 0);
    bucketOf.assign(entities.size(), kNowhere);
    const double kWidth = cellWidth(settings.interest->radius);
    const double kCelled = settings.interest->radius * kCelledReach;
    for (std::size_t index = 0; index < entities.size(); ++index) {
        const PresentEntity& entity = entities[index];
        if (!entity.located || !finite(entity.at) || !(entity.reach <= kCelled)) {
            unplaced.push_back(index);
            continue;
        }
        bucketOf[index] = bucketFor(
            {cellOf(entity.at[0], kWidth), cellOf(entity.at[1], kWidth), cellOf(entity.at[2], kWidth)}, bucketMask);
        ++bucketAt[bucketOf[index] + 1];
    }
    for (std::size_t bucket = 1; bucket <= kBuckets; ++bucket) {
        bucketAt[bucket] += bucketAt[bucket - 1];
    }
    bucketed.resize(bucketAt[kBuckets]);
    filling.assign(bucketAt.begin(), bucketAt.end() - 1);
    for (std::size_t index = 0; index < entities.size(); ++index) {
        if (bucketOf[index] != kNowhere) {
            bucketed[filling[bucketOf[index]]++] = index;
        }
    }
}

void ReplicationServer::State::reach(const std::array<double, 3>& viewer) {
    reachable.assign(unplaced.begin(), unplaced.end());
    if (!finite(viewer)) {
        // Rare enough to look at everything, and never in reach of what is.
        reachable.resize(entities.size());
        for (std::size_t index = 0; index < entities.size(); ++index) {
            reachable[index] = index;
        }
        return;
    }
    const double kWidth = cellWidth(settings.interest->radius);
    const std::array<std::int64_t, 3> kAt = {
        cellOf(viewer[0], kWidth), cellOf(viewer[1], kWidth), cellOf(viewer[2], kWidth)};
    // One to three axes: the cells around the viewer's along each, and its
    // own along the axes interest does not use, where every entity is at
    // nought. Each bucket once, however many of those cells it holds.
    const std::size_t kAxes = settings.interest->axes.size();
    const std::int64_t kSpan[3] = {1, kAxes > 1 ? 1 : 0, kAxes > 2 ? 1 : 0};
    std::array<std::size_t, 27> buckets{};
    std::size_t count = 0;
    for (std::int64_t x = -kSpan[0]; x <= kSpan[0]; ++x) {
        for (std::int64_t y = -kSpan[1]; y <= kSpan[1]; ++y) {
            for (std::int64_t z = -kSpan[2]; z <= kSpan[2]; ++z) {
                buckets[count++] = bucketFor({kAt[0] + x, kAt[1] + y, kAt[2] + z}, bucketMask);
            }
        }
    }
    std::sort(buckets.begin(), buckets.begin() + static_cast<std::ptrdiff_t>(count));
    for (std::size_t at = 0; at < count; ++at) {
        if (at == 0 || buckets[at] != buckets[at - 1]) {
            reachable.insert(reachable.end(),
                             bucketed.begin() + static_cast<std::ptrdiff_t>(bucketAt[buckets[at]]),
                             bucketed.begin() + static_cast<std::ptrdiff_t>(bucketAt[buckets[at] + 1]));
        }
    }
}

const std::array<double, 3>* ReplicationServer::State::locationOf(world::EntityHandle entity) const noexcept {
    if (entity.slot >= locatedAt.size() || locatedAt[entity.slot] == kNowhere) {
        return nullptr;
    }
    const Located& place = located[locatedAt[entity.slot]];
    return place.entity == entity ? &place.at : nullptr;
}

std::size_t ReplicationServer::State::presentIndex(world::EntityHandle entity) const noexcept {
    if (entity.slot >= entityAt.size() || entityAt[entity.slot] == kNowhere) {
        return kNowhere;
    }
    const std::size_t kIndex = entityAt[entity.slot];
    return entities[kIndex].entity == entity ? kIndex : kNowhere;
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

void ReplicationServer::State::unitsFor(Peer& peer, const std::array<double, 3>* viewer) {
    const std::span<const StreamedUnit> kUnits = settings.units->units();
    if (peer.unitsVersion != settings.units->version() || peer.unitsIn.size() != kUnits.size()) {
        peer.unitsIn.assign(kUnits.size(), false);
        peer.unitsVersion = settings.units->version();
    }
    for (std::size_t unit = 0; unit < kUnits.size(); ++unit) {
        if (kUnits[unit].persistent || viewer == nullptr) {
            peer.unitsIn[unit] = kUnits[unit].persistent;
            continue;
        }
        // Near any of its entities, held to the leaving radius once in.
        const double kLimit = peer.unitsIn[unit] ? settings.interest->leaveRadius : settings.interest->radius;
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
    }
}

std::size_t ReplicationServer::State::unitOf(world::EntityHandle entity) const noexcept {
    return entity.slot < unitAt.size() ? unitAt[entity.slot] : kNowhere;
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
                     .greatestLead = std::min(maximumAgeTicks(peer), kMaximumPaceLead)};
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
        for (std::size_t at = valuesAt[peer.player.slot]; at != valuesAt[peer.player.slot + 1]; ++at) {
            const auto kPlace = std::ranges::find(predicted, present[at].component);
            if (kPlace != predicted.end()) {
                scopeValues[static_cast<std::size_t>(kPlace - predicted.begin())] =
                    std::span{encoded}.subspan(present[at].offset, present[at].length);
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
        return present[candidate.present].component;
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
    if (!unitAt.empty()) {
        unitsFor(peer, kViewer);
    }
    // Without interest, what a connection holds changes only as entities
    // come and go: it retires those gone and declares those that
    // appeared since its last turn, unless those are no longer kept or the
    // bound on mappings left some undeclared. Otherwise every entity is
    // looked at.
    const bool kComings = !settings.interest && !peer.bounded && peer.lookedAt.has_value() && !changed.empty() &&
                          changed.front().publish <= *peer.lookedAt + 1;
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
    if (kComings) {
        kComing(&Changed::gone);
        for (const world::EntityHandle kGone : comings) {
            if (const Mapping* const kMapping = peer.mapped.find(kGone); kMapping != nullptr) {
                leaving.emplace_back(kMapping->id.value, kGone);
            }
        }
    } else {
        for (const auto& [entity, mapping] : peer.mapped) {
            const std::size_t kIndex = presentIndex(entity);
            const bool kPresent = kIndex != kNowhere;
            const bool kRetiring = mapping.retiringSince.has_value();
            if (kPresent && !kRetiring && relevant(peer, kViewer, entities[kIndex], true)) {
                heldMark[kIndex] = markNow;
                continue;
            }
            statistics.interestLeft += kPresent && !kRetiring ? 1 : 0;
            leaving.emplace_back(mapping.id.value, entity);
        }
    }
    bool unretired = false;
    std::size_t mappingBytes = retireLeaving(peer, tick, unretired);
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
    const auto kConsider = [&](std::size_t index) {
        if (heldMark[index] != markNow && relevant(peer, kViewer, entities[index], false)) {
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
    } else if (!settings.interest) {
        for (std::size_t index = 0; index < entities.size(); ++index) {
            kConsider(index);
        }
    } else if (kViewer != nullptr) {
        reach(*kViewer);
        for (const std::size_t kIndex : reachable) {
            kConsider(kIndex);
        }
    } else {
        for (const std::size_t kIndex : unplaced) {
            kConsider(kIndex);
        }
    }
    // Every entity of a district in interest, wherever it stands.
    if (!unitAt.empty()) {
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
    peer.bounded = unretired;
    // A declaration costs its frame's bytes whatever its count, so the
    // count is bounded apart: it is what the client makes in one pump.
    for (const std::size_t kIndex : entering) {
        if (peer.mapped.size() >= settings.maximumMapped || peer.nextNetEntity == 0 ||
            peer.unacknowledged.size() >= kMostUnacknowledgedDeclarations ||
            (declaring.has_value() && declaring->count >= settings.mappingsPerPublish) ||
            mappingBytes + kLargestDeclarationFrame > settings.mappingBytesPerPublish) {
            peer.bounded = true;
            break;
        }
        kDeclare(entities[kIndex].entity);
    }
    if (declaring.has_value()) {
        peer.unacknowledged.push_back(*declaring);
        peer.declaredAt = peer.declaredAt.value_or(tick.value);
        peer.roundTrip.sent(tick.value);
        mappingBytes += sendDeclaration(peer, *declaring, ownedFirst);
    }
    peer.mapped.settle(kSettled);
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
    named.clear();
    const PeerNames kNames{peer};
    const auto kValueOf = [this](std::size_t index, std::size_t namedAt) {
        const PresentValue& value = present[index];
        return naming[value.component] != 0 ? std::span<const std::byte>{named}.subspan(namedAt, value.length)
                                            : std::span<const std::byte>{encoded}.subspan(value.offset, value.length);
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
        for (std::size_t kIndex = valuesAt[entity.slot]; kIndex != valuesAt[entity.slot + 1]; ++kIndex) {
            const PresentValue& value = present[kIndex];
            // Another's own values are never this connection's.
            if (!kPlayer && ownOnly[value.component] != 0) {
                continue;
            }
            Replica& replica = held.replicas[value.component];
            ++statistics.valuesLookedAt;
            // An entity it names goes by this connection's name for it.
            const ComponentCodec& codec = settings.table.components[value.component];
            const std::size_t kNamedAt = named.size();
            if (naming[value.component] != 0) {
                named.resize(named.size() + value.length);
                network::Writer writer{std::span{named}.subspan(kNamedAt)};
                static_cast<void>(codec.encode(value.source, writer, &kNames));
            }
            const std::span<const std::byte> kValue = kValueOf(kIndex, kNamedAt);
            if (replica.held(kValue)) {
                ++statistics.recordsHeld;
                continue;
            }
            playerPending += kPlayer ? 1 : 0;
            settled = false;
            jumpOwed = jumpOwed || jumps == value.component;
            // The player's own do not wait for a far client's answer: until
            // they arrive, nothing confirms what it predicts.
            const Candidate kCandidate{.priority = replica.priority + (kPlayer ? kOwnedPriority : 1),
                                       .present = kIndex,
                                       .named = kNamedAt,
                                       .bytes = recordBytes(held.id, value.component, value.length),
                                       .mapping = &held};
            if (replica.sent && !replica.lost &&
                tick.value - replica.sentAt < (kPlayer ? settings.resendAfter : kWait) &&
                sameBytes(replica.lastSent.bytes(), kValue)) {
                if (withJumps[value.component] != 0) {
                    resting.push_back(kCandidate);
                }
                continue;
            }
            replica.priority = kCandidate.priority;
            kAdd(kCandidate);
        }
        if (jumpOwed && std::ranges::any_of(std::span{candidates}.subspan(group.first), [this](const Candidate& each) {
                return withJumps[present[each.present].component] != 0;
            })) {
            std::ranges::for_each(resting, kAdd);
        }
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
            tieJumps(kIts, std::min(kRoom - kStateHeaderRoom, settings.stateBytesPerPublish - kStateHeaderRoom));
            entitiesWaiting.push_back(group);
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
        if (bytes + kStateHeaderRoom > kRoom || with.spent + with.used + bytes + kStateHeaderRoom > kAllowed) {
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
        if (present[candidates[each.first].present].entity == peer.player) {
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
    const std::size_t kDeferred = candidates.size() - laid.size();
    statistics.recordsDeferred += kDeferred;
    peer.recordsDeferred += kDeferred;
    for (const Laid& kEach : laid) {
        if (kEach.begins) {
            kFlush();
        }
        const Candidate& candidate = *kEach.candidate;
        const PresentValue& value = present[candidate.present];
        Replica& replica = candidate.mapping->replicas[value.component];
        const std::span<const std::byte> kValue = kValueOf(candidate.present, candidate.named);
        [[maybe_unused]] const bool kWritten =
            encodeStateRecordHead(recordWriter, {.entity = candidate.mapping->id, .component = value.component})
                .has_value() &&
            recordWriter.bytes(kValue).has_value();
        RAWFRAME_ASSERT(kWritten, "a record laid out for a datagram finds its room there");
        if (!replica.sent || !sameBytes(replica.lastSent.bytes(), kValue)) {
            replica.lastSent.assign(kValue);
            replica.changedAt = tick.value;
            replica.sent = true;
        } else {
            ++statistics.recordsResent;
            ++peer.recordsResent;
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
    // Nothing changed, yet the client still needs to hear which of its
    // input the server consumed: without it an idle player's predictions
    // are never confirmed, fill their window, and the first move after
    // waits for a state. Only while the client holds every value of
    // its player, so what its mirror holds is the server's state.
    if (flushed == 0 && settings.input && peer.heardInput && playerMapped && playerPending == 0) {
        kFlush(true);
    }
}

} // namespace rawframe::world_replication
