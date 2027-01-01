#include "rawframe/base/files.h"
#include "rawframe/base/threads.h"
#include "rawframe/composition/composition.h"
#include "rawframe/world_runtime/errors.h"
#include "rawframe/world_runtime/players.h"
#include "rawframe/world_runtime/registrar.h"
#include "rawframe/world_runtime/save.h"
#include "rawframe/world_runtime/simulation.h"
#include "rawframe/world_save/errors.h"
#include "rawframe/world_save/store.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <vector>

#if RAWFRAME_THREADS
#include <thread>
#endif

// Saves are kept in a directory, so only where there are files.
#if RAWFRAME_FILE_SYSTEM

namespace rawframe::world_runtime {

namespace {

using diagnostics::EventIdentity;

constexpr EventIdentity kLoaded{"world_runtime", "save_loaded"};
constexpr EventIdentity kAbsent{"world_runtime", "save_absent"};
constexpr EventIdentity kNone{"world_runtime", "save_directory_empty"};
constexpr EventIdentity kUnread{"world_runtime", "player_save_unread"};
constexpr EventIdentity kNotHeld{"world_runtime", "save_not_held"};
constexpr EventIdentity kKept{"world_runtime", "save_kept"};
constexpr EventIdentity kKeepFailed{"world_runtime", "save_keep_failed"};
constexpr EventIdentity kPlayerLoaded{"world_runtime", "player_save_loaded"};
constexpr EventIdentity kPlayerRefused{"world_runtime", "player_save_refused"};
constexpr EventIdentity kForgot{"world_runtime", "save_reference_gone"};
constexpr EventIdentity kPlayerUnkept{"world_runtime", "player_save_not_kept"};
constexpr EventIdentity kNearLimit{"world_runtime", "save_near_limit"};
constexpr EventIdentity kUnnamed{"world_runtime", "save_reference_unnamed"};
constexpr EventIdentity kSuperseded{"world_runtime", "save_superseded"};

constexpr std::string_view kNeeds[] = {kSimulation.name};
constexpr std::string_view kMaybe[] = {kSavePlan.name};
constexpr std::string_view kProvides[] = {kPlayerPresence.name};
// After the checkpoints participant, so a restore has replaced the World
// before the World's save would be applied to it.
constexpr std::string_view kAfter[] = {"rawframe.world_runtime.checkpoints"};

std::unexpected<result::Error> misconfigured(std::string_view why) {
    return result::fail(
        result::ErrorClass::InvalidArgument, kWorldRuntimeDomain, code(WorldRuntimeError::SaveMisconfigured), why);
}

/// How soon the World is kept again once somebody left, where
/// `save.every_seconds` is longer.
constexpr execution::MonotonicDuration kAfterLeaving = execution::MonotonicDuration::fromSeconds(10);

/// Players turned away for a save that cannot be read, told of by name.
constexpr std::size_t kMostUnread = 256;

/// What a failure was about, as its owner recorded it: a file, a size.
std::string contextOf(const result::Error& error) {
    std::string context;
    for (const result::ContextField& each : error.context()) {
        context += context.empty() ? "" : "; ";
        context += std::string{each.key} + ": " + std::string{each.value};
    }
    return context;
}

/// A player's slot: `p-` and the identity in hex.
std::string playerSlot(PlayerIdentity identity) {
    constexpr std::string_view kDigits = "0123456789abcdef";
    std::string slot = "p-";
    for (const std::uint64_t kWord : {identity.value.high, identity.value.low}) {
        for (int shift = 60; shift >= 0; shift -= 4) {
            slot.push_back(kDigits[(kWord >> static_cast<unsigned>(shift)) & 0xFU]);
        }
    }
    return slot;
}

/// The World's save and each player's. The World's slot is
/// loaded when the World starts and kept every `save.every_seconds` and
/// when it stops; a player's is applied to the player's entity when they
/// join, and kept with the World and when they leave. Captures happen between ticks on the Host
/// thread; writes go on a queue one blocking-I/O worker empties, where a
/// slot's later write takes the place of the one that waits, and who joins
/// before their own is written is given it from there. A kept save that does
/// not read is never written over: the World's stops the start, and a
/// player's leaves that player unkept until they join with one that reads.
class Saves final : public composition::Participant, public PlayerPresence {
public:
    result::Status load(composition::ParticipantContext& context) {
        const composition::Configuration& configuration = context.configuration();
        const auto kDirectory = configuration.path("save.directory");
        if (!kDirectory.has_value()) {
            return {};
        }
        if (!context.has(kSavePlan.name)) {
            return misconfigured("save.directory needs a game that declares a save");
        }
        slot_ = std::string{configuration.text("save.slot").value_or("world")};
        restoring_ = configuration.path("checkpoint.restore").has_value();
        const base::Bits128Parse kParsed = base::parseBits128Hex(configuration.text("save.namespace").value_or(""));
        if (!kParsed.parsed || kParsed.value == base::Bits128{}) {
            return misconfigured("save.namespace is the persistence namespace, 32 lowercase hex digits, not nought");
        }
        space_ = kParsed.value;
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kEvery, configuration.unsignedInteger("save.every_seconds", 300));
        if (kEvery > 86'400) {
            return misconfigured("save.every_seconds is at most a day");
        }
        every_ = execution::MonotonicDuration::fromSeconds(static_cast<std::int64_t>(kEvery));
        RAWFRAME_TRY_ASSIGN(simulation_, context.capability(kSimulation));
        RAWFRAME_TRY_ASSIGN(const SavePlan* plan, context.capability(kSavePlan));
        RAWFRAME_TRY_ASSIGN(expected_, configuration.truth("save.expected", false));
        players_ = plan->playerSaveDeclaration();
        auto world = plan->saveDeclaration();
        declaration_ = world.has_value() ? *world : nullptr;
        if (declaration_ == nullptr && players_ == nullptr) {
            return misconfigured("save.directory needs a game that declares a save");
        }
        directory_ = std::string{*kDirectory};
        store_.emplace(directory_);
        return {};
    }

