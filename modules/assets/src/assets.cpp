#include "rawframe/assets/assets.h"

#include "rawframe/assets/errors.h"
#include "rawframe/content/errors.h"
#include "rawframe/execution/errors.h"
#include "rawframe/execution/operation.h"

#include <algorithm>
#include <span>
#include <utility>

namespace rawframe::assets {

namespace {

std::unexpected<result::Error> refuse(AssetError error, result::ErrorClass errorClass, std::string_view why) {
    return std::unexpected<result::Error>{result::fail(errorClass, kAssetsDomain, code(error), why).error()};
}

result::Error failureOf(AssetError error, result::ErrorClass errorClass, std::string_view why) {
    return refuse(error, errorClass, why).error();
}

/// Whether an executor refused work only for want of room: it takes it once
/// it has some.
bool full(const result::Error& refused) noexcept {
    return refused.errorClass() == result::ErrorClass::ResourceExhausted &&
           (refused.domain() == execution::kExecutionDomain ||
            (refused.domain() == content::kContentDomain &&
             refused.code() == content::code(content::ContentError::QuotaExhausted)));
}

/// One asset's slot: a resource at one revision, while it is used.
struct Entry {
    bool used = false;
    std::uint32_t generation = 0;
    content::ResourceId id;
    content::ContentDigest revision;
    Residency residency = Residency::Absent;
    std::uint32_t interest = 0;
    /// Its read or its decode still to start, where the executor had no room
    /// for it: tried again each update.
    std::optional<content::PinnedResourceRef> unread;
    std::optional<content::VerifiedContent> undecoded;
    std::optional<execution::AsyncHandle<content::VerifiedContent>> reading;
    std::optional<execution::AsyncHandle<DecodedForm>> decoding;
    DecodedForm form;
    /// Sticky for this resource and revision.
    std::optional<result::Error> failure;
    /// The last tick the form was read through a handle.
    mutable std::uint64_t lastUse = 0;
    /// Why handles to this slot's earlier uses are stale.
    AssetError stale = AssetError::Evicted;
    /// A reload's candidate for the live entry at `replaces` in its use
    /// `replacesGeneration`: held apart from interest until publication.
    bool candidate = false;
    std::uint32_t replaces = 0;
    std::uint32_t replacesGeneration = 0;
};

struct Requester {
    bool used = false;
    std::uint32_t generation = 0;
    std::uint32_t entry = 0;
    /// The entry's use it counts in; its interest is only ever counted once.
    std::uint32_t entryGeneration = 0;
    bool interested = false;
    std::optional<execution::MonotonicInstant> deadline;
    /// A failure of its own (its deadline), apart from the load's.
    std::optional<result::Error> failure;
};

} // namespace

struct AssetSet::State {
    State(content::ContentStore& contentStore,
          execution::Executor& cpu,
          execution::OwnerId owner,
          execution::CancellationScope& parent,
          const execution::MonotonicSource& source,
          const AssetSettings& chosen)
        : store(&contentStore), clock(&source), settings(chosen), entries(chosen.maximumAssets),
          requesters(chosen.maximumRequesters), operations(execution::OperationScope::create(cpu, owner, parent)) {
    }

    content::ContentStore* store;
    const execution::MonotonicSource* clock;
    AssetSettings settings;
    std::vector<Entry> entries;
    std::vector<Requester> requesters;
    /// One past the highest slot of each ever taken: a set has room for
    /// thousands and holds a few, and its passes walked every free slot
    /// each update, a client's largest cost a frame after its scene's.
    std::size_t entriesEnd = 0;
    std::size_t requestersEnd = 0;

