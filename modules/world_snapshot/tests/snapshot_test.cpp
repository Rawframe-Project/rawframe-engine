// World checkpoints: a round trip that restores every value, reference,
// random stream, queued message and lifecycle change and captures to the
// same bytes again; canonical NaNs; row
// groups; refusal of every damaged, foreign, or oversized artifact; and
// hostile artifacts with matching digests restored only as they capture;
// and a capture staged at the safe point and sealed after the World ran on;
// a state kept beside the World; both generations read; and a restored World
// that steps as the original does.

#include "generation1.h"
#include "rawframe/test/mutations.h"
#include "rawframe/test/test.h"
#include "rawframe/world_snapshot/checkpoint.h"
#include "rawframe/world_snapshot/errors.h"
#include "sample.h"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <vector>

using namespace rawframe;
using world_snapshot::FieldKind;
using world_snapshot::SnapshotError;
using namespace world_snapshot::testing;

namespace {

bool failedWith(const auto& outcome, SnapshotError error) {
    return !outcome.has_value() && outcome.error().code() == code(error);
}

} // namespace

RAWFRAME_TEST(ACheckpointRestoresEveryValueReferenceAndStream) {
    Sample sample;
    const auto kArtifact = world_snapshot::capture(sample.world, projection(), settings());
    RAWFRAME_EXPECT(kArtifact.has_value());
    if (!kArtifact.has_value()) {
        return;
    }
    world::World candidate{sample.schema};
    const auto kFacts = world_snapshot::restore(*kArtifact, projection(), kIdentity, {}, candidate);
    RAWFRAME_EXPECT(kFacts.has_value());
    if (!kFacts.has_value()) {
        return;
    }
    RAWFRAME_EXPECT(kFacts->tick.value == 1234 && kFacts->rate.ticks == 60 && kFacts->rate.seconds == 1);
    // The removed link's last value names an entity too.
    RAWFRAME_EXPECT(kFacts->entities == 6 && kFacts->rows == 8 && kFacts->references == 5);
    RAWFRAME_EXPECT(candidate.entityCount() == 6);

    // The restored entities are the originals in slot order.
    std::vector<world::EntityHandle> restored;
    for (const auto& archetype : candidate.archetypes()) {
        restored.insert(restored.end(), archetype->entities().begin(), archetype->entities().end());
    }
    std::sort(restored.begin(), restored.end());
    RAWFRAME_EXPECT(restored.size() == sample.live.size());
    const auto kBody = *sample.schema->key<Body>();
    const auto kLink = *sample.schema->key<Link>();
    for (std::size_t index = 0; index < restored.size() && index < sample.live.size(); ++index) {
        const Body* original = sample.world.get(sample.live[index], kBody);
        const Body* copy = candidate.get(restored[index], kBody);
        RAWFRAME_EXPECT((original == nullptr) == (copy == nullptr));
        if (original != nullptr && copy != nullptr) {
            RAWFRAME_EXPECT(std::bit_cast<std::uint32_t>(original->x) == std::bit_cast<std::uint32_t>(copy->x));
            RAWFRAME_EXPECT(std::signbit(copy->y) && copy->mass == 1e300 && copy->awake == original->awake);
            RAWFRAME_EXPECT(copy->kind == original->kind && copy->score == original->score);
        }
    }
    // References point at the restored entities; the one to a destroyed
    // entity is the null entity.
    const Link* first = candidate.get(restored[0], kLink);
    const Link* sixth = candidate.get(restored[5], kLink);
    const Link* fourth = candidate.get(restored[3], kLink);
    RAWFRAME_EXPECT(first != nullptr && first->target == restored[5] && first->other == restored[0]);
    RAWFRAME_EXPECT(sixth != nullptr && sixth->target == restored[0] && sixth->other.isNull());
    RAWFRAME_EXPECT(fourth != nullptr && fourth->target.isNull() && fourth->other == restored[2]);
    RAWFRAME_EXPECT(candidate.randomStreams() == sample.world.randomStreams());
    // Every queue as it was: its declaration, messages, cursors, and next
    // place.
    RAWFRAME_EXPECT(candidate.queues().all().size() == 2);
    for (const auto& [kName, kQueue] : sample.world.queues().all()) {
        const world::MessageQueue* copy = candidate.queues().find(kName);
        RAWFRAME_EXPECT(copy != nullptr);
        if (copy != nullptr) {
            RAWFRAME_EXPECT(std::ranges::equal(copy->messages(), kQueue.messages()) &&
                            copy->cursors() == kQueue.cursors() && copy->nextSequence() == kQueue.nextSequence() &&
                            copy->declaration().holds == kQueue.declaration().holds);
        }
    }
    RAWFRAME_EXPECT(candidate.queues().find("test.hits")->unread("test.score").size() == 1);
    // The lifecycle as it was: the readers, their cursors and watches, and
    // every change, its entities the restored ones or null for the gone.
    const world::Lifecycle& kBefore = sample.world.lifecycle();
    const world::Lifecycle& kAfter = candidate.lifecycle();
    RAWFRAME_EXPECT(kAfter.readers().size() == 2 && kAfter.nextSequence() == kBefore.nextSequence() &&
                    kAfter.dropped() == kBefore.dropped() &&
                    kAfter.unread("test.spawn").size() == kBefore.unread("test.spawn").size());
    for (const world::LifecycleReader& reader : kBefore.readers()) {
        const world::LifecycleReader* const kCopy = kAfter.reader(reader.identity);
        RAWFRAME_EXPECT(kCopy != nullptr && kCopy->cursor == reader.cursor && kCopy->watches == reader.watches);
    }
    const auto kChanges = kAfter.unread("test.cleanup");
    RAWFRAME_EXPECT(kChanges.size() == kBefore.unread("test.cleanup").size() && kChanges.size() == 9);
    if (kChanges.size() == 9) {
        // The two entities destroyed first, five bodies added, then the gone
        // entity's link and the gone entity itself.
        RAWFRAME_EXPECT(kChanges[0].kind == world::LifecycleKind::Destroyed && kChanges[0].entity.isNull() &&
                        kChanges[1].kind == world::LifecycleKind::Destroyed);
        for (std::size_t index = 2; index < 7; ++index) {
            RAWFRAME_EXPECT(kChanges[index].kind == world::LifecycleKind::Added &&
                            std::ranges::contains(restored, kChanges[index].entity));
        }
        Link last{};
        RAWFRAME_EXPECT(kChanges[7].kind == world::LifecycleKind::Removed && kChanges[7].entity.isNull() &&
                        kChanges[7].value.size() == sizeof last);
        if (kChanges[7].value.size() == sizeof last) {
            std::memcpy(&last, kChanges[7].value.data(), sizeof last);
            RAWFRAME_EXPECT(last.target == restored[0] && last.other.isNull() && last.strength == 4);
        }
        RAWFRAME_EXPECT(kChanges[8].kind == world::LifecycleKind::Destroyed && kChanges[8].entity.isNull());
        for (std::size_t index = 0; index < kChanges.size(); ++index) {
            RAWFRAME_EXPECT(kChanges[index].sequence == kBefore.unread("test.cleanup")[index].sequence);
        }
    }

    // The restored World captures to the same bytes: the artifact is a
    // function of the state, not of how the World came to hold it.
    const auto kAgain = world_snapshot::capture(candidate, projection(), settings());
    RAWFRAME_EXPECT(kAgain.has_value() && *kAgain == *kArtifact);
}