    result::Status start(composition::ParticipantContext& context) noexcept override {
        emitter_ = context.emitter();
        if (!store_.has_value()) {
            return {};
        }
        io_ = context.blockingIoExecutor();
        RAWFRAME_TRY_ASSIGN(const bool kAny, store_->open(expected_));
        if (!kAny) {
            const std::string kWhere = directory_.string();
            emitter_.log(diagnostics::Severity::Warning,
                         kNone,
                         "the save's directory holds no save, so everybody starts fresh; if there should be some, "
                         "stop the server before it keeps new ones, and set save.expected",
                         {diagnostics::field("directory", std::string_view{kWhere})});
        }
        base::clearUnfinished(directory_);
        owner_ = context.owner();
        lastKept_ = context.clock().now();
        if (declaration_ != nullptr) {
            // Before it is read, whatever ports the two would take.
            RAWFRAME_TRY_ASSIGN(const std::error_code kUnheld, store_->hold(slot_));
            if (kUnheld) {
                emitter_.log(
                    diagnostics::Severity::Warning,
                    kNotHeld,
                    "the save's directory cannot say whether another server has this save: two that play by it "
                    "write over one another",
                    {diagnostics::field("slot", std::string_view{slot_}),
                     diagnostics::field("error", std::string_view{kUnheld.message()})});
            }
        }
        if (declaration_ != nullptr && restoring_) {
            // The checkpoint is the whole World, and the operator chose it.
            emitter_.log(diagnostics::Severity::Warning,
                         kSuperseded,
                         "the World was restored from a checkpoint, so its save is not applied; the next keep "
                         "writes the restored World",
                         {diagnostics::field("slot", std::string_view{slot_})});
        } else if (declaration_ != nullptr) {
            RAWFRAME_TRY(loadWorld());
        }
        startedAt_ = simulation_->tick();
        started_ = true;
        return {};
    }

    /// Between ticks: reports finished writes, and keeps the World and its
    /// players when it is due.
    void runHostPhase(composition::HostPhase, const composition::HostFrame& frame) noexcept override {
        if (!started_) {
            return;
        }
        report();
        ahead_.clear();
        const execution::MonotonicDuration kWait = left_ ? std::min(every_, kAfterLeaving) : every_;
        if (every_.nanoseconds == 0 || frame.now - lastKept_ < kWait) {
            return;
        }
        lastKept_ = frame.now;
        left_ = false;
        keepAll();
    }