    [[nodiscard]] std::span<Entry> taken() noexcept {
        return std::span{entries}.first(entriesEnd);
    }
    [[nodiscard]] std::span<const Entry> taken() const noexcept {
        return std::span{entries}.first(entriesEnd);
    }
    [[nodiscard]] std::span<Requester> takenRequesters() noexcept {
        return std::span{requesters}.first(requestersEnd);
    }
    AssetStatistics statistics;
    bool closed = false;
    result::Result<execution::OperationScope> operations;
    /// The catalog generation what is live was reconciled against.
    std::uint64_t reconciled = 0;
    std::vector<ReloadEvent> events;

    [[nodiscard]] const Requester* requesterOf(RequesterId id) const noexcept {
        if (id.slot >= requesters.size()) {
            return nullptr;
        }
        const Requester& requester = requesters[id.slot];
        return requester.used && requester.generation == id.generation ? &requester : nullptr;
    }

    [[nodiscard]] Requester* requesterOf(RequesterId id) noexcept {
        return const_cast<Requester*>(std::as_const(*this).requesterOf(id));
    }

    /// Frees a slot for another use; handles to this one fail with `why`.
    void retire(Entry& entry, AssetError why) noexcept {
        if (entry.residency == Residency::Resident || entry.residency == Residency::Evictable ||
            entry.residency == Residency::Retiring) {
            statistics.residentBytes -= entry.form.bytes;
        }
        entry.candidate = false;
        entry.residency = Residency::Absent;
        entry.form = {};
        entry.unread.reset();
        entry.undecoded.reset();
        entry.reading.reset();
        entry.decoding.reset();
        entry.failure.reset();
        entry.used = false;
        entry.stale = why;
        ++entry.generation;
    }

    /// One requester's interest gone.
    void drop(Requester& requester) noexcept {
        Entry& entry = entries[requester.entry];
        const bool kCounted = requester.interested && entry.generation == requester.entryGeneration;
        requester.used = false;
        requester.interested = false;
        requester.failure.reset();
        if (kCounted && entry.interest > 0 && --entry.interest == 0) {
            if (entry.residency == Residency::Resident) {
                entry.residency = Residency::Evictable;
            }
            // A failed load no one wants is forgotten with its failure; one
            // still loading finishes and is discarded (update). A reload's
            // candidate waits for its publication either way.
            if (entry.residency == Residency::Absent && entry.failure.has_value() && !entry.candidate) {
                retire(entry, AssetError::Evicted);
            }
        }
    }

    /// The evictable form to go first: lowest retention class (there is one
    /// class so far), then least recently used, then lowest slot.
    [[nodiscard]] Entry* nextEviction() noexcept {
        Entry* chosen = nullptr;
        for (Entry& entry : taken()) {
            if (entry.used && entry.residency == Residency::Evictable &&
                (chosen == nullptr || entry.lastUse < chosen->lastUse)) {
                chosen = &entry;
            }
        }
        return chosen;
    }

    result::Result<RequesterId> request(const content::ContentDescriptor& descriptor, const RequestOptions& options) {
        if (closed) {
            return refuse(AssetError::ScopeClosed, result::ErrorClass::FailedPrecondition, "the set is closed");
        }
        const auto kFreeRequester = std::ranges::find(requesters, false, &Requester::used);
        if (kFreeRequester == requesters.end()) {
            return refuse(AssetError::LimitExceeded, result::ErrorClass::ResourceExhausted, "every requester in use");
        }
        // The same resource at the same revision shares its load.
        auto found = std::ranges::find_if(entries.begin(),
                                          entries.begin() + static_cast<std::ptrdiff_t>(entriesEnd),
                                          [&descriptor](const Entry& entry) {
                                              return entry.used && entry.id == descriptor.id &&
                                                     content::sameDigest(entry.revision, descriptor.digest);
                                          });
        if (found != entries.begin() + static_cast<std::ptrdiff_t>(entriesEnd)) {
            ++statistics.coalesced;
        } else {
            RAWFRAME_TRY_ASSIGN(Entry * started, startLoad(descriptor));
            found = entries.begin() + (started - entries.data());
        }
        Entry& entry = *found;
        ++entry.interest;
        if (entry.residency == Residency::Evictable) {
            entry.residency = Residency::Resident;
        }
        Requester& requester = *kFreeRequester;
        requester.used = true;
        requestersEnd = std::max(requestersEnd, static_cast<std::size_t>(kFreeRequester - requesters.begin()) + 1);
        ++requester.generation;
        requester.entry = static_cast<std::uint32_t>(found - entries.begin());
        requester.entryGeneration = entry.generation;
        requester.interested = true;
        requester.deadline = options.deadline;
        requester.failure.reset();
        return RequesterId{.slot = static_cast<std::uint32_t>(kFreeRequester - requesters.begin()),
                           .generation = requester.generation};
    }

