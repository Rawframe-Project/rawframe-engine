#include "codec.h"
#include "rawframe/world/archetype.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <map>
#include <numeric>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rawframe::world_snapshot {

using detail::ChunkHeader;
using detail::ChunkKind;
using detail::Output;

namespace {

/// A projected component resolved against the World being captured.
struct Resolved {
    const SnapshotComponent* component = nullptr;
    schema::ComponentRuntimeId runtime;
};

result::Result<std::vector<Resolved>> resolve(const world::World& world, const SnapshotProjection& projection) {
    if (!projectionValid(projection)) {
        return detail::fail(result::ErrorClass::InvalidArgument,
                            SnapshotError::InvalidCandidate,
                            "the projection has a duplicate component or a field outside its component");
    }
    std::vector<Resolved> resolved;
    for (const SnapshotComponent& component : projection.components) {
        const auto kRuntime = world.registry().find(component.id);
        if (!kRuntime.has_value()) {
            return detail::fail(result::ErrorClass::InvalidArgument,
                                SnapshotError::InvalidCandidate,
                                "the projection names a component the World's registry lacks");
        }
        const schema::ComponentDescriptor& descriptor = world.registry().descriptor(*kRuntime);
        if (!descriptor.plainData || descriptor.size != component.size) {
            return detail::fail(result::ErrorClass::InvalidArgument,
                                SnapshotError::InvalidCandidate,
                                "a projected component is not plain data of its projected size");
        }
        resolved.push_back(Resolved{.component = &component, .runtime = *kRuntime});
    }
    // Chunks follow stable identity, whatever order the projection lists.
    std::sort(resolved.begin(), resolved.end(), [](const Resolved& left, const Resolved& right) {
        return left.component->id < right.component->id;
    });
    return resolved;
}

/// Writes one field of a value: integers as they are, floats with every NaN
/// made the one quiet NaN, and entities as their place in the artifact.
void writeField(Output& out,
                const SnapshotField& field,
                const std::byte* value,
                const std::unordered_map<world::EntityHandle, std::uint64_t>& places,
                std::uint64_t& references) {
    const std::byte* const kAt = value + field.offset;
    switch (field.kind) {
    case FieldKind::I8:
    case FieldKind::U8:
    case FieldKind::Bool:
        out.u8(std::to_integer<std::uint8_t>(*kAt));
        return;
    case FieldKind::I16:
    case FieldKind::U16: {
        std::uint16_t word = 0;
        std::memcpy(&word, kAt, sizeof word);
        out.u16(word);
        return;
    }
    case FieldKind::I32:
    case FieldKind::U32: {
        std::uint32_t word = 0;
        std::memcpy(&word, kAt, sizeof word);
        out.u32(word);
        return;
    }
    case FieldKind::I64:
    case FieldKind::U64: {
        std::uint64_t word = 0;
        std::memcpy(&word, kAt, sizeof word);
        out.u64(word);
        return;
    }
    case FieldKind::F32: {
        float real = 0;
        std::memcpy(&real, kAt, sizeof real);
        out.u32(real != real ? 0x7FC0'0000U : std::bit_cast<std::uint32_t>(real));
        return;
    }
    case FieldKind::F64: {
        double real = 0;
        std::memcpy(&real, kAt, sizeof real);
        out.u64(real != real ? 0x7FF8'0000'0000'0000ULL : std::bit_cast<std::uint64_t>(real));
        return;
    }
    case FieldKind::Entity: {
        world::EntityHandle handle;
        std::memcpy(&handle, kAt, sizeof handle);
        // Null, or an entity that no longer exists, which every door already
        // treats as the null entity: both are written as nought.
        const auto kPlace = handle.isNull() ? places.end() : places.find(handle);
        references += kPlace != places.end() ? 1 : 0;
        out.u64(kPlace != places.end() ? kPlace->second : 0);
        return;
    }
    }
}

/// The projected component a lifecycle names, or null when the checkpoint
/// does not carry it.
const Resolved* projectedOf(std::span<const Resolved> resolved, schema::ComponentRuntimeId runtime) noexcept {
    const auto kFound = std::ranges::find(resolved, runtime, &Resolved::runtime);
    return kFound == resolved.end() ? nullptr : &*kFound;
}

/// Writes what one watch or change names: its kind, then, for an addition
/// or a removal, the component's identity.
void writeKind(Output& out, world::LifecycleKind kind, const Resolved* component) {
    out.u8(static_cast<std::uint8_t>(kind));
    if (component != nullptr) {
        out.bytes(detail::subjectOf(component->component->id));
    }
}

/// The lifecycle's payload: the next sequence and the count dropped; each
/// reader by identity, in identity order, with its cursor and what it
/// watches; then each kept change: its sequence, kind and component, its
/// entity's place (nought for one no longer live), and a removal's last
/// value as its fields. Only what names a carried component, or a
/// destruction, is written.
void writeLifecycle(Output& out,
                    const world::Lifecycle& lifecycle,
                    std::span<const Resolved> resolved,
                    const std::unordered_map<world::EntityHandle, std::uint64_t>& places,
                    std::uint64_t& references) {
    out.u64(lifecycle.nextSequence());
    out.u64(lifecycle.dropped());
    std::vector<const world::LifecycleReader*> readers;
    for (const world::LifecycleReader& reader : lifecycle.readers()) {
        readers.push_back(&reader);
    }
    std::ranges::sort(readers, {}, [](const world::LifecycleReader* reader) {
        return std::string_view{reader->identity};
    });
    out.u32(static_cast<std::uint32_t>(readers.size()));
    for (const world::LifecycleReader* reader : readers) {
        out.u32(static_cast<std::uint32_t>(reader->identity.size()));
        out.bytes(std::as_bytes(std::span{reader->identity.data(), reader->identity.size()}));
        out.u64(reader->cursor);
        std::vector<std::pair<world::LifecycleKind, const Resolved*>> watches;
        for (const world::LifecycleWatch& watch : reader->watches) {
            const Resolved* const kComponent =
                watch.component.has_value() ? projectedOf(resolved, *watch.component) : nullptr;
            if (watch.kind == world::LifecycleKind::Destroyed || kComponent != nullptr) {
                watches.emplace_back(watch.kind, kComponent);
            }
        }
        out.u32(static_cast<std::uint32_t>(watches.size()));
        for (const auto& [kKind, kComponent] : watches) {
            writeKind(out, kKind, kComponent);
        }
    }
    std::vector<std::pair<const world::LifecycleChange*, const Resolved*>> changes;
    for (const world::LifecycleChange& change : lifecycle.changes()) {
        const Resolved* const kComponent =
            change.component.has_value() ? projectedOf(resolved, *change.component) : nullptr;
        if (change.kind == world::LifecycleKind::Destroyed || kComponent != nullptr) {
            changes.emplace_back(&change, kComponent);
        }
    }
    out.u32(static_cast<std::uint32_t>(changes.size()));
    for (const auto& [kChange, kComponent] : changes) {
        out.u64(kChange->sequence);
        writeKind(out, kChange->kind, kComponent);
        const auto kPlace = places.find(kChange->entity);
        out.u64(kPlace != places.end() ? kPlace->second : 0);
        const bool kValued =
            kChange->kind == world::LifecycleKind::Removed && kChange->value.size() == kComponent->component->size;
        out.u8(kValued ? 1 : 0);
        if (kValued) {
            for (const SnapshotField& field : kComponent->component->fields) {
                writeField(out, field, kChange->value.data(), places, references);
            }
        }
    }
}

} // namespace

struct StagedCheckpoint::State {
    struct Pending {
        ChunkKind kind;
        std::uint64_t records;
        detail::Subject subject;
        std::vector<std::byte> payload;
    };
    std::vector<Pending> chunks;
    detail::Totals totals;
    world::TickIndex tick;
    world::TickRate rate;
    Fingerprint schema{};
    Fingerprint projection{};
    SnapshotLimits limits;
    std::vector<std::string_view> leftOut;
};

StagedCheckpoint::StagedCheckpoint() noexcept = default;
StagedCheckpoint::StagedCheckpoint(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}
StagedCheckpoint::StagedCheckpoint(StagedCheckpoint&&) noexcept = default;
StagedCheckpoint& StagedCheckpoint::operator=(StagedCheckpoint&&) noexcept = default;
StagedCheckpoint::~StagedCheckpoint() = default;

std::size_t StagedCheckpoint::heldBytes() const noexcept {
    return state_ != nullptr ? state_->totals.decodedBytes : 0;
}

std::vector<std::string_view> StagedCheckpoint::leftOut() const {
    return state_ != nullptr ? state_->leftOut : std::vector<std::string_view>{};
}

namespace {

/// `bytes` in chunks of `kind`, all but the last full.
void pushWhole(StagedCheckpoint::State& state,
               ChunkKind kind,
               const detail::Subject& subject,
               std::span<const std::byte> bytes,
               std::size_t each) {
    for (std::size_t from = 0; from < bytes.size(); from += each) {
        const std::span<const std::byte> kPart = bytes.subspan(from, std::min(each, bytes.size() - from));
        state.chunks.push_back({kind, 1, subject, {kPart.begin(), kPart.end()}});
    }
}

/// How the World holds its entities: the slots ever used; the free ones, the
/// next one last; then each table in the order they were made: its components
/// by their numbers in the projection's stable order, and its rows by their
/// entities' places. Tables that differ only in what is not projected are one,
/// where the first of them was, with the rows of each after the other.
result::Status writeStructure(Output& out,
                              const world::World& world,
                              std::span<const Resolved> resolved,
                              const std::unordered_map<world::EntityHandle, std::uint64_t>& places) {
    struct Table {
        std::vector<std::uint32_t> components;
        std::vector<const world::detail::Archetype*> parts;
        std::size_t rows = 0;
    };
    std::vector<Table> tables;
    std::map<std::vector<std::uint32_t>, std::size_t> known;
    for (const auto& archetype : world.archetypes()) {
        std::vector<std::uint32_t> components;
        for (std::uint32_t index = 0; index < resolved.size(); ++index) {
            if (archetype->has(resolved[index].runtime)) {
                components.push_back(index);
            }
        }
        const auto [kAt, kNew] = known.try_emplace(components, tables.size());
        if (kNew) {
            tables.push_back(Table{.components = std::move(components), .parts = {}, .rows = 0});
        }
        Table& table = tables[kAt->second];
        table.parts.push_back(archetype.get());
        table.rows += archetype->size();
    }
    if (tables.size() > detail::kMaximumTables) {
        return detail::fail(result::ErrorClass::ResourceExhausted,
                            SnapshotError::LimitExceeded,
                            "the World has more tables than a checkpoint holds");
    }
    out.u32(static_cast<std::uint32_t>(world.usedSlots()));
    out.u32(static_cast<std::uint32_t>(world.freeSlots().size()));
    for (const std::uint32_t kSlot : world.freeSlots()) {
        out.u32(kSlot);
    }
    out.u32(static_cast<std::uint32_t>(tables.size()));
    for (const Table& table : tables) {
        out.u32(static_cast<std::uint32_t>(table.components.size()));
        for (const std::uint32_t kComponent : table.components) {
            out.u32(kComponent);
        }
        out.u32(static_cast<std::uint32_t>(table.rows));
        for (const world::detail::Archetype* const kPart : table.parts) {
            for (const world::EntityHandle kEntity : kPart->entities()) {
                out.u32(static_cast<std::uint32_t>(places.at(kEntity)));
            }
        }
    }
    return {};
}

/// The state of each of `parts` in chunks after those of `state`, in the order
/// of their identities, where it fits: the World's own chunks are known by now.
result::Status stageParts(const world::World& world,
                          std::span<StatePart* const> parts,
                          const std::unordered_map<world::EntityHandle, std::uint64_t>& places,
                          const SnapshotLimits& limits,
                          StagedCheckpoint::State& state) {
    std::vector<const StatePart*> ordered(parts.begin(), parts.end());
    std::ranges::sort(ordered, {}, [](const StatePart* part) {
        return detail::subjectOf(part->partIdentity());
    });
    for (std::size_t index = 0; index < ordered.size(); ++index) {
        const StatePart& kPart = *ordered[index];
        if (index > 0 && ordered[index - 1]->partIdentity() == kPart.partIdentity()) {
            return detail::fail(result::ErrorClass::InvalidArgument,
                                SnapshotError::InvalidCandidate,
                                "two parts of a checkpoint have one identity");
        }
        PartWriter writer{places};
        RAWFRAME_TRY(kPart.capturePart(world, writer));
        const std::vector<std::byte>& kBytes = writer.data();
        if (kBytes.empty()) {
            continue;
        }
        const std::size_t kChunks = (kBytes.size() + limits.maximumChunkBytes - 1) / limits.maximumChunkBytes;
        // Each chunk's header and its line in the manifest, and what every
        // artifact has: the headers, the manifest's end and the footer.
        constexpr std::size_t kEach = 256;
        constexpr std::size_t kAlways = 4096;
        const std::size_t kAll = state.chunks.size() + kChunks + 2;
        const std::size_t kMost =
            std::min({limits.maximumArtifactBytes, limits.maximumDecodedBytes, kMaximumStagedBytes});
        if (kAll > limits.maximumChunks ||
            state.totals.decodedBytes + kBytes.size() + (kAll * kEach) + kAlways > kMost) {
            state.leftOut.push_back(kPart.partName());
            continue;
        }
        pushWhole(state, ChunkKind::State, detail::subjectOf(kPart.partIdentity()), kBytes, limits.maximumChunkBytes);
        state.totals.decodedBytes += kBytes.size();
    }
    return {};
}

} // namespace

result::Result<StagedCheckpoint>
stage(const world::World& world, const SnapshotProjection& projection, const CaptureSettings& settings) {
    const SnapshotLimits& limits = settings.limits;
    if (limits.maximumEntities == 0 || limits.maximumRows == 0 || limits.maximumReferences == 0 ||
        limits.maximumRandomStreams == 0 || limits.maximumArtifactBytes == 0 || limits.maximumDecodedBytes == 0 ||
        limits.maximumChunks == 0 || limits.maximumChunkBytes == 0 || limits.rowsPerChunk == 0) {
        return detail::fail(
            result::ErrorClass::InvalidArgument, SnapshotError::LimitExceeded, "every snapshot limit is required");
    }
    if (!detail::validModSet(settings.identity.mods)) {
        return detail::fail(result::ErrorClass::InvalidArgument,
                            SnapshotError::InvalidCandidate,
                            "the mods are out of subject order, repeated, empty, or past their bounds");
    }
    RAWFRAME_TRY_ASSIGN(const std::vector<Resolved> kResolved, resolve(world, projection));

    // Every live entity, in slot order; its place in the artifact is its
    // position from one.
    std::vector<world::EntityHandle> entities;
    for (const auto& archetype : world.archetypes()) {
        entities.insert(entities.end(), archetype->entities().begin(), archetype->entities().end());
    }
    if (entities.size() > limits.maximumEntities) {
        return detail::fail(result::ErrorClass::ResourceExhausted,
                            SnapshotError::LimitExceeded,
                            "the World has more entities than the snapshot profile allows");
    }
    std::sort(entities.begin(), entities.end());
    std::unordered_map<world::EntityHandle, std::uint64_t> places;
    places.reserve(entities.size());
    for (std::size_t index = 0; index < entities.size(); ++index) {
        places.emplace(entities[index], index + 1);
    }

    auto state = std::make_unique<StagedCheckpoint::State>();
    using Pending = StagedCheckpoint::State::Pending;
    std::vector<Pending>& chunks = state->chunks;
    detail::Totals& totals = state->totals;
    totals.entities = entities.size();

    for (std::size_t first = 0; first < entities.size(); first += limits.rowsPerChunk) {
        const std::size_t kCount = std::min(limits.rowsPerChunk, entities.size() - first);
        Output directory;
        for (std::size_t index = first; index < first + kCount; ++index) {
            directory.u32(entities[index].slot);
        }
        chunks.push_back(Pending{ChunkKind::EntityDirectory, kCount, {}, std::move(directory.data())});
    }

    for (const Resolved& resolved : kResolved) {
        const std::size_t kGroup = rowGroup(*resolved.component, limits);
        Output rows;
        std::uint64_t count = 0;
        const auto kFlush = [&] {
            if (count != 0) {
                chunks.push_back(Pending{ChunkKind::ComponentRows,
                                         count,
                                         detail::subjectOf(resolved.component->id),
                                         std::move(rows.data())});
                rows = Output{};
                count = 0;
            }
        };
        for (std::size_t index = 0; index < entities.size(); ++index) {
            const auto* value = static_cast<const std::byte*>(world.getErased(entities[index], resolved.runtime));
            if (value == nullptr) {
                continue;
            }
            if (++totals.rows > limits.maximumRows) {
                return detail::fail(result::ErrorClass::ResourceExhausted,
                                    SnapshotError::LimitExceeded,
                                    "the World has more component rows than the snapshot profile allows");
            }
            rows.u64(index + 1);
            for (const SnapshotField& field : resolved.component->fields) {
                writeField(rows, field, value, places, totals.references);
            }
            if (++count == kGroup) {
                kFlush();
            }
        }
        kFlush();
    }

    const auto& streams = world.randomStreams();
    if (streams.size() > limits.maximumRandomStreams) {
        return detail::fail(result::ErrorClass::ResourceExhausted,
                            SnapshotError::LimitExceeded,
                            "the World has more random streams than the snapshot profile allows");
    }
    if (!streams.empty()) {
        Output random;
        for (const auto& [key, stream] : streams) {
            random.u32(static_cast<std::uint32_t>(key.first.size()));
            random.bytes(std::as_bytes(std::span{key.first.data(), key.first.size()}));
            random.u32(static_cast<std::uint32_t>(key.second.size()));
            random.bytes(std::as_bytes(std::span{key.second.data(), key.second.size()}));
            random.u64(stream.stateWord());
            random.u64(stream.incrementWord());
        }
        chunks.push_back(Pending{ChunkKind::RandomStreams, streams.size(), {}, std::move(random.data())});
    }
    if (!settings.identity.mods.empty()) {
        Output mods;
        detail::writeModSet(mods, settings.identity.mods);
        chunks.push_back(Pending{ChunkKind::ModSet, settings.identity.mods.size(), {}, std::move(mods.data())});
    }
    // Each queue whole in a chunk of its own, which its bound fits.
    for (const auto& [kName, kQueue] : world.queues().all()) {
        Output queue;
        detail::writeQueue(queue, kQueue);
        chunks.push_back(Pending{ChunkKind::Queue, 1, {}, std::move(queue.data())});
    }
    // The lifecycle whole, in one chunk its bounds keep under a MiB, for a
    // World with readers.
    if (!world.lifecycle().readers().empty()) {
        Output lifecycle;
        writeLifecycle(lifecycle, world.lifecycle(), kResolved, places, totals.references);
        chunks.push_back(Pending{ChunkKind::Lifecycle, 1, {}, std::move(lifecycle.data())});
    }
    Output structure;
    RAWFRAME_TRY(writeStructure(structure, world, kResolved, places));
    pushWhole(*state, ChunkKind::Structure, {}, structure.data(), limits.maximumChunkBytes);
    for (const Pending& chunk : chunks) {
        totals.decodedBytes += chunk.payload.size();
        if (chunk.payload.size() > limits.maximumChunkBytes) {
            return detail::fail(result::ErrorClass::ResourceExhausted,
                                SnapshotError::LimitExceeded,
                                "a chunk is larger than the snapshot profile allows");
        }
    }
    // The world header and the manifest are chunks too.
    if (chunks.size() + 2 > limits.maximumChunks || totals.references > limits.maximumReferences ||
        totals.decodedBytes > limits.maximumDecodedBytes) {
        return detail::fail(result::ErrorClass::ResourceExhausted,
                            SnapshotError::LimitExceeded,
                            "the checkpoint has more chunks, references, or bytes than the snapshot profile allows");
    }
    if (totals.decodedBytes > kMaximumStagedBytes) {
        return detail::fail(result::ErrorClass::ResourceExhausted,
                            SnapshotError::LimitExceeded,
                            "the staged checkpoint holds more than the snapshot profile allows apart from the World");
    }
    RAWFRAME_TRY(stageParts(world, settings.parts, places, limits, *state));
    state->tick = settings.tick;
    state->rate = settings.rate;
    state->schema = settings.identity.schema;
    state->projection = projectionFingerprint(projection);
    state->limits = limits;
    return StagedCheckpoint{std::move(state)};
}

result::Result<SealedCheckpoint> seal(StagedCheckpoint staged) {
    const StagedCheckpoint::State* const kState = staged.state();
    if (kState == nullptr) {
        return detail::fail(
            result::ErrorClass::InvalidArgument, SnapshotError::InvalidCandidate, "there is nothing staged to seal");
    }
    const detail::Totals& totals = kState->totals;
    const std::uint64_t kDivisor = std::gcd(std::uint64_t{kState->rate.ticks}, std::uint64_t{kState->rate.seconds});
    const detail::Fingerprints kFingerprints{.schema = kState->schema,
                                             .package = {},
                                             .projection = kState->projection,
                                             .toolchain = detail::toolchainFingerprint(),
                                             .profile = detail::profileFingerprint(kState->limits)};
    Output header;
    detail::writeWorldHeader(header,
                             detail::WorldHeader{.tick = kState->tick.value,
                                                 .rateNumerator = kState->rate.ticks / kDivisor,
                                                 .rateDenominator = kState->rate.seconds / kDivisor,
                                                 .fingerprints = kFingerprints,
                                                 .totals = totals});

    Output out;
    detail::writePrologue(out);
    detail::Manifest manifest{.entries = {}, .fingerprints = kFingerprints, .totals = totals};
    manifest.entries.push_back(detail::writeChunk(out, ChunkKind::WorldHeader, 0, 1, {}, header.data()));
    for (const StagedCheckpoint::State::Pending& chunk : kState->chunks) {
        manifest.entries.push_back(
            detail::writeChunk(out, chunk.kind, manifest.entries.size(), chunk.records, chunk.subject, chunk.payload));
    }
    Output manifestPayload;
    detail::writeManifest(manifestPayload, manifest);
    const ChunkHeader kManifest = detail::writeChunk(
        out, ChunkKind::Manifest, manifest.entries.size(), manifest.entries.size(), {}, manifestPayload.data());
    const std::uint64_t kPreFooter = out.data().size();
    const Fingerprint kDigest = base::sha256(std::span{out.data()}.first(kPreFooter));
    detail::writeFooter(out,
                        detail::Footer{.manifestOffset = kManifest.offset,
                                       .manifestSize = kManifest.storedSize,
                                       .chunkCount = manifest.entries.size() + 1,
                                       .preFooterSize = kPreFooter,
                                       .digest = kDigest,
                                       .manifestDigest = kManifest.digest});
    if (out.data().size() > kState->limits.maximumArtifactBytes) {
        return detail::fail(result::ErrorClass::ResourceExhausted,
                            SnapshotError::LimitExceeded,
                            "the checkpoint is larger than the snapshot profile allows");
    }
    return SealedCheckpoint{.bytes = std::move(out.data()), .digest = kDigest};
}

result::Result<std::vector<std::byte>>
capture(const world::World& world, const SnapshotProjection& projection, const CaptureSettings& settings) {
    RAWFRAME_TRY_ASSIGN(StagedCheckpoint staged, stage(world, projection, settings));
    RAWFRAME_TRY_ASSIGN(SealedCheckpoint sealed, seal(std::move(staged)));
    return std::move(sealed.bytes);
}

} // namespace rawframe::world_snapshot