    /// The World's last keep, and every write queued, on the Host thread,
    /// where blocking is allowed. A start that failed keeps nothing: the
    /// kept save may be one that did not read. Nor does a World that never
    /// ticked, which has nothing new: where the port was another server's, that
    /// one may have written since this one read.
    void stop() noexcept override {
        if (!started_ || simulation_->world() == nullptr) {
            return;
        }
        if (declaration_ != nullptr && simulation_->tick() != startedAt_) {
            keepWorld();
        }
        // Helping: the write runs here if no worker has taken it.
        while (writing_.load(std::memory_order_acquire)) {
            if (io_ != nullptr && io_->runOne()) {
                continue;
            }
#if RAWFRAME_THREADS
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
#else
            RAWFRAME_PANIC("a save being written that nothing here can finish");
#endif
        }
        drain();
        report();
    }

    bool admits(PlayerIdentity identity) noexcept override {
        if (!started_ || players_ == nullptr) {
            return true;
        }
        const std::string kSlot = playerSlot(identity);
        auto bytes = newest(kSlot);
        if (!bytes.has_value() && bytes.error().domain() == world_save::kSaveDomain &&
            bytes.error().code() == world_save::code(world_save::SaveError::StorageFailed)) {
            // Once for each, or who asks every second fills the log.
            if (unread_.size() < kMostUnread && unread_.insert(identity).second) {
                const std::string kContext = contextOf(bytes.error());
                emitter_.log(diagnostics::Severity::Error,
                             kUnread,
                             "a player's save cannot be read now; they are turned away until it can, and it is not "
                             "written over",
                             {diagnostics::field("slot", std::string_view{kSlot}),
                              diagnostics::field("error", bytes.error().description()),
                              diagnostics::field("context", std::string_view{kContext})});
            }
            return false;
        }
        unread_.erase(identity);
        ahead_.insert_or_assign(identity, std::move(bytes));
        return true;
    }

    void joined(world::World& world, world::EntityHandle player, PlayerIdentity identity) noexcept override {
        if (!started_ || players_ == nullptr) {
            return;
        }
        const std::string kSlot = playerSlot(identity);
        Here& here = here_[identity] = Here{.entity = player};
        // As it was read when they were let in, or it could be gone since.
        auto ahead = ahead_.extract(identity);
        auto bytes = ahead.empty() ? newest(kSlot) : std::move(ahead.mapped());
        if (!bytes.has_value() && bytes.error().domain() == world_save::kSaveDomain &&
            bytes.error().code() == world_save::code(world_save::SaveError::Absent)) {
            return;
        }
        auto applied = std::move(bytes).and_then([&](const std::vector<std::byte>& kBytes) {
            return world_save::read(kBytes, *players_, world.registry(), space_, limits_)
                .and_then([&](const world_save::StagedSave& staged) {
                    return world_save::applyTo(
                        staged, *players_, world, player, world::PersistentEntityId{identity.value});
                });
        });
        if (!applied.has_value()) {
            here.kept = false;
            const std::string kContext = contextOf(applied.error());
            emitter_.log(diagnostics::Severity::Error,
                         kPlayerRefused,
                         "a player's save did not apply; they play without it, and it is not written over",
                         {diagnostics::field("slot", std::string_view{kSlot}),
                          diagnostics::field("error", applied.error().description()),
                          diagnostics::field("context", std::string_view{kContext})});
            return;
        }
        emitter_.log(diagnostics::Severity::Info,
                     kPlayerLoaded,
                     "a player took their save",
                     {diagnostics::field("slot", std::string_view{kSlot})});
        tellForgotten(kSlot, applied->forgotten);
    }