    /// The loads being read or decoded, counted anew each update.
    std::size_t underway = 0;

    void countUnderway() noexcept {
        underway =
            static_cast<std::size_t>(std::ranges::count_if(std::span{entries}.first(entriesEnd), [](const Entry& each) {
                return each.used &&
                       (each.reading.has_value() || each.undecoded.has_value() || each.decoding.has_value());
            }));
    }

    /// Starts reading `descriptor` into a free slot, or has it wait there for
    /// room to be read in.
    result::Result<Entry*> startLoad(const content::ContentDescriptor& descriptor) {
        const auto kFree = std::ranges::find(entries, false, &Entry::used);
        if (kFree == entries.end()) {
            return refuse(AssetError::LimitExceeded, result::ErrorClass::ResourceExhausted, "every asset in use");
        }
        const content::PinnedResourceRef kPinned{.resource = {.id = descriptor.id, .type = descriptor.type},
                                                 .digest = descriptor.digest};
        std::optional<execution::AsyncHandle<content::VerifiedContent>> started;
        if (underway < settings.maximumUnderway) {
            auto reading = store->read(kPinned);
            if (reading.has_value()) {
                started.emplace(std::move(*reading));
                ++underway;
            } else if (!full(reading.error())) {
                return std::unexpected<result::Error>{std::move(reading).error()};
            }
        }
        kFree->used = true;
        entriesEnd = std::max(entriesEnd, static_cast<std::size_t>(kFree - entries.begin()) + 1);
        kFree->id = descriptor.id;
        kFree->revision = descriptor.digest;
        kFree->residency = Residency::Loading;
        if (started.has_value()) {
            kFree->reading.emplace(std::move(*started));
        } else {
            kFree->unread = kPinned;
        }
        ++statistics.loads;
        return &*kFree;
    }

    /// Starts the read `entry` waits to start, if there is room.
    void startReading(Entry& entry) {
        if (underway >= settings.maximumUnderway) {
            return;
        }
        auto reading = store->read(*entry.unread);
        if (!reading.has_value() && full(reading.error())) {
            return;
        }
        entry.unread.reset();
        if (reading.has_value()) {
            entry.reading.emplace(std::move(*reading));
            ++underway;
            return;
        }
        entry.residency = Residency::Absent;
        entry.failure = std::move(reading).error();
    }

    /// Starts decoding what `entry` read, if there is room.
    void startDecoding(Entry& entry) {
        auto started =
            operations->start(execution::Priority::Normal,
                              [content = *entry.undecoded, decode = settings.decode](
                                  execution::CancellationToken token) -> execution::TaskOutcome<DecodedForm> {
                                  if (token.cancelled()) {
                                      return execution::TaskOutcome<DecodedForm>::cancelled(*token.reason());
                                  }
                                  auto decoded = decode(content);
                                  if (!decoded.has_value()) {
                                      return execution::TaskOutcome<DecodedForm>::failed(
                                          std::move(decoded).error().mappedTo(result::ErrorClass::InvalidArgument,
                                                                              kAssetsDomain,
                                                                              code(AssetError::DecodeFailed),
                                                                              "the family could not decode it"));
                                  }
                                  return execution::TaskOutcome<DecodedForm>::success(std::move(*decoded));
                              });
        if (!started.has_value() && full(started.error())) {
            return;
        }
        entry.undecoded.reset();
        if (started.has_value()) {
            entry.decoding.emplace(std::move(*started));
            return;
        }
        entry.residency = Residency::Absent;
        entry.failure = std::move(started).error();
    }