RAWFRAME_TEST(AStateIsKeptBesideTheWorld) {
    Sample sample;
    Notes notes;
    // The second is destroyed since it was noted, and keeps its turn.
    notes.known = {sample.live[0], sample.live[2], sample.live[4]};
    notes.link = {.target = sample.live[5], .other = sample.live[2], .strength = 7};
    notes.rest.assign(5000, std::byte{0x5A});
    RAWFRAME_EXPECT(sample.world.destroy(sample.live[2]).has_value());
    const world_snapshot::SnapshotLimits kSmall{.maximumChunkBytes = 2048};
    world_snapshot::StatePart* const kPart = &notes;
    auto with = settings(kSmall);
    with.parts = std::span{&kPart, 1};
    const auto kArtifact = world_snapshot::capture(sample.world, projection(), with);
    RAWFRAME_EXPECT(kArtifact.has_value());
    if (!kArtifact.has_value()) {
        return;
    }
    world::World candidate{sample.schema};
    Notes again;
    world_snapshot::StatePart* const kAgain = &again;
    const auto kFacts =
        world_snapshot::restore(*kArtifact, projection(), kIdentity, kSmall, candidate, std::span{&kAgain, 1});
    RAWFRAME_EXPECT(kFacts.has_value() && kFacts->leftAside.empty() && again.rest == notes.rest);
    RAWFRAME_EXPECT(again.known.size() == 3 && candidate.alive(again.known[0]) && !again.known[1].isNull() &&
                    !candidate.alive(again.known[1]) && candidate.alive(again.known[2]) &&
                    again.known[0] < again.known[1] && again.known[1] < again.known[2]);
    RAWFRAME_EXPECT(candidate.alive(again.link.target) && again.link.other.isNull() && again.link.strength == 7);
    with.parts = std::span{&kAgain, 1};
    RAWFRAME_EXPECT(*world_snapshot::capture(candidate, projection(), with) == *kArtifact);
    // Of another version it is left aside, and said so; the World is whole
    // all the same. One no one here knows is passed over.
    world::World other{sample.schema};
    again.version = 2;
    const auto kAside =
        world_snapshot::restore(*kArtifact, projection(), kIdentity, kSmall, other, std::span{&kAgain, 1});
    RAWFRAME_EXPECT(kAside.has_value() && kAside->leftAside == std::vector<std::string_view>{"test.notes"} &&
                    other.entityCount() == candidate.entityCount());
    world::World alone{sample.schema};
    RAWFRAME_EXPECT(world_snapshot::restore(*kArtifact, projection(), kIdentity, kSmall, alone).has_value());
    // One that does not fit leaves the World's checkpoint as it is without.
    notes.rest.resize(world_snapshot::kMaximumStagedBytes);
    with.parts = std::span{&kPart, 1};
    with.limits = {};
    auto staged = world_snapshot::stage(sample.world, projection(), with);
    RAWFRAME_EXPECT(staged.has_value() && staged->leftOut() == std::vector<std::string_view>{"test.notes"});
    RAWFRAME_EXPECT(world_snapshot::seal(std::move(*staged))->bytes ==
                    *world_snapshot::capture(sample.world, projection(), settings()));
}