    void leaving(world::World& world, world::EntityHandle player, PlayerIdentity identity) noexcept override {
        if (!started_ || players_ == nullptr) {
            return;
        }
        const auto kHere = here_.find(identity);
        const bool kUnkept = kHere != here_.end() && !kHere->second.kept;
        here_.erase(identity);
        if (kUnkept) {
            emitter_.log(diagnostics::Severity::Warning,
                         kPlayerUnkept,
                         "a player left whose save did not apply as they joined; it stays as it was, and what "
                         "they did since is not kept",
                         {diagnostics::field("slot", std::string_view{playerSlot(identity)})});
            return;
        }
        keepPlayer(world, player, identity, diagnostics::Severity::Info);
        left_ = declaration_ != nullptr;
    }

    composition::CapabilityObject provide(std::string_view capability) noexcept override {
        if (capability == kPlayerPresence.name) {
            return composition::provideAs<PlayerPresence>(*this);
        }
        return {};
    }

private:
    struct Keep {
        std::string slot;
        std::shared_ptr<const std::vector<std::byte>> bytes;
        /// How loud its record is: a hundred players kept each minute are no
        /// news.
        diagnostics::Severity said = diagnostics::Severity::Info;
    };
    struct Outcome {
        std::string slot;
        std::size_t bytes = 0;
        diagnostics::Severity said = diagnostics::Severity::Info;
        std::string failure;
    };

    /// A player in the World, and whether they are kept: not whose save did
    /// not apply as they joined.
    struct Here {
        world::EntityHandle entity;
        bool kept = true;
    };

    result::Status loadWorld() {
        auto bytes = store_->load(slot_, limits_.maximumBytes);
        if (!bytes.has_value()) {
            if (bytes.error().domain() == world_save::kSaveDomain &&
                bytes.error().code() == world_save::code(world_save::SaveError::Absent)) {
                emitter_.log(diagnostics::Severity::Info,
                             kAbsent,
                             "no save is kept yet; the World starts fresh",
                             {diagnostics::field("slot", std::string_view{slot_})});
                return {};
            }
            return std::unexpected<result::Error>{std::move(bytes).error()};
        }
        world::World& world = *simulation_->world();
        RAWFRAME_TRY_ASSIGN(const world_save::StagedSave kStaged,
                            world_save::read(*bytes, *declaration_, world.registry(), space_, limits_));
        RAWFRAME_TRY_ASSIGN(const world_save::Applied kApplied, world_save::apply(kStaged, *declaration_, world));
        emitter_.log(diagnostics::Severity::Info,
                     kLoaded,
                     "the World took its save",
                     {diagnostics::field("slot", std::string_view{slot_}),
                      diagnostics::field("updated", kApplied.updated),
                      diagnostics::field("created", kApplied.created),
                      diagnostics::field("migrated", kStaged.migrated)});
        tellForgotten(slot_, kApplied.forgotten);
        return {};
    }

    void keepPlayer(world::World& world,
                    world::EntityHandle player,
                    PlayerIdentity identity,
                    diagnostics::Severity said) noexcept {
        world_save::CaptureNotes notes;
        auto bytes = world_save::captureEntity(
            world, *players_, space_, player, world::PersistentEntityId{identity.value}, limits_, &notes);
        tellUnnamed(notes);
        if (!bytes.has_value()) {
            emitter_.log(diagnostics::Severity::Error,
                         kKeepFailed,
                         "a player could not be saved",
                         {diagnostics::field("slot", std::string_view{playerSlot(identity)}),
                          diagnostics::field("error", bytes.error().description())});
            return;
        }
        queue(playerSlot(identity), std::move(*bytes), said);
    }

    /// The players here and the World, from one tick: a server that ends hard
    /// leaves what a player gave the World in one of the two alone.
    void keepAll() noexcept {
        world::World& world = *simulation_->world();
        for (const auto& [identity, here] : here_) {
            if (here.kept && world.alive(here.entity)) {
                keepPlayer(world, here.entity, identity, diagnostics::Severity::Debug);
            }
        }
        if (declaration_ != nullptr) {
            keepWorld();
        }
    }

    void tellForgotten(std::string_view slot, std::size_t references) noexcept {
        if (references != 0) {
            emitter_.log(diagnostics::Severity::Warning,
                         kForgot,
                         "a save names what neither it nor this World holds; those fields name nothing now",
                         {diagnostics::field("slot", slot), diagnostics::field("references", references)});
        }
    }