    void failed(const Entry& live, content::ContentDigest newRevision, result::Error why) {
        events.push_back(ReloadEvent{.outcome = ReloadOutcome::Failed,
                                     .id = live.id,
                                     .oldRevision = live.revision,
                                     .newRevision = newRevision,
                                     .failure = std::move(why)});
        ++statistics.reloadFailures;
    }

    /// Phase one against `catalog`: a candidate for every live entry whose
    /// resource changed and that someone wants; a changed form no one wants
    /// retires at once. Candidates of an earlier reload are abandoned.
    void beginReload(const content::ContentCatalog& catalog) {
        reconciled = catalog.generation();
        for (Entry& entry : taken()) {
            if (entry.used && entry.candidate) {
                entry.candidate = false;
                if (entry.interest == 0 && entry.residency != Residency::Loading) {
                    retire(entry, AssetError::RevisionRetired);
                }
            }
        }
        for (std::size_t slot = 0; slot < entriesEnd; ++slot) {
            Entry& live = entries[slot];
            if (!live.used || live.candidate || live.residency == Residency::Retiring) {
                continue;
            }
            auto resolved = catalog.resolve(content::ResourceRef{.id = live.id, .type = settings.type});
            if (!resolved.has_value()) {
                if (live.interest > 0) {
                    failed(live, {}, std::move(resolved).error());
                }
                continue;
            }
            const content::ContentDescriptor& descriptor = **resolved;
            if (content::sameDigest(descriptor.digest, live.revision)) {
                continue;
            }
            if (live.interest == 0) {
                if (live.residency == Residency::Evictable) {
                    retire(live, AssetError::RevisionRetired);
                }
                continue;
            }
            // Not read yet, so it reads the new revision.
            if (live.unread.has_value()) {
                live.revision = descriptor.digest;
                live.unread->digest = descriptor.digest;
                continue;
            }
            // A load of the new revision someone already asked for is the
            // candidate; otherwise one starts.
            Entry* made = nullptr;
            for (Entry& other : taken()) {
                if (other.used && !other.candidate && other.residency != Residency::Retiring && other.id == live.id &&
                    content::sameDigest(other.revision, descriptor.digest)) {
                    made = &other;
                }
            }
            if (made == nullptr) {
                auto started = startLoad(descriptor);
                if (!started.has_value()) {
                    failed(live, descriptor.digest, std::move(started).error());
                    continue;
                }
                made = *started;
            }
            made->candidate = true;
            made->replaces = static_cast<std::uint32_t>(slot);
            made->replacesGeneration = live.generation;
        }
    }