RAWFRAME_TEST(BothGenerationsAreRead) {
    const Sample kSample;
    const std::vector<std::byte> kArtifact = *world_snapshot::capture(kSample.world, projection(), settings());
    const auto kGolden = [](std::span<const std::byte> bytes) {
        std::uint64_t word = 0;
        for (const std::byte kByte : base::sha256(bytes)) {
            word = (word << 8U) | std::to_integer<std::uint64_t>(kByte);
        }
        return word;
    };
    RAWFRAME_EXPECT(kGolden(kArtifact) == 0x5ea40d471b371c7bULL);
    // The first generation's entities are all there, numbered from the first
    // slot on; captured again they are a checkpoint of this one.
    std::vector<std::byte> first;
    for (std::size_t at = 0; at < kFirstGenerationArtifact.size(); at += 2) {
        std::uint8_t byte = 0;
        std::from_chars(kFirstGenerationArtifact.data() + at, kFirstGenerationArtifact.data() + at + 2, byte, 16);
        first.push_back(std::byte{byte});
    }
    RAWFRAME_EXPECT(kGolden(first) == 0x29305ee18e82215dULL);
    world::World candidate{kSample.schema};
    const auto kFacts = world_snapshot::restore(first, projection(), kIdentity, {}, candidate);
    RAWFRAME_EXPECT(kFacts.has_value() && kFacts->entities == 6 && kFacts->rows == 8 && kFacts->references == 5 &&
                    candidate.usedSlots() == 6 && candidate.freeSlots().empty());
    RAWFRAME_EXPECT(kFacts.has_value() && world_snapshot::capture(candidate, projection(), settings()).has_value());
}