    /// Each such field once, however often it is saved.
    void tellUnnamed(const world_save::CaptureNotes& notes) noexcept {
        for (const world_save::UnnamedField& each : notes.unnamed) {
            if (told_.insert(each).second) {
                emitter_.log(diagnostics::Severity::Warning,
                             kUnnamed,
                             "a saved field names an entity without a persistent identity, a player for example, and "
                             "is saved as none",
                             {diagnostics::field("component", std::string_view{each.component}),
                              diagnostics::field("field", std::string_view{each.field})});
            }
        }
    }

    void keepWorld() noexcept {
        world_save::CaptureNotes notes;
        auto bytes = world_save::capture(*simulation_->world(), *declaration_, space_, limits_, &notes);
        tellUnnamed(notes);
        if (!bytes.has_value()) {
            emitter_.log(diagnostics::Severity::Error,
                         kKeepFailed,
                         "the World could not be saved; the save kept before stays, and its players are kept",
                         {diagnostics::field("error", bytes.error().description()),
                          diagnostics::field("context", std::string_view{contextOf(bytes.error())})});
            return;
        }
        // Said as it comes near, once, since past its limit nothing of the
        // World is kept any more.
        const bool kNear =
            notes.entities > limits_.maximumEntities / 5 * 4 || bytes->size() > limits_.maximumBytes / 5 * 4;
        if (kNear && !near_) {
            emitter_.log(diagnostics::Severity::Warning,
                         kNearLimit,
                         "the World's save is past four fifths of its limit, and past the limit it is not kept",
                         {diagnostics::field("entities", notes.entities),
                          diagnostics::field("mostEntities", limits_.maximumEntities),
                          diagnostics::field("bytes", bytes->size()),
                          diagnostics::field("mostBytes", limits_.maximumBytes)});
        }
        near_ = kNear;
        queue(slot_, std::move(*bytes), diagnostics::Severity::Info);
    }

    /// The newest save of `slot`: one that waits to be written, or is being
    /// written, before the one the store has.
    result::Result<std::vector<std::byte>> newest(const std::string& slot) {
        {
            const std::lock_guard kLock{mutex_};
            const auto kQueued = std::ranges::find(queued_, slot, &Keep::slot);
            if (kQueued != queued_.end()) {
                return *kQueued->bytes;
            }
            if (current_.bytes != nullptr && current_.slot == slot) {
                return *current_.bytes;
            }
        }
        return store_->load(slot, limits_.maximumBytes);
    }

    /// Queues a write, in place of one of the same slot that waits, and, if no
    /// worker is writing, starts one; written here instead if none can be
    /// started.
    void queue(std::string slot, std::vector<std::byte> bytes, diagnostics::Severity said) noexcept {
        {
            const std::lock_guard kLock{mutex_};
            auto held = std::make_shared<const std::vector<std::byte>>(std::move(bytes));
            const auto kQueued = std::ranges::find(queued_, slot, &Keep::slot);
            if (kQueued != queued_.end()) {
                kQueued->bytes = std::move(held);
                kQueued->said = said;
            } else {
                queued_.push_back(Keep{.slot = std::move(slot), .bytes = std::move(held), .said = said});
            }
        }
        if (writing_.exchange(true, std::memory_order_acq_rel)) {
            return;
        }
        const auto kSubmitted =
            io_ != nullptr ? io_->submit(owner_,
                                         execution::Priority::Background,
                                         [this]() noexcept {
                                             drain();
                                             writing_.store(false, std::memory_order_release);
                                             // A keep queued after the last pop and
                                             // before the flag cleared would wait for
                                             // the next; so take it now.
                                             if (pending() && !writing_.exchange(true, std::memory_order_acq_rel)) {
                                                 drain();
                                                 writing_.store(false, std::memory_order_release);
                                             }
                                         })
                           : result::Status{misconfigured("saves need the blocking-I/O executor")};
        if (!kSubmitted.has_value()) {
            drain();
            writing_.store(false, std::memory_order_release);
        }
    }

    bool pending() noexcept {
        const std::lock_guard kLock{mutex_};
        return !queued_.empty();
    }