    /// Phases three and four, once no candidate is still loading: each
    /// candidate that failed leaves its live entry as it was; each that
    /// succeeded takes over its live entry's requesters, and the live
    /// entry's form retires.
    void publishReload() {
        const bool kSettled = std::ranges::none_of(taken(), [](const Entry& entry) {
            return entry.used && entry.candidate && entry.residency == Residency::Loading;
        });
        if (!kSettled) {
            return;
        }
        for (std::size_t slot = 0; slot < entriesEnd; ++slot) {
            Entry& made = entries[slot];
            if (!made.used || !made.candidate) {
                continue;
            }
            made.candidate = false;
            Entry& live = entries[made.replaces];
            const bool kLive = live.used && live.generation == made.replacesGeneration;
            if (made.failure.has_value()) {
                if (kLive) {
                    failed(live, made.revision, made.failure->clone());
                }
                if (made.interest == 0) {
                    retire(made, AssetError::RevisionRetired);
                }
                continue;
            }
            if (kLive) {
                for (Requester& requester : takenRequesters()) {
                    if (requester.used && requester.entry == made.replaces &&
                        requester.entryGeneration == live.generation) {
                        requester.entry = static_cast<std::uint32_t>(slot);
                        requester.entryGeneration = made.generation;
                    }
                }
                made.interest += live.interest;
                events.push_back(ReloadEvent{.outcome = ReloadOutcome::Published,
                                             .id = made.id,
                                             .oldRevision = live.revision,
                                             .newRevision = made.revision,
                                             .failure = std::nullopt});
                ++statistics.reloads;
                // Handles to the old form fail from now; its bytes stay
                // charged while a consumer still holds it.
                live.interest = 0;
                if (live.residency == Residency::Resident || live.residency == Residency::Evictable) {
                    ++live.generation;
                    live.stale = AssetError::RevisionRetired;
                    live.residency = Residency::Retiring;
                } else {
                    retire(live, AssetError::RevisionRetired);
                }
            }
            made.residency = made.interest == 0 ? Residency::Evictable : Residency::Resident;
        }
    }

