#include "codec.h"
#include "rawframe/world/errors.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <numeric>
#include <optional>
#include <string>
#include <vector>

namespace rawframe::world_snapshot {

using detail::ChunkHeader;
using detail::ChunkKind;
using detail::Input;

namespace {

/// An artifact that does not fit the process restoring it is an argument
/// that is wrong whatever the process's state: the incompatible
/// artifact, exit 65.
std::unexpected<result::Error> mismatch(std::string_view why) {
    return detail::fail(result::ErrorClass::InvalidArgument, SnapshotError::Mismatch, why);
}

std::unexpected<result::Error> badReference(std::string_view why) {
    return detail::fail(result::ErrorClass::DataLoss, SnapshotError::BadReference, why);
}

/// One component's rows, decoded and waiting for the candidate: values in
/// memory layout with entity fields holding places, not handles yet.
struct StagedComponent {
    const SnapshotComponent* component = nullptr;
    std::vector<std::uint64_t> places;
    std::vector<std::byte> values;
};

struct StagedStream {
    std::string owner;
    std::string name;
    world::Pcg32 state{0, 0};
};

/// The lifecycle, decoded: components by their projection, entities by
/// place, and a removed value's entity fields holding places.
struct StagedLifecycle {
    struct Watch {
        world::LifecycleKind kind;
        const SnapshotComponent* component = nullptr;
    };
    struct Reader {
        std::string identity;
        std::uint64_t cursor = 0;
        std::vector<Watch> watches;
    };
    struct Change {
        std::uint64_t sequence = 0;
        world::LifecycleKind kind;
        const SnapshotComponent* component = nullptr;
        std::uint64_t place = 0;
        std::vector<std::byte> value;
    };
    std::uint64_t nextSequence = 0;
    std::uint64_t dropped = 0;
    std::vector<Reader> readers;
    std::vector<Change> changes;
};

/// Reads one field into `value`, refusing what capture never writes: a NaN
/// other than the quiet one, a truth other than nought or one, an entity
/// place past the last entity.
result::Status
readField(Input& in, const SnapshotField& field, std::byte* value, std::uint64_t entities, std::uint64_t& references) {
    std::byte* const kAt = value + field.offset;
    const auto kStore = [kAt](auto word) {
        std::memcpy(kAt, &word, sizeof word);
    };
    switch (field.kind) {
    case FieldKind::I8:
    case FieldKind::U8:
    case FieldKind::Bool: {
        std::uint8_t byte = 0;
        if (!in.u8(byte) || (field.kind == FieldKind::Bool && byte > 1)) {
            return detail::malformed("a row is short, or a truth is neither nought nor one");
        }
        kStore(byte);
        return {};
    }
    case FieldKind::I16:
    case FieldKind::U16: {
        std::uint16_t word = 0;
        if (!in.u16(word)) {
            return detail::malformed("a row is short");
        }
        kStore(word);
        return {};
    }
    case FieldKind::I32:
    case FieldKind::U32:
    case FieldKind::F32: {
        std::uint32_t word = 0;
        if (!in.u32(word)) {
            return detail::malformed("a row is short");
        }
        const bool kNan = (word & 0x7F80'0000U) == 0x7F80'0000U && (word & 0x007F'FFFFU) != 0;
        if (field.kind == FieldKind::F32 && kNan && word != 0x7FC0'0000U) {
            return detail::malformed("a float is a NaN other than the canonical quiet one");
        }
        kStore(word);
        return {};
    }
    case FieldKind::I64:
    case FieldKind::U64:
    case FieldKind::F64: {
        std::uint64_t word = 0;
        if (!in.u64(word)) {
            return detail::malformed("a row is short");
        }
        const bool kNan =
            (word & 0x7FF0'0000'0000'0000ULL) == 0x7FF0'0000'0000'0000ULL && (word & 0x000F'FFFF'FFFF'FFFFULL) != 0;
        if (field.kind == FieldKind::F64 && kNan && word != 0x7FF8'0000'0000'0000ULL) {
            return detail::malformed("a double is a NaN other than the canonical quiet one");
        }
        kStore(word);
        return {};
    }
    case FieldKind::Entity: {
        std::uint64_t place = 0;
        if (!in.u64(place)) {
            return detail::malformed("a row is short");
        }
        if (place > entities) {
            return badReference("an entity field names a place past the last entity");
        }
        references += place != 0 ? 1 : 0;
        kStore(place);
        return {};
    }
    }
    return detail::malformed("a field kind generation 1 does not have");
}

/// Reads what a watch or a change names: its kind and, for an addition or a
/// removal, the projected component it names.
result::Status readKind(Input& in,
                        const SnapshotProjection& projection,
                        world::LifecycleKind& kind,
                        const SnapshotComponent*& component) {
    std::uint8_t raw = 0;
    if (!in.u8(raw) || raw > static_cast<std::uint8_t>(world::LifecycleKind::Destroyed)) {
        return detail::malformed("a lifecycle names a kind of change there is not");
    }
    kind = static_cast<world::LifecycleKind>(raw);
    component = nullptr;
    if (kind == world::LifecycleKind::Destroyed) {
        return {};
    }
    std::span<const std::byte> subject;
    if (!in.take(sizeof(detail::Subject), subject)) {
        return detail::malformed("a lifecycle is short");
    }
    const auto kFound = std::ranges::find_if(projection.components, [&](const SnapshotComponent& each) {
        return std::ranges::equal(detail::subjectOf(each.id), subject);
    });
    if (kFound == projection.components.end()) {
        return detail::malformed("a lifecycle names a component the projection does not");
    }
    component = &*kFound;
    return {};
}

/// The lifecycle's payload, as capture writes it and nothing else.
result::Result<StagedLifecycle> readLifecycle(std::span<const std::byte> payload,
                                              const SnapshotProjection& projection,
                                              std::uint64_t entities,
                                              std::uint64_t& references) {
    Input in{payload};
    StagedLifecycle read;
    std::uint32_t readers = 0;
    if (!in.u64(read.nextSequence) || !in.u64(read.dropped) || !in.u32(readers) ||
        readers > world::kMaximumLifecycleReaders) {
        return detail::malformed("a lifecycle is short, or has more readers than a World keeps");
    }
    for (std::uint32_t index = 0; index < readers; ++index) {
        StagedLifecycle::Reader& reader = read.readers.emplace_back();
        std::uint32_t length = 0;
        std::span<const std::byte> text;
        std::uint32_t watches = 0;
        if (!in.u32(length) || length == 0 || length > world::kMaximumLifecycleIdentityBytes ||
            !in.take(length, text) || !in.u64(reader.cursor) || !in.u32(watches) ||
            watches > world::kMaximumLifecycleWatches) {
            return detail::malformed("a lifecycle reader is short or past its bounds");
        }
        reader.identity.assign(reinterpret_cast<const char*>(text.data()), text.size());
        if (index != 0 && read.readers[index - 1].identity >= reader.identity) {
            return detail::malformed("lifecycle readers are out of order or repeated");
        }
        for (std::uint32_t watch = 0; watch < watches; ++watch) {
            StagedLifecycle::Watch& held = reader.watches.emplace_back();
            RAWFRAME_TRY(readKind(in, projection, held.kind, held.component));
        }
    }
    std::uint32_t changes = 0;
    if (!in.u32(changes) || changes > world::kMaximumLifecycleChanges) {
        return detail::malformed("a lifecycle holds more changes than a World keeps");
    }
    for (std::uint32_t index = 0; index < changes; ++index) {
        StagedLifecycle::Change& change = read.changes.emplace_back();
        std::uint8_t valued = 0;
        if (!in.u64(change.sequence)) {
            return detail::malformed("a lifecycle change is short");
        }
        RAWFRAME_TRY(readKind(in, projection, change.kind, change.component));
        if (!in.u64(change.place) || change.place > entities || !in.u8(valued) || valued > 1 ||
            (valued == 1 && change.kind != world::LifecycleKind::Removed)) {
            return detail::malformed("a lifecycle change names a place past the last entity, or a value it has not");
        }
        if (valued == 1) {
            change.value.resize(change.component->size);
            for (const SnapshotField& field : change.component->fields) {
                RAWFRAME_TRY(readField(in, field, change.value.data(), entities, references));
            }
        }
    }
    if (in.remaining() != 0) {
        return detail::malformed("a lifecycle is not its exact length");
    }
    return read;
}

/// How the World held its entities, its tables naming components by their
/// numbers in the projection's stable order and entities by their places.
struct StagedStructure {
    struct Table {
        std::vector<std::uint32_t> components;
        std::vector<std::uint32_t> places;
    };
    std::uint32_t usedSlots = 0;
    std::vector<std::uint32_t> freeSlots;
    std::vector<Table> tables;
};

/// So many numbers, no more than what is left holds.
bool readNumbers(Input& in, std::vector<std::uint32_t>& into) {
    std::uint32_t count = 0;
    if (!in.u32(count) || in.remaining() / sizeof(std::uint32_t) < count) {
        return false;
    }
    into.resize(count);
    return std::ranges::all_of(into, [&in](std::uint32_t& number) {
        return in.u32(number);
    });
}

/// The structure's payload, as capture writes it. That each slot and each set
/// of components is there once is the World's to say.
result::Result<StagedStructure>
readStructure(std::span<const std::byte> payload, std::size_t components, std::uint64_t entities) {
    Input in{payload};
    StagedStructure read;
    std::uint32_t tables = 0;
    if (!in.u32(read.usedSlots) || !readNumbers(in, read.freeSlots) || !in.u32(tables) || tables == 0 ||
        tables > detail::kMaximumTables) {
        return detail::malformed("a structure is short, or has no table or too many");
    }
    std::uint64_t rows = 0;
    for (std::uint32_t index = 0; index < tables; ++index) {
        StagedStructure::Table& table = read.tables.emplace_back();
        if (!readNumbers(in, table.components) || !readNumbers(in, table.places)) {
            return detail::malformed("a structure's table is short");
        }
        if ((!table.components.empty() && table.components.back() >= components) ||
            std::ranges::adjacent_find(table.components, std::greater_equal{}) != table.components.end()) {
            return detail::malformed("a table's components are not the projection's, each once and in order");
        }
        if (std::ranges::any_of(table.places, [entities](std::uint32_t place) {
                return place == 0 || place > entities;
            })) {
            return detail::malformed("a table's row names no entity");
        }
        rows += table.places.size();
    }
    if (rows != entities || in.remaining() != 0) {
        return detail::malformed("a structure is not its exact length, or its rows are not the entities");
    }
    return read;
}

/// Every chunk from the prologue to the footer, in order, each checked
/// against its digest, with the manifest checked against them all.
result::Result<std::vector<ChunkHeader>> walkChunks(std::span<const std::byte> artifact,
                                                    const detail::Footer& footer,
                                                    std::uint16_t generation,
                                                    const SnapshotLimits& limits,
                                                    detail::Manifest& manifest) {
    std::vector<ChunkHeader> chunks;
    std::uint64_t offset = detail::kPrologueSize;
    while (offset < footer.preFooterSize) {
        if (chunks.size() == limits.maximumChunks) {
            return detail::fail(result::ErrorClass::ResourceExhausted,
                                SnapshotError::LimitExceeded,
                                "the checkpoint has more chunks than the snapshot profile allows");
        }
        RAWFRAME_TRY_ASSIGN(const ChunkHeader kChunk, detail::readChunk(artifact.first(footer.preFooterSize), offset));
        if (kChunk.ordinal != chunks.size()) {
            return detail::malformed("chunk ordinals are not contiguous from nought");
        }
        chunks.push_back(kChunk);
        offset += detail::kChunkHeaderSize + kChunk.storedSize;
    }
    if (offset != footer.preFooterSize || chunks.size() < 2 || chunks.size() != footer.chunkCount) {
        return detail::malformed("the chunks do not end exactly at the footer, or their count is wrong");
    }
    const ChunkHeader& kLast = chunks.back();
    // Only component rows and states have a subject.
    if (chunks.front().kind != ChunkKind::WorldHeader || chunks.front().recordCount != 1 ||
        chunks.front().subject != detail::Subject{} || kLast.subject != detail::Subject{} ||
        kLast.kind != ChunkKind::Manifest || kLast.offset != footer.manifestOffset ||
        kLast.storedSize != footer.manifestSize || kLast.digest != footer.manifestDigest ||
        kLast.recordCount != chunks.size() - 1) {
        return detail::malformed("the first chunk is not the world header or the last is not the manifest");
    }
    // Kinds in file order: header, directory, rows, streams, structure,
    // manifest; rows of one component together and components in stable order,
    // and states the same. Each chunk of the structure and of a state is full
    // but its last.
    for (std::size_t index = 1; index + 1 < chunks.size(); ++index) {
        const ChunkHeader& kChunk = chunks[index];
        const ChunkHeader& kBefore = chunks[index - 1];
        const bool kState = kChunk.kind == ChunkKind::State;
        // What is one run of bytes, cut into chunks.
        const bool kWhole = kState || kChunk.kind == ChunkKind::Structure;
        const bool kSubjectless = kChunk.kind != ChunkKind::ComponentRows && !kState;
        if (kChunk.kind == ChunkKind::WorldHeader || kChunk.kind == ChunkKind::Manifest || kChunk.kind < kBefore.kind ||
            (kWhole && (generation < 2 || kChunk.recordCount != 1 || kChunk.storedSize == 0 ||
                        (kBefore.kind == kChunk.kind &&
                         (kChunk.subject < kBefore.subject ||
                          (kChunk.subject == kBefore.subject && kBefore.storedSize != limits.maximumChunkBytes))))) ||
            (kSubjectless && kChunk.subject != detail::Subject{}) ||
            (kChunk.kind == ChunkKind::RandomStreams && kBefore.kind == ChunkKind::RandomStreams) ||
            (kChunk.kind == ChunkKind::ModSet && kBefore.kind == ChunkKind::ModSet) ||
            (kChunk.kind == ChunkKind::Queue && kChunk.recordCount != 1) ||
            (kChunk.kind == ChunkKind::Lifecycle &&
             (kBefore.kind == ChunkKind::Lifecycle || kChunk.recordCount != 1)) ||
            (kChunk.kind == ChunkKind::ComponentRows && kBefore.kind == ChunkKind::ComponentRows &&
             kChunk.subject < kBefore.subject)) {
            return detail::malformed("the chunks are not in their generation's order");
        }
    }
    const std::span<const std::byte> kManifestBytes = artifact.subspan(
        static_cast<std::size_t>(kLast.offset + detail::kChunkHeaderSize), static_cast<std::size_t>(kLast.storedSize));
    RAWFRAME_TRY_ASSIGN(manifest, detail::readManifest(kManifestBytes, kLast.recordCount));
    for (std::size_t index = 0; index + 1 < chunks.size(); ++index) {
        const ChunkHeader& kEntry = manifest.entries[index];
        const ChunkHeader& kChunk = chunks[index];
        if (kEntry.ordinal != kChunk.ordinal || kEntry.kind != kChunk.kind || kEntry.subject != kChunk.subject ||
            kEntry.offset != kChunk.offset || kEntry.storedSize != kChunk.storedSize ||
            kEntry.recordCount != kChunk.recordCount || kEntry.digest != kChunk.digest) {
            return detail::malformed("the manifest disagrees with a chunk header");
        }
    }
    return chunks;
}

/// Each mod as `subject@version`, one space between.
std::string listed(std::span<const CheckpointMod> mods) {
    std::string text;
    for (const CheckpointMod& mod : mods) {
        text += (text.empty() ? "" : " ") + mod.subject + "@" + mod.version;
    }
    return text;
}

std::unexpected<result::Error> modSetChanged(const ModSetChange& change) {
    std::string changed;
    for (const ModSetChange::Changed& each : change.changed) {
        changed += (changed.empty() ? "" : " ") + each.subject + "@" + each.from + ">" + each.to;
    }
    result::Error error = detail::fail(result::ErrorClass::InvalidArgument,
                                       SnapshotError::ModSetChanged,
                                       "the checkpoint was taken with another set of mods")
                              .error();
    // Only what changed is named.
    for (const auto& [kKey, kValue] : {std::pair<std::string_view, std::string>{"added", listed(change.added)},
                                       std::pair<std::string_view, std::string>{"removed", listed(change.removed)},
                                       std::pair<std::string_view, std::string>{"changed", std::move(changed)}}) {
        if (!kValue.empty()) {
            error = std::move(error).withContext(kKey, kValue);
        }
    }
    return std::unexpected<result::Error>{std::move(error)};
}

std::span<const std::byte> payloadOf(std::span<const std::byte> artifact, const ChunkHeader& chunk) noexcept {
    return artifact.subspan(static_cast<std::size_t>(chunk.offset + detail::kChunkHeaderSize),
                            static_cast<std::size_t>(chunk.storedSize));
}

} // namespace

ModSetChange modSetChange(std::span<const CheckpointMod> recorded, std::span<const CheckpointMod> loading) {
    ModSetChange change;
    // Both in subject order: one merge.
    std::size_t was = 0;
    std::size_t now = 0;
    while (was < recorded.size() || now < loading.size()) {
        if (now == loading.size() || (was < recorded.size() && recorded[was].subject < loading[now].subject)) {
            change.removed.push_back(recorded[was++]);
        } else if (was == recorded.size() || loading[now].subject < recorded[was].subject) {
            change.added.push_back(loading[now++]);
        } else {
            if (recorded[was].version != loading[now].version) {
                change.changed.push_back(ModSetChange::Changed{
                    .subject = loading[now].subject, .from = recorded[was].version, .to = loading[now].version});
            }
            ++was;
            ++now;
        }
    }
    return change;
}

result::Result<CheckpointFacts> restore(std::span<const std::byte> artifact,
                                        const SnapshotProjection& projection,
                                        const CheckpointIdentity& identity,
                                        const SnapshotLimits& limits,
                                        world::World& candidate,
                                        std::span<StatePart* const> parts) {
    if (artifact.size() > limits.maximumArtifactBytes) {
        return detail::fail(result::ErrorClass::ResourceExhausted,
                            SnapshotError::LimitExceeded,
                            "the artifact is larger than the snapshot profile allows");
    }
    if (!projectionValid(projection)) {
        return detail::fail(result::ErrorClass::InvalidArgument,
                            SnapshotError::InvalidCandidate,
                            "the projection has a duplicate component or a field outside its component");
    }
    // Preflight: the container, every digest, and what it is of.
    RAWFRAME_TRY_ASSIGN(const std::uint16_t kGeneration, detail::readPrologue(artifact));
    RAWFRAME_TRY_ASSIGN(const detail::Footer kFooter, detail::readFooter(artifact, kGeneration));
    detail::Manifest manifest;
    RAWFRAME_TRY_ASSIGN(const std::vector<ChunkHeader> kChunks,
                        walkChunks(artifact, kFooter, kGeneration, limits, manifest));
    RAWFRAME_TRY_ASSIGN(const detail::WorldHeader kHeader, detail::readWorldHeader(payloadOf(artifact, kChunks[0])));
    const detail::Fingerprints kExpected{.schema = identity.schema,
                                         .package = {},
                                         .projection = projectionFingerprint(projection),
                                         .toolchain = detail::toolchainFingerprint(),
                                         .profile = detail::profileFingerprint(limits)};
    if (kHeader.fingerprints != manifest.fingerprints || kHeader.totals != manifest.totals) {
        return detail::malformed("the manifest and the world header disagree");
    }
    // The mods first: a game's schema covers its mods, so another mod set
    // would otherwise read as another game.
    std::vector<CheckpointMod> recorded;
    for (const ChunkHeader& chunk : kChunks) {
        if (chunk.kind == ChunkKind::ModSet) {
            RAWFRAME_TRY_ASSIGN(recorded, detail::readModSet(payloadOf(artifact, chunk), chunk.recordCount));
        }
    }
    if (const ModSetChange kChange = modSetChange(recorded, identity.mods); !kChange.empty()) {
        return modSetChanged(kChange);
    }
    if (kHeader.fingerprints.schema != kExpected.schema) {
        return mismatch("the checkpoint is of another game or schema");
    }
    if (kHeader.fingerprints != kExpected) {
        return mismatch("the checkpoint was written with another projection, codec, or snapshot profile");
    }
    const detail::Totals& kTotals = kHeader.totals;
    if (kTotals.entities > limits.maximumEntities || kTotals.rows > limits.maximumRows ||
        kTotals.references > limits.maximumReferences || kTotals.decodedBytes > limits.maximumDecodedBytes) {
        return detail::fail(result::ErrorClass::ResourceExhausted,
                            SnapshotError::LimitExceeded,
                            "the checkpoint holds more than the snapshot profile allows");
    }
    if (kHeader.rateNumerator == 0 || kHeader.rateDenominator == 0 ||
        std::gcd(kHeader.rateNumerator, kHeader.rateDenominator) != 1 || kHeader.rateNumerator > UINT32_MAX ||
        kHeader.rateDenominator > UINT32_MAX) {
        return detail::malformed("the tick rate is not a reduced nonzero fraction");
    }

    // Decode everything into cold staging; the candidate is not touched yet.
    std::uint64_t directory = 0;
    std::vector<std::uint32_t> slots;
    std::vector<std::byte> structureBytes;
    std::uint64_t rows = 0;
    std::uint64_t references = 0;
    std::uint64_t decoded = 0;
    std::vector<StagedComponent> staged;
    std::vector<StagedStream> streams;
    std::vector<detail::ReadQueue> queues;
    std::optional<StagedLifecycle> lifecycle;
    for (std::size_t index = 1; index + 1 < kChunks.size(); ++index) {
        const ChunkHeader& kChunk = kChunks[index];
        const std::span<const std::byte> kPayload = payloadOf(artifact, kChunk);
        decoded += kPayload.size();
        if (kPayload.size() > limits.maximumChunkBytes || decoded > limits.maximumDecodedBytes) {
            return detail::fail(result::ErrorClass::ResourceExhausted,
                                SnapshotError::LimitExceeded,
                                "a chunk, or the chunks together, are larger than the snapshot profile allows");
        }
        Input in{kPayload};
        // Row groups are the profile's: every chunk of a run but the last is
        // full, so one World has one artifact. A component's group follows
        // how wide its rows are.
        const ChunkHeader& kBefore = kChunks[index - 1];
        const bool kGrouped = kChunk.kind != ChunkKind::RandomStreams && kChunk.kind != ChunkKind::ModSet &&
                              kChunk.kind != ChunkKind::Queue && kChunk.kind != ChunkKind::Lifecycle &&
                              kChunk.kind != ChunkKind::Structure && kChunk.kind != ChunkKind::State;
        std::size_t group = limits.rowsPerChunk;
        if (kChunk.kind == ChunkKind::ComponentRows) {
            const auto kComponent = std::find_if(
                projection.components.begin(), projection.components.end(), [&](const SnapshotComponent& each) {
                    return detail::subjectOf(each.id) == kChunk.subject;
                });
            if (kComponent == projection.components.end()) {
                return mismatch("the checkpoint holds a component the projection does not");
            }
            group = rowGroup(*kComponent, limits);
        }
        if (kChunk.recordCount == 0 || (kGrouped && kChunk.recordCount > group) ||
            (kGrouped && kBefore.kind == kChunk.kind && kBefore.subject == kChunk.subject &&
             kBefore.recordCount != group)) {
            return detail::malformed("a chunk is empty, or not the profile's row group");
        }
        switch (kChunk.kind) {
        case ChunkKind::EntityDirectory:
            if (kGeneration >= 2) {
                for (std::uint64_t record = 0; record < kChunk.recordCount; ++record) {
                    std::uint32_t slot = 0;
                    if (!in.u32(slot) || (!slots.empty() && slot <= slots.back())) {
                        return detail::malformed("the entity directory is not slots in rising order");
                    }
                    slots.push_back(slot);
                }
                directory += kChunk.recordCount;
                break;
            }
            for (std::uint64_t record = 0; record < kChunk.recordCount; ++record) {
                std::uint64_t place = 0;
                if (!in.u64(place) || place != ++directory) {
                    return detail::malformed("the entity directory is not the places from one in order");
                }
            }
            break;
        case ChunkKind::ComponentRows: {
            if (staged.empty() || detail::subjectOf(staged.back().component->id) != kChunk.subject) {
                const auto kComponent = std::find_if(
                    projection.components.begin(), projection.components.end(), [&](const SnapshotComponent& each) {
                        return detail::subjectOf(each.id) == kChunk.subject;
                    });
                if (kComponent == projection.components.end()) {
                    return mismatch("the checkpoint holds a component the projection does not");
                }
                staged.push_back(StagedComponent{.component = &*kComponent, .places = {}, .values = {}});
            }
            StagedComponent& component = staged.back();
            const std::size_t kSize = component.component->size;
            for (std::uint64_t record = 0; record < kChunk.recordCount; ++record) {
                std::uint64_t place = 0;
                if (!in.u64(place) || place == 0 || place > kTotals.entities ||
                    (!component.places.empty() && place <= component.places.back())) {
                    return detail::malformed("component rows are not ordered by place, or name no entity");
                }
                component.places.push_back(place);
                component.values.resize(component.values.size() + kSize);
                std::byte* const kValue = component.values.data() + (component.values.size() - kSize);
                for (const SnapshotField& field : component.component->fields) {
                    RAWFRAME_TRY(readField(in, field, kValue, kTotals.entities, references));
                }
            }
            rows += kChunk.recordCount;
            break;
        }
        case ChunkKind::RandomStreams:
            if (kChunk.recordCount > limits.maximumRandomStreams) {
                return detail::fail(result::ErrorClass::ResourceExhausted,
                                    SnapshotError::LimitExceeded,
                                    "the checkpoint holds more random streams than the profile allows");
            }
            for (std::uint64_t record = 0; record < kChunk.recordCount; ++record) {
                StagedStream stream;
                std::uint32_t length = 0;
                std::span<const std::byte> text;
                std::uint64_t state = 0;
                std::uint64_t increment = 0;
                if (!in.u32(length) || !in.take(length, text)) {
                    return detail::malformed("a random stream's owner is short");
                }
                stream.owner.assign(reinterpret_cast<const char*>(text.data()), text.size());
                if (!in.u32(length) || !in.take(length, text) || !in.u64(state) || !in.u64(increment)) {
                    return detail::malformed("a random stream is short");
                }
                stream.name.assign(reinterpret_cast<const char*>(text.data()), text.size());
                if ((increment & 1U) == 0 ||
                    (!streams.empty() &&
                     std::pair{streams.back().owner, streams.back().name} >= std::pair{stream.owner, stream.name})) {
                    return detail::malformed("random streams are out of order, repeated, or have an even increment");
                }
                stream.state = world::Pcg32::fromWords(state, increment);
                streams.push_back(std::move(stream));
            }
            break;
        case ChunkKind::Queue: {
            std::span<const std::byte> read;
            static_cast<void>(in.take(kPayload.size(), read));
            RAWFRAME_TRY_ASSIGN(detail::ReadQueue queue, detail::readQueue(read));
            if (!queues.empty() && queues.back().declaration.name >= queue.declaration.name) {
                return detail::malformed("queues are out of order or repeated");
            }
            queues.push_back(std::move(queue));
            break;
        }
        case ChunkKind::Structure: {
            std::span<const std::byte> read;
            static_cast<void>(in.take(kPayload.size(), read));
            structureBytes.insert(structureBytes.end(), read.begin(), read.end());
            break;
        }
        case ChunkKind::State:
            // Read by its part, once the candidate is whole.
        case ChunkKind::ModSet: {
            // Read and compared before anything else.
            std::span<const std::byte> read;
            static_cast<void>(in.take(kPayload.size(), read));
            break;
        }
        case ChunkKind::Lifecycle: {
            std::span<const std::byte> read;
            static_cast<void>(in.take(kPayload.size(), read));
            RAWFRAME_TRY_ASSIGN(lifecycle, readLifecycle(read, projection, kTotals.entities, references));
            break;
        }
        case ChunkKind::WorldHeader:
        case ChunkKind::Manifest:
            break;
        }
        if (in.remaining() != 0) {
            return detail::malformed("a chunk's payload is longer than its records");
        }
    }
    if (directory != kTotals.entities || rows != kTotals.rows || references != kTotals.references ||
        decoded != kTotals.decodedBytes) {
        return detail::malformed("the totals in the header are not what the chunks hold");
    }

    // The projection's components in their stable order, and of a structure
    // that each table's rows are the rows the components have.
    std::vector<const SnapshotComponent*> ordered;
    std::optional<StagedStructure> structure;
    if (kGeneration >= 2) {
        for (const SnapshotComponent& component : projection.components) {
            ordered.push_back(&component);
        }
        std::ranges::sort(ordered, {}, &SnapshotComponent::id);
        RAWFRAME_TRY_ASSIGN(structure, readStructure(structureBytes, ordered.size(), kTotals.entities));
        std::uint64_t valued = 0;
        for (const StagedStructure::Table& table : structure->tables) {
            for (const std::uint32_t kComponent : table.components) {
                if (ordered[kComponent]->size == 0) {
                    continue;
                }
                const auto kStaged = std::ranges::find(staged, ordered[kComponent], &StagedComponent::component);
                if (!table.places.empty() &&
                    (kStaged == staged.end() || !std::ranges::all_of(table.places, [&](std::uint32_t place) {
                         return std::ranges::binary_search(kStaged->places, std::uint64_t{place});
                     }))) {
                    return detail::malformed("a table has an entity whose component has no row");
                }
                valued += table.places.size();
            }
        }
        if (valued != rows) {
            return detail::malformed("a component has a row whose entity's table is without it");
        }
    }

    // The candidate: empty, and with every projected component as projected.
    if (candidate.entityCount() != 0) {
        return detail::fail(
            result::ErrorClass::InvalidArgument, SnapshotError::InvalidCandidate, "a restore needs an empty World");
    }
    const auto kRuntimeOf =
        [&candidate](const SnapshotComponent& component) -> result::Result<schema::ComponentRuntimeId> {
        const auto kRuntime = candidate.registry().find(component.id);
        if (!kRuntime.has_value() || !candidate.registry().descriptor(*kRuntime).plainData ||
            candidate.registry().descriptor(*kRuntime).size != component.size) {
            return detail::fail(result::ErrorClass::InvalidArgument,
                                SnapshotError::InvalidCandidate,
                                "the candidate's registry does not have a projected component as projected");
        }
        return *kRuntime;
    };
    std::vector<schema::ComponentRuntimeId> runtimes;
    for (const StagedComponent& component : staged) {
        RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kRuntime, kRuntimeOf(*component.component));
        runtimes.push_back(kRuntime);
    }

    // Two passes: every entity first, so a reference can name any of them,
    // then every value with its references resolved.
    std::vector<world::EntityHandle> handles;
    handles.reserve(static_cast<std::size_t>(kTotals.entities));
    for (std::uint64_t place = 0; place < kTotals.entities; ++place) {
        if (structure.has_value()) {
            handles.push_back({slots[static_cast<std::size_t>(place)], candidate.firstGeneration()});
            continue;
        }
        RAWFRAME_TRY_ASSIGN(const world::EntityHandle kEntity, candidate.create());
        handles.push_back(kEntity);
    }
    for (std::size_t index = 0; index < staged.size(); ++index) {
        StagedComponent& component = staged[index];
        const std::size_t kSize = component.component->size;
        for (std::size_t row = 0; row < component.places.size(); ++row) {
            std::byte* const kValue = component.values.data() + (row * kSize);
            for (const SnapshotField& field : component.component->fields) {
                if (field.kind != FieldKind::Entity) {
                    continue;
                }
                std::uint64_t place = 0;
                std::memcpy(&place, kValue + field.offset, sizeof place);
                const world::EntityHandle kHandle =
                    place == 0 ? world::EntityHandle{} : handles[static_cast<std::size_t>(place - 1)];
                std::memcpy(kValue + field.offset, &kHandle, sizeof kHandle);
            }
            if (!structure.has_value()) {
                RAWFRAME_TRY(candidate.insertErased(
                    handles[static_cast<std::size_t>(component.places[row] - 1)], runtimes[index], kValue));
            }
        }
    }
    if (structure.has_value()) {
        world::WorldStructure made{.usedSlots = structure->usedSlots, .freeSlots = {}, .tables = {}};
        made.freeSlots = std::move(structure->freeSlots);
        for (const StagedStructure::Table& table : structure->tables) {
            world::TableStructure& held = made.tables.emplace_back();
            for (const std::uint32_t kComponent : table.components) {
                RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kRuntime, kRuntimeOf(*ordered[kComponent]));
                held.components.push_back(kRuntime);
            }
            std::ranges::sort(held.components);
            for (const std::uint32_t kPlace : table.places) {
                held.rows.push_back(slots[kPlace - 1]);
            }
        }
        const auto kValueOf = [&](schema::ComponentRuntimeId component, std::uint32_t slot) -> void* {
            const auto kIndex = static_cast<std::size_t>(std::ranges::find(runtimes, component) - runtimes.begin());
            StagedComponent& held = staged[kIndex];
            const auto kPlace = static_cast<std::uint64_t>(std::ranges::lower_bound(slots, slot) - slots.begin()) + 1;
            const auto kRow =
                static_cast<std::size_t>(std::ranges::lower_bound(held.places, kPlace) - held.places.begin());
            return held.values.data() + (kRow * held.component->size);
        };
        if (result::Status restored = candidate.restoreStructure(made, kValueOf); !restored.has_value()) {
            if (restored.error().code() != world::code(world::WorldError::InvalidStructure)) {
                return std::unexpected<result::Error>{std::move(restored).error()};
            }
            return detail::malformed("the structure is not one a World has");
        }
    }
    for (StagedStream& stream : streams) {
        candidate.restoreRandomStream(std::move(stream.owner), std::move(stream.name), stream.state);
    }
    // A queue the candidate declared must be the one the checkpoint holds.
    for (detail::ReadQueue& queue : queues) {
        world::MessageQueue* held = candidate.queues().find(queue.declaration.name);
        if (held == nullptr) {
            const auto kDeclared = candidate.queues().declare(queue.declaration);
            if (!kDeclared.has_value()) {
                return detail::malformed("a queue's declaration is not one a World takes");
            }
            held = candidate.queues().find(queue.declaration.name);
        } else if (held->declaration().valueBytes != queue.declaration.valueBytes ||
                   held->declaration().lasts != queue.declaration.lasts ||
                   held->declaration().holds != queue.declaration.holds ||
                   !std::ranges::is_permutation(held->declaration().readers, queue.declaration.readers)) {
            return detail::fail(result::ErrorClass::InvalidArgument,
                                SnapshotError::InvalidCandidate,
                                "the candidate declares a queue other than the checkpoint holds");
        }
        if (!held->restore(std::move(queue.messages), queue.nextSequence, std::move(queue.cursors)).has_value()) {
            return detail::malformed("a queue's messages or cursors are not consistent");
        }
    }
    // The lifecycle last, replacing whatever the values recorded on their
    // way in: places become the candidate's entities, components its own.
    if (lifecycle.has_value()) {
        const auto kHandleOf = [&](std::uint64_t place) {
            return place == 0 ? world::EntityHandle{} : handles[static_cast<std::size_t>(place - 1)];
        };
        const auto kWatched = [&](const SnapshotComponent* component) -> std::optional<schema::ComponentRuntimeId> {
            if (component == nullptr) {
                return std::nullopt;
            }
            return *candidate.registry().find(component->id);
        };
        std::vector<world::LifecycleReader> readers;
        for (StagedLifecycle::Reader& reader : lifecycle->readers) {
            world::LifecycleReader& made = readers.emplace_back(
                world::LifecycleReader{.identity = std::move(reader.identity), .cursor = reader.cursor, .watches = {}});
            for (const StagedLifecycle::Watch& watch : reader.watches) {
                made.watches.push_back(
                    world::LifecycleWatch{.kind = watch.kind, .component = kWatched(watch.component)});
            }
        }
        std::vector<world::LifecycleChange> changes;
        for (StagedLifecycle::Change& change : lifecycle->changes) {
            if (!change.value.empty()) {
                for (const SnapshotField& field : change.component->fields) {
                    if (field.kind != FieldKind::Entity) {
                        continue;
                    }
                    std::uint64_t place = 0;
                    std::memcpy(&place, change.value.data() + field.offset, sizeof place);
                    const world::EntityHandle kHandle = kHandleOf(place);
                    std::memcpy(change.value.data() + field.offset, &kHandle, sizeof kHandle);
                }
            }
            changes.push_back(world::LifecycleChange{.sequence = change.sequence,
                                                     .kind = change.kind,
                                                     .component = kWatched(change.component),
                                                     .entity = kHandleOf(change.place),
                                                     .value = std::move(change.value)});
        }
        if (!candidate.lifecycle()
                 .restore(std::move(readers), std::move(changes), lifecycle->nextSequence, lifecycle->dropped)
                 .has_value()) {
            return detail::malformed("a lifecycle's readers or changes are not consistent");
        }
    }
    // Each part's state, its chunks put together again.
    std::vector<std::string_view> leftAside;
    for (std::size_t index = 1; index + 1 < kChunks.size(); ++index) {
        const ChunkHeader& kFirst = kChunks[index];
        if (kFirst.kind != ChunkKind::State || kFirst.subject == kChunks[index - 1].subject) {
            continue;
        }
        const auto kPart = std::ranges::find_if(parts, [&kFirst](const StatePart* part) {
            return detail::subjectOf(part->partIdentity()) == kFirst.subject;
        });
        if (kPart == parts.end()) {
            continue;
        }
        std::vector<std::byte> bytes;
        for (std::size_t each = index;
             kChunks[each].kind == ChunkKind::State && kChunks[each].subject == kFirst.subject;
             ++each) {
            const std::span<const std::byte> kPayload = payloadOf(artifact, kChunks[each]);
            bytes.insert(bytes.end(), kPayload.begin(), kPayload.end());
        }
        PartReader reader{bytes, handles};
        RAWFRAME_TRY_ASSIGN(const bool kTaken, (*kPart)->restorePart(candidate, reader));
        if (!kTaken) {
            leftAside.push_back((*kPart)->partName());
        }
    }
    return CheckpointFacts{.tick = world::TickIndex{kHeader.tick},
                           .rate = world::TickRate{.ticks = static_cast<std::uint32_t>(kHeader.rateNumerator),
                                                   .seconds = static_cast<std::uint32_t>(kHeader.rateDenominator)},
                           .entities = static_cast<std::size_t>(kTotals.entities),
                           .rows = static_cast<std::size_t>(kTotals.rows),
                           .references = static_cast<std::size_t>(kTotals.references),
                           .digest = kFooter.digest,
                           .leftAside = std::move(leftAside)};
}

} // namespace rawframe::world_snapshot