    /// Writes everything queued, in order.
    void drain() noexcept {
        for (;;) {
            Keep next;
            {
                const std::lock_guard kLock{mutex_};
                if (queued_.empty()) {
                    return;
                }
                next = std::move(queued_.front());
                queued_.pop_front();
                current_ = next;
            }
            auto kept = store_->keep(next.slot, *next.bytes);
            const std::lock_guard kLock{mutex_};
            current_ = Keep{};
            outcomes_.push_back(
                Outcome{.slot = std::move(next.slot),
                        .bytes = next.bytes->size(),
                        .said = next.said,
                        .failure = kept.has_value() ? std::string{} : std::string{kept.error().description()}});
        }
    }

    void report() noexcept {
        std::vector<Outcome> outcomes;
        {
            const std::lock_guard kLock{mutex_};
            outcomes.swap(outcomes_);
        }
        for (const Outcome& outcome : outcomes) {
            if (outcome.failure.empty()) {
                emitter_.log(outcome.said,
                             kKept,
                             "a save was kept",
                             {diagnostics::field("slot", std::string_view{outcome.slot}),
                              diagnostics::field("bytes", outcome.bytes)});
            } else {
                emitter_.log(diagnostics::Severity::Error,
                             kKeepFailed,
                             "a save could not be kept; the one kept before stays",
                             {diagnostics::field("slot", std::string_view{outcome.slot}),
                              diagnostics::field("error", std::string_view{outcome.failure})});
            }
        }
    }

    Simulation* simulation_ = nullptr;
    const world_save::SaveDeclaration* declaration_ = nullptr;
    const world_save::SaveDeclaration* players_ = nullptr;
    std::filesystem::path directory_;
    std::optional<world_save::DirectorySaveStore> store_;
    world_save::SaveLimits limits_;
    std::string slot_;
    base::Bits128 space_;
    execution::MonotonicDuration every_;
    execution::MonotonicInstant lastKept_;
    execution::Executor* io_ = nullptr;
    execution::OwnerId owner_;
    diagnostics::Emitter emitter_;
    /// Whether the World's slot was loaded, or found absent: only then is
    /// keeping safe.
    bool started_ = false;
    /// The World's tick as it was loaded.
    world::TickIndex startedAt_{};
    /// Whether a checkpoint restore brings the World instead.
    bool restoring_ = false;
    /// Whether the operator said that saves are there (`save.expected`).
    bool expected_ = false;
    std::map<PlayerIdentity, Here> here_;
    /// What was read of those let in who have not joined yet.
    std::map<PlayerIdentity, result::Result<std::vector<std::byte>>> ahead_;
    /// Those turned away whose save could not be read since.
    std::set<PlayerIdentity> unread_;
    std::set<world_save::UnnamedField> told_;
    /// Whether the World's last save was near its limit.
    bool near_ = false;
    /// Whether a player was kept as they left since the World was: theirs is
    /// of a later tick than the World's then.
    bool left_ = false;
    base::Mutex mutex_;
    /// One for each slot.
    std::deque<Keep> queued_;
    /// What is being written.
    Keep current_;
    std::vector<Outcome> outcomes_;
    std::atomic<bool> writing_{false};
};

result::Result<composition::ParticipantOwner> makeSaves(composition::ParticipantContext& context) noexcept {
    auto participant = std::make_unique<Saves>();
    RAWFRAME_TRY(participant->load(context));
    return composition::ParticipantOwner{participant.release()};
}

} // namespace

void registerSaves(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "rawframe.world_runtime.saves",
        .factory = &makeSaves,
        .scope = composition::LifetimeScope::World,
        .providedCapabilities = kProvides,
        .requiredCapabilities = kNeeds,
        .optionalCapabilities = kMaybe,
        .requiredParticipants = kAfter,
        .executor = {.cpu = false, .blockingIo = true, .quota = {.maximumPendingTasks = 1}},
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(1000)},
        .observabilityIdentity = "world_runtime.saves",
        .budgetOwner = "world",
        .hostPhases = composition::hostPhaseBit(composition::HostPhase::Maintenance),
    });
}

} // namespace rawframe::world_runtime

#endif