    /// A decoded form, charged to the budget after evicting what must go;
    /// past the ceiling even then, the load fails `LimitExceeded`.
    void publish(Entry& entry, DecodedForm form) {
        while (statistics.residentBytes + form.bytes > settings.budgetBytes) {
            Entry* evicted = nextEviction();
            if (evicted == nullptr) {
                entry.residency = Residency::Absent;
                entry.failure = failureOf(AssetError::LimitExceeded,
                                          result::ErrorClass::ResourceExhausted,
                                          "the budget has no room for this form");
                return;
            }
            retire(*evicted, AssetError::Evicted);
            ++statistics.evictions;
        }
        entry.form = std::move(form);
        statistics.residentBytes += entry.form.bytes;
        entry.residency = Residency::Resident;
    }
};

AssetSet::AssetSet(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

AssetSet::~AssetSet() {
    static_cast<void>(close());
}

result::Result<std::unique_ptr<AssetSet>> AssetSet::create(content::ContentStore& store,
                                                           execution::Executor& cpu,
                                                           execution::OwnerId owner,
                                                           execution::CancellationScope& parent,
                                                           const execution::MonotonicSource& clock,
                                                           const AssetSettings& settings) {
    if (settings.decode == nullptr || !settings.type.valid() || settings.maximumAssets == 0 ||
        settings.maximumRequesters == 0) {
        return refuse(AssetError::FormUnavailable,
                      result::ErrorClass::InvalidArgument,
                      "an asset set needs a type, a decoder, and room");
    }
    auto state = std::make_unique<State>(store, cpu, owner, parent, clock, settings);
    if (!state->operations.has_value()) {
        return std::unexpected<result::Error>{std::move(state->operations).error()};
    }
    if (const auto kCatalog = store.catalog()) {
        state->reconciled = kCatalog->generation();
    }
    return std::unique_ptr<AssetSet>{new AssetSet{std::move(state)}};
}

result::Result<RequesterId> AssetSet::request(const content::ResourceRef& reference, const RequestOptions& options) {
    const std::shared_ptr<const content::ContentCatalog> kCatalog = state_->store->catalog();
    if (kCatalog == nullptr || reference.type != state_->settings.type) {
        return refuse(AssetError::WrongScope,
                      result::ErrorClass::InvalidArgument,
                      "this set holds another type, or has no catalog");
    }
    RAWFRAME_TRY_ASSIGN(const content::ContentDescriptor* descriptor, kCatalog->resolve(reference));
    return state_->request(*descriptor, options);
}

result::Result<RequesterId> AssetSet::request(const content::PinnedResourceRef& reference,
                                              const RequestOptions& options) {
    const std::shared_ptr<const content::ContentCatalog> kCatalog = state_->store->catalog();
    if (kCatalog == nullptr || reference.resource.type != state_->settings.type) {
        return refuse(AssetError::WrongScope,
                      result::ErrorClass::InvalidArgument,
                      "this set holds another type, or has no catalog");
    }
    RAWFRAME_TRY_ASSIGN(const content::ContentDescriptor* descriptor, kCatalog->resolve(reference));
    return state_->request(*descriptor, options);
}

Readiness AssetSet::readiness(RequesterId id) const noexcept {
    const Requester* requester = state_->requesterOf(id);
    if (requester == nullptr) {
        return Readiness::NotRequested;
    }
    if (requester->failure.has_value()) {
        return Readiness::Failed;
    }
    const Entry& entry = state_->entries[requester->entry];
    if (entry.generation != requester->entryGeneration) {
        return Readiness::NotRequested;
    }
    if (entry.failure.has_value()) {
        return Readiness::Failed;
    }
    return entry.residency == Residency::Resident ? Readiness::Ready : Readiness::Pending;
}

const result::Error* AssetSet::failure(RequesterId id) const noexcept {
    const Requester* requester = state_->requesterOf(id);
    if (requester == nullptr) {
        return nullptr;
    }
    if (requester->failure.has_value()) {
        return &*requester->failure;
    }
    const Entry& entry = state_->entries[requester->entry];
    return entry.generation == requester->entryGeneration && entry.failure.has_value() ? &*entry.failure : nullptr;
}

std::optional<AssetHandle> AssetSet::handle(RequesterId id) const noexcept {
    if (readiness(id) != Readiness::Ready) {
        return std::nullopt;
    }
    const std::uint32_t kEntry = state_->requesterOf(id)->entry;
    return AssetHandle{.slot = kEntry, .generation = state_->entries[kEntry].generation};
}

void AssetSet::release(RequesterId id) noexcept {
    if (Requester* requester = state_->requesterOf(id)) {
        state_->drop(*requester);
    }
}

void AssetSet::cancel(RequesterId id) noexcept {
    // No notification is pending for anyone here, so cancelling and
    // releasing end the same way; they stay two verbs all the same.
    release(id);
}

result::Result<const void*> AssetSet::get(AssetHandle handle, std::uint64_t tick) const {
    if (state_->closed) {
        return refuse(AssetError::ScopeClosed, result::ErrorClass::FailedPrecondition, "the set is closed");
    }
    if (handle.slot >= state_->entries.size()) {
        return refuse(AssetError::WrongScope, result::ErrorClass::InvalidArgument, "not a handle of this set");
    }
    const Entry& entry = state_->entries[handle.slot];
    if (entry.generation != handle.generation) {
        return refuse(entry.stale, result::ErrorClass::FailedPrecondition, "the handle is stale");
    }
    if (entry.residency != Residency::Resident && entry.residency != Residency::Evictable) {
        return refuse(AssetError::FormUnavailable, result::ErrorClass::FailedPrecondition, "not resident");
    }
    entry.lastUse = std::max(entry.lastUse, tick);
    return entry.form.value.get();
}

result::Result<std::shared_ptr<const void>> AssetSet::share(AssetHandle handle, std::uint64_t tick) const {
    RAWFRAME_TRY(get(handle, tick));
    return state_->entries[handle.slot].form.value;
}

void AssetSet::update(std::uint64_t tick) {
    State& state = *state_;
    if (state.closed) {
        return;
    }
    state.countUnderway();
    if (const auto kCatalog = state.store->catalog();
        kCatalog != nullptr && kCatalog->generation() != state.reconciled) {
        state.beginReload(*kCatalog);
    }
    for (Entry& entry : state.taken()) {
        // An old revision retires once no consumer holds its form.
        if (entry.used && entry.residency == Residency::Retiring && entry.form.value.use_count() <= 1) {
            state.retire(entry, AssetError::RevisionRetired);
            continue;
        }
        if (!entry.used || entry.residency != Residency::Loading) {
            continue;
        }
        if ((entry.unread.has_value() || entry.undecoded.has_value()) && entry.interest == 0 && !entry.candidate) {
            state.retire(entry, AssetError::Evicted);
            continue;
        }
        if (entry.unread.has_value()) {
            state.startReading(entry);
        }
        if (entry.reading.has_value() && entry.reading->ready()) {
            auto outcome = *entry.reading->take();
            entry.reading.reset();
            if ((entry.interest == 0 && !entry.candidate) || outcome.isCancelled()) {
                state.retire(entry, AssetError::Evicted);
                continue;
            }
            if (outcome.isError()) {
                entry.residency = Residency::Absent;
                entry.failure = std::move(outcome).takeError();
                continue;
            }
            entry.undecoded.emplace(std::move(*outcome));
        }
        if (entry.undecoded.has_value()) {
            state.startDecoding(entry);
        }
        if (entry.decoding.has_value() && entry.decoding->ready()) {
            auto outcome = *entry.decoding->take();
            entry.decoding.reset();
            if ((entry.interest == 0 && !entry.candidate) || outcome.isCancelled()) {
                state.retire(entry, AssetError::Evicted);
                continue;
            }
            if (outcome.isError()) {
                entry.residency = Residency::Absent;
                entry.failure = std::move(outcome).takeError();
                continue;
            }
            entry.lastUse = tick;
            state.publish(entry, std::move(*outcome));
        }
    }
    state.publishReload();
    // Requests past their deadlines fail on their own; the load goes on for
    // anyone else.
    const execution::MonotonicInstant kNow = state.clock->now();
    for (Requester& requester : state.takenRequesters()) {
        if (requester.used && !requester.failure.has_value() && requester.deadline.has_value() &&
            kNow >= *requester.deadline && state.entries[requester.entry].residency == Residency::Loading) {
            requester.failure = failureOf(
                AssetError::DeadlineExceeded, result::ErrorClass::Unavailable, "the request's deadline passed");
            Entry& entry = state.entries[requester.entry];
            if (requester.interested && entry.interest > 0) {
                --entry.interest;
            }
            requester.interested = false;
        }
    }
}

Residency AssetSet::residency(AssetHandle handle) const noexcept {
    if (handle.slot >= state_->entries.size() || state_->entries[handle.slot].generation != handle.generation) {
        return Residency::Absent;
    }
    return state_->entries[handle.slot].residency;
}

AssetStatistics AssetSet::statistics() const noexcept {
    AssetStatistics statistics = state_->statistics;
    for (const Entry& entry : std::as_const(*state_).taken()) {
        statistics.loading += entry.used && entry.residency == Residency::Loading ? 1 : 0;
        statistics.resident += entry.used && entry.residency == Residency::Resident ? 1 : 0;
        statistics.evictable += entry.used && entry.residency == Residency::Evictable ? 1 : 0;
        statistics.retiring += entry.used && entry.residency == Residency::Retiring ? 1 : 0;
    }
    return statistics;
}

std::vector<ReloadEvent> AssetSet::takeReloadEvents() {
    return std::exchange(state_->events, {});
}

std::vector<Survivor> AssetSet::close() {
    State& state = *state_;
    if (state.closed) {
        return {};
    }
    std::vector<Survivor> survivors;
    for (const Entry& entry : std::as_const(state).taken()) {
        if (entry.used && entry.interest > 0) {
            survivors.push_back(Survivor{.id = entry.id, .revision = entry.revision, .interest = entry.interest});
        }
    }
    state.operations->cancel(execution::CancelReason::OwnerStopping);
    state.operations->join();
    for (Entry& entry : state.taken()) {
        if (entry.used) {
            state.retire(entry, AssetError::ScopeClosed);
        }
    }
    state.closed = true;
    return survivors;
}

} // namespace rawframe::assets