RAWFRAME_TEST(ARestoredWorldStepsAsTheOriginal) {
    // What a tick does hangs on the order the entities are walked in and on
    // the slot the next one gets: it counts them as it goes, destroys some,
    // makes others, which link to the one walked before, and gives and takes
    // components, so tables are made and emptied on the way.
    const auto kSchema = registry();
    const auto kBody = *kSchema->key<Body>();
    const auto kLink = *kSchema->key<Link>();
    const auto kStep = [&](world::World& world, std::uint64_t tick) {
        std::vector<world::EntityHandle> walked;
        for (const auto& archetype : world.archetypes()) {
            walked.insert(walked.end(), archetype->entities().begin(), archetype->entities().end());
        }
        std::uint64_t turn = tick;
        world::EntityHandle before;
        for (const world::EntityHandle kEach : walked) {
            turn = (turn * 6364136223846793005ULL) + kEach.slot + 1442695040888963407ULL;
            if (Body* const kHeld = world.get(kEach, kBody); kHeld != nullptr) {
                kHeld->score = static_cast<std::int64_t>(turn >> 1U);
            }
            const std::uint64_t kChance = turn >> 58U;
            if (kChance < 4) {
                must(world.destroy(kEach).has_value());
                continue;
            }
            if (kChance < 8) {
                must(world.insert(kEach, kLink, Link{.target = before, .other = kEach, .strength = 1}).has_value());
            } else if (kChance < 11) {
                must(world.remove(kEach, kLink).has_value());
            } else if (kChance < 13) {
                must(world.remove(kEach, kBody).has_value());
            }
            before = kEach;
        }
        while (world.entityCount() < 60 + (tick % 7)) {
            const world::EntityHandle kMade = *world.create();
            must(world.insert(kMade, kBody, Body{.score = static_cast<std::int64_t>(kMade.slot)}).has_value());
        }
    };
    world::World original{kSchema};
    for (std::uint64_t tick = 0; tick < 300; ++tick) {
        kStep(original, tick);
    }
    must(original
             .destroy(original.archetypes().back()->entities().empty() ? original.archetypes()[1]->entity(0)
                                                                       : original.archetypes().back()->entity(0))
             .has_value());
    const auto kArtifact = world_snapshot::capture(original, projection(), settings());
    world::World restored{kSchema};
    RAWFRAME_EXPECT(kArtifact.has_value() && original.freeSlots().size() > 1 &&
                    world_snapshot::restore(*kArtifact, projection(), kIdentity, {}, restored).has_value());
    std::uint64_t parted = 0;
    for (std::uint64_t tick = 300; tick < 2300 && parted == 0; ++tick) {
        kStep(original, tick);
        kStep(restored, tick);
        const auto kOriginal = world_snapshot::capture(original, projection(), settings());
        const auto kRestored = world_snapshot::capture(restored, projection(), settings());
        parted = kOriginal.has_value() && kRestored.has_value() && *kOriginal == *kRestored ? 0 : tick;
    }
    RAWFRAME_EXPECT(parted == 0);
}

RAWFRAME_TEST(AStagedCaptureSealsAsTheWorldWasWhenStaged) {
    // Only staging reads the World; what is sealed after the World has
    // run on is the artifact of the World as it was staged, with its
    // SnapshotDigest.
    Sample sample;
    const auto kBefore = world_snapshot::capture(sample.world, projection(), settings());
    auto staged = world_snapshot::stage(sample.world, projection(), settings());
    RAWFRAME_EXPECT(kBefore.has_value() && staged.has_value() && staged->heldBytes() > 0);
    if (!kBefore.has_value() || !staged.has_value()) {
        return;
    }
    const auto kBody = *sample.schema->key<Body>();
    sample.world.get(sample.live[0], kBody)->score = 99;
    RAWFRAME_EXPECT(sample.world.destroy(sample.live[1]).has_value());
    const auto kSealed = world_snapshot::seal(std::move(*staged));
    RAWFRAME_EXPECT(kSealed.has_value() && kSealed->bytes == *kBefore);
    RAWFRAME_EXPECT(kSealed.has_value() &&
                    kSealed->digest == base::sha256(std::span{kSealed->bytes}.first(kSealed->bytes.size() - 128)));
    const auto kAfter = world_snapshot::capture(sample.world, projection(), settings());
    RAWFRAME_EXPECT(kAfter.has_value() && *kAfter != *kBefore);
    RAWFRAME_EXPECT(
        failedWith(world_snapshot::seal(world_snapshot::StagedCheckpoint{}), SnapshotError::InvalidCandidate));
}

RAWFRAME_TEST(NaNsAreWrittenOneWay) {
    Sample sample;
    const auto kBody = *sample.schema->key<Body>();
    Body* body = sample.world.get(sample.live[0], kBody);
    body->x = std::bit_cast<float>(0x7FA0'0001U);
    body->mass = std::bit_cast<double>(0xFFF0'0000'0000'0042ULL);
    const auto kArtifact = world_snapshot::capture(sample.world, projection(), settings());
    world::World candidate{sample.schema};
    RAWFRAME_EXPECT(kArtifact.has_value() &&
                    world_snapshot::restore(*kArtifact, projection(), kIdentity, {}, candidate).has_value());
    std::vector<world::EntityHandle> restored;
    for (const auto& archetype : candidate.archetypes()) {
        restored.insert(restored.end(), archetype->entities().begin(), archetype->entities().end());
    }
    std::sort(restored.begin(), restored.end());
    const Body* copy = restored.empty() ? nullptr : candidate.get(restored[0], kBody);
    RAWFRAME_EXPECT(copy != nullptr && std::bit_cast<std::uint32_t>(copy->x) == 0x7FC0'0000U &&
                    std::bit_cast<std::uint64_t>(copy->mass) == 0x7FF8'0000'0000'0000ULL);
}

RAWFRAME_TEST(RowGroupsFollowTheProfile) {
    Sample sample;
    const world_snapshot::SnapshotLimits kSmall{.rowsPerChunk = 2};
    const auto kGrouped = world_snapshot::capture(sample.world, projection(), settings(kSmall));
    const auto kWhole = world_snapshot::capture(sample.world, projection(), settings());
    RAWFRAME_EXPECT(kGrouped.has_value() && kWhole.has_value() && kGrouped->size() > kWhole->size());
    world::World candidate{sample.schema};
    RAWFRAME_EXPECT(world_snapshot::restore(*kGrouped, projection(), kIdentity, kSmall, candidate).has_value());
    // Another profile is another artifact, and says so.
    world::World other{sample.schema};
    RAWFRAME_EXPECT(
        failedWith(world_snapshot::restore(*kGrouped, projection(), kIdentity, {}, other), SnapshotError::Mismatch));
}

RAWFRAME_TEST(ChunksAreHeldToTheProfile) {
    // The chunk ceilings: a component's rows wider than the
    // chunk allows split into groups that fit; too many chunks are refused
    // on capture, and on restore before anything is decoded.
    Sample sample{false};
    // A body row is 35 bytes, so two to a chunk of 80; the random streams'
    // chunk still fits. A queue or a lifecycle is a chunk whole, so this World
    // has neither.
    const world_snapshot::SnapshotLimits kNarrow{.maximumChunkBytes = 80};
    RAWFRAME_EXPECT(world_snapshot::rowGroup(projection().components[0], kNarrow) == 2);
    const auto kNarrowed = world_snapshot::capture(sample.world, projection(), settings(kNarrow));
    RAWFRAME_EXPECT(kNarrowed.has_value());
    world::World candidate{sample.schema};
    RAWFRAME_EXPECT(kNarrowed.has_value() &&
                    world_snapshot::restore(*kNarrowed, projection(), kIdentity, kNarrow, candidate).has_value());
    const world_snapshot::SnapshotLimits kFew{.maximumChunks = 3};
    RAWFRAME_EXPECT(
        failedWith(world_snapshot::capture(sample.world, projection(), settings(kFew)), SnapshotError::LimitExceeded));
    const auto kWhole = world_snapshot::capture(sample.world, projection(), settings());
    world::World other{sample.schema};
    RAWFRAME_EXPECT(kWhole.has_value() &&
                    failedWith(world_snapshot::restore(*kWhole, projection(), kIdentity, kFew, other),
                               SnapshotError::LimitExceeded));
}

RAWFRAME_TEST(EveryDamagedArtifactIsRefused) {
    Sample sample;
    const auto kArtifact = world_snapshot::capture(sample.world, projection(), settings());
    RAWFRAME_EXPECT(kArtifact.has_value());
    if (!kArtifact.has_value()) {
        return;
    }
    // Any one bit wrong anywhere, and any length short of the whole.
    std::size_t accepted = 0;
    for (std::size_t index = 0; index < kArtifact->size(); ++index) {
        std::vector<std::byte> damaged = *kArtifact;
        damaged[index] ^= std::byte{0x10};
        world::World candidate{sample.schema};
        accepted += world_snapshot::restore(damaged, projection(), kIdentity, {}, candidate).has_value() ? 1 : 0;
    }
    for (std::size_t length = 0; length < kArtifact->size(); length += 7) {
        world::World candidate{sample.schema};
        accepted += world_snapshot::restore(std::span{*kArtifact}.first(length), projection(), kIdentity, {}, candidate)
                            .has_value()
                        ? 1
                        : 0;
    }
    RAWFRAME_EXPECT(accepted == 0);

    world::World candidate{sample.schema};
    RAWFRAME_EXPECT(
        failedWith(world_snapshot::restore(
                       std::span{*kArtifact}.first(kArtifact->size() - 1), projection(), kIdentity, {}, candidate),
                   SnapshotError::Incomplete));
    std::vector<std::byte> payload = *kArtifact;
    payload[32 + 96] ^= std::byte{1};
    RAWFRAME_EXPECT(failedWith(world_snapshot::restore(payload, projection(), kIdentity, {}, candidate),
                               SnapshotError::DigestMismatch));
}

RAWFRAME_TEST(HostileArtifactsWithMatchingDigestsRestoreOnlyAsTheyCapture) {
    Sample sample;
    const world_snapshot::SnapshotLimits kSmall{.rowsPerChunk = 2};
    test::Mutations mutations;
    std::size_t accepted = 0;
    std::size_t refused = 0;
    // Whole chunks without mods, and row groups of two with mods recorded.
    const std::array<std::pair<world_snapshot::SnapshotLimits, world_snapshot::CheckpointIdentity>, 2> kRuns = {
        std::pair{world_snapshot::SnapshotLimits{}, kIdentity}, std::pair{kSmall, modded()}};
    for (const auto& [limits, identity] : kRuns) {
        world_snapshot::CaptureSettings captured = settings(limits);
        captured.identity = identity;
        const auto kArtifact = world_snapshot::capture(sample.world, projection(), captured);
        RAWFRAME_EXPECT(kArtifact.has_value());
        if (!kArtifact.has_value()) {
            return;
        }
        // Resealing an undamaged artifact changes nothing.
        RAWFRAME_EXPECT(resealed(*kArtifact, *kArtifact) == *kArtifact);
        for (int round = 0; round < 3000; ++round) {
            // One to four bytes replaced in place, so the layout holds and
            // the digests can be made to match.
            std::vector<std::byte> damaged = *kArtifact;
            const auto kEdits = 1 + mutations.next() % 4;
            for (std::uint64_t edit = 0; edit < kEdits; ++edit) {
                damaged[static_cast<std::size_t>(mutations.next() % (damaged.size() - 128))] =
                    static_cast<std::byte>(mutations.next() & 0xFFU);
            }
            damaged = resealed(std::move(damaged), *kArtifact);
            world::World candidate{sample.schema};
            const auto kRestored = world_snapshot::restore(damaged, projection(), identity, limits, candidate);
            if (!kRestored.has_value()) {
                ++refused;
                continue;
            }
            // What is accepted is read exactly: the World it made captures
            // to the same bytes.
            ++accepted;
            const auto kAgain = world_snapshot::capture(
                candidate,
                projection(),
                world_snapshot::CaptureSettings{
                    .tick = kRestored->tick, .rate = kRestored->rate, .identity = identity, .limits = limits});
            RAWFRAME_EXPECT(kAgain.has_value() && *kAgain == damaged);
        }
    }
    // Most damage is refused by structure alone.
    RAWFRAME_EXPECT(refused > accepted);
}

RAWFRAME_TEST(ForeignArtifactsAndBadCandidatesAreRefused) {
    Sample sample;
    const auto kArtifact = world_snapshot::capture(sample.world, projection(), settings());
    RAWFRAME_EXPECT(kArtifact.has_value());
    if (!kArtifact.has_value()) {
        return;
    }
    world::World candidate{sample.schema};
    RAWFRAME_EXPECT(
        failedWith(world_snapshot::restore(*kArtifact, projection(), {}, {}, candidate), SnapshotError::Mismatch));
    auto narrower = projection();
    narrower.components[1].fields.pop_back();
    RAWFRAME_EXPECT(
        failedWith(world_snapshot::restore(*kArtifact, narrower, kIdentity, {}, candidate), SnapshotError::Mismatch));
    // Only an empty World is a candidate.
    RAWFRAME_EXPECT(candidate.create().has_value());
    RAWFRAME_EXPECT(failedWith(world_snapshot::restore(*kArtifact, projection(), kIdentity, {}, candidate),
                               SnapshotError::InvalidCandidate));
    // A projection that does not fit the World is refused before anything.
    auto oversized = projection();
    oversized.components[0].size += 8;
    RAWFRAME_EXPECT(
        failedWith(world_snapshot::capture(sample.world, oversized, settings()), SnapshotError::InvalidCandidate));
    auto overlapping = projection();
    overlapping.components[0].fields.push_back({offsetof(Body, x) + 2, FieldKind::U16});
    RAWFRAME_EXPECT(
        failedWith(world_snapshot::capture(sample.world, overlapping, settings()), SnapshotError::InvalidCandidate));
    // Limits hold both ways.
    RAWFRAME_EXPECT(failedWith(world_snapshot::capture(sample.world, projection(), settings({.maximumEntities = 5})),
                               SnapshotError::LimitExceeded));
    world::World small{sample.schema};
    RAWFRAME_EXPECT(
        failedWith(world_snapshot::restore(*kArtifact, projection(), kIdentity, {.maximumArtifactBytes = 64}, small),
                   SnapshotError::LimitExceeded));
}

RAWFRAME_TEST(ACheckpointKnowsTheModsItRanWith) {
    Sample sample;
    world_snapshot::CaptureSettings captured = settings();
    captured.identity = modded();
    const auto kArtifact = world_snapshot::capture(sample.world, projection(), captured);
    RAWFRAME_EXPECT(kArtifact.has_value());
    if (!kArtifact.has_value()) {
        return;
    }
    world::World same{sample.schema};
    RAWFRAME_EXPECT(world_snapshot::restore(*kArtifact, projection(), modded(), {}, same).has_value());
    // Another mod set, even with the same schema, is its own refusal naming
    // what changed.
    world_snapshot::CheckpointIdentity other = modded();
    other.mods[0].version = "1.1.0";
    other.mods.erase(other.mods.begin() + 1);
    other.mods.push_back({.subject = "fan/timers", .version = "0.1.0"});
    world::World candidate{sample.schema};
    const auto kRefused = world_snapshot::restore(*kArtifact, projection(), other, {}, candidate);
    RAWFRAME_EXPECT(failedWith(kRefused, SnapshotError::ModSetChanged));
    if (!kRefused.has_value()) {
        std::string context;
        for (const result::ContextField& field : kRefused.error().context()) {
            context += std::string{field.key} + "=" + std::string{field.value} + ";";
        }
        RAWFRAME_EXPECT(context == "added=fan/timers@0.1.0;removed=fan/sting@0.2.0;changed=fan/horde@1.0.0>1.1.0;");
    }
    // No mods then, some now; and a checkpoint without mods keeps its bytes.
    world::World unmodded{sample.schema};
    RAWFRAME_EXPECT(failedWith(world_snapshot::restore(*kArtifact, projection(), kIdentity, {}, unmodded),
                               SnapshotError::ModSetChanged));
    const auto kPlain = world_snapshot::capture(sample.world, projection(), settings());
    RAWFRAME_EXPECT(kPlain.has_value() && kPlain->size() < kArtifact->size());
    // Capture records only a set in subject order, each once and bounded.
    for (const std::vector<world_snapshot::CheckpointMod>& kBad :
         {std::vector<world_snapshot::CheckpointMod>{{"fan/sting", "1"}, {"fan/horde", "1"}},
          std::vector<world_snapshot::CheckpointMod>{{"fan/horde", "1"}, {"fan/horde", "2"}},
          std::vector<world_snapshot::CheckpointMod>{{"fan/horde", ""}},
          std::vector<world_snapshot::CheckpointMod>{{std::string(257, 'a'), "1"}}}) {
        world_snapshot::CaptureSettings bad = settings();
        bad.identity.mods = kBad;
        RAWFRAME_EXPECT(
            failedWith(world_snapshot::capture(sample.world, projection(), bad), SnapshotError::InvalidCandidate));
    }
}
