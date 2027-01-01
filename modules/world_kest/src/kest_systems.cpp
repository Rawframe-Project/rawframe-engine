#include "rawframe/world_kest/kest_systems.h"

#include "doorway.h"
#include "rawframe/world/jumps.h"
#include "rawframe/world/persistent.h"
#include "rawframe/world_kest/errors.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <optional>

namespace rawframe::world_kest {

namespace {

std::unexpected<result::Error> refuse(result::ErrorClass errorClass, WorldKestError error, std::string_view why) {
    return result::fail(errorClass, kWorldKestDomain, code(error), why);
}

/// The name the doors of a type go by: its own, without the module that
/// declares it, as `extern fn` takes one name and no path.
std::string_view doorOwner(std::string_view kestType) noexcept {
    const std::size_t kModule = kestType.rfind('.');
    return kModule == std::string_view::npos ? kestType : kestType.substr(kModule + 1);
}

/// Whether a component's type has doors. A name that several components go by
/// has none, since the program does not say which of them it means; but a type
/// the description names without a module keeps its name before a library's.
bool ownsDoors(std::span<const KestComponent> components, std::string_view kestType) noexcept {
    const std::string_view kOwner = doorOwner(kestType);
    const auto kPlain = std::ranges::count(components, kOwner, &KestComponent::kestType);
    if (kestType == kOwner) {
        return kPlain <= 1;
    }
    return kPlain == 0 && std::ranges::count_if(components, [kOwner](const KestComponent& each) {
                              return doorOwner(each.kestType) == kOwner;
                          }) == 1;
}

/// Refused where the program asks for a door that no component has because
/// two would, naming both: the machine would only say that it is not there.
result::Status
sayWhoShares(const kest::Program& program, const kest::DoorTable& doors, std::span<const KestComponent> components) {
    for (const std::string& asked : program.doorsRequested()) {
        if (doors.find(asked) != nullptr) {
            continue;
        }
        const std::string_view kOwner = std::string_view{asked}.substr(0, asked.rfind('.'));
        std::vector<std::string_view> sharing;
        for (const KestComponent& component : components) {
            if (doorOwner(component.kestType) == kOwner) {
                sharing.push_back(component.kestType);
            }
        }
        if (sharing.size() > 1) {
            return std::unexpected<result::Error>{
                refuse(result::ErrorClass::InvalidArgument,
                       WorldKestError::EntryMismatch,
                       "the program asks for a door by a name that two components' types go by, so neither has it")
                    .error()
                    .withContext("door", asked)
                    .withContext("type", sharing[0])
                    .withContext("other", sharing[1])};
        }
    }
    return {};
}

/// `error` with the system it is about and the function that one runs.
std::unexpected<result::Error> ofSystem(result::Error error, std::string_view system, std::string_view function) {
    return std::unexpected<result::Error>{
        std::move(error).withContext("system", system).withContext("function", function)};
}

/// Whether a column, as declared or as kept, is lent to the system as an
/// array.
template <typename Column> bool carriesData(const Column& column) noexcept {
    return column.entities || column.access == world::Access::Read || column.access == world::Access::Write;
}

/// `error` with the parameters `system`'s line gives its function, as they are
/// declared, for who wrote others: the names say what each is, and may be any.
result::Error withParameters(result::Error error, const KestSystemDeclaration& system) {
    std::vector<std::string> takes{"count: i32"};
    const auto kNamed = [](std::string_view type) {
        std::string name{type.substr(type.rfind('.') + 1)};
        if (!name.empty() && name[0] >= 'A' && name[0] <= 'Z') {
            name[0] = static_cast<char>(name[0] - 'A' + 'a');
        }
        return name;
    };
    const auto kMany = [](std::string name) {
        if (name.ends_with('y')) {
            name.replace(name.size() - 1, 1, "ie");
        }
        return name + "s";
    };
    // A module's type goes by the module's last name: `world.Entity`.
    const auto kArray = [&takes](const std::string& name, std::string_view type) {
        const std::size_t kLast = type.rfind('.');
        const std::size_t kModule = kLast == std::string_view::npos || kLast == 0 ? kLast : type.rfind('.', kLast - 1);
        takes.push_back(name + ": [" + std::string{type.substr(kModule + 1)} + "]");
    };
    for (const KestColumn& column : system.columns) {
        if (carriesData(column)) {
            kArray(column.entities ? "entities" : kMany(kNamed(column.element)),
                   column.entities ? kEntityType : column.element);
        }
    }
    for (const KestScan& scan : system.scans) {
        takes.push_back(kNamed(scan.kestType) + "Count: i32");
        kArray("all" + kMany(std::string{scan.kestType.substr(scan.kestType.rfind('.') + 1)}), scan.kestType);
        kArray(kNamed(scan.kestType) + "Entities", kEntityType);
    }
    for (const KestLifecycleTerm& term : system.lifecycle) {
        const std::string kWhat = std::string{term.kind == world::LifecycleKind::Added     ? "added"
                                              : term.kind == world::LifecycleKind::Removed ? "removed"
                                                                                           : "destroyed"} +
                                  std::string{term.kestType.substr(term.kestType.rfind('.') + 1)};
        takes.push_back(kWhat + "Count: i32");
        if (term.kind == world::LifecycleKind::Removed) {
            kArray(kMany(kWhat), term.kestType);
        }
        kArray(kWhat + "Entities", kEntityType);
    }
    // As many to a field as its bound holds, and two fields left for the
    // system and its function.
    std::string line;
    std::size_t fields = 0;
    for (const std::string& parameter : takes) {
        if (!line.empty() && line.size() + 2 + parameter.size() > result::kMaximumContextValueBytes) {
            if (++fields == result::kMaximumContextFields - 2) {
                return error;
            }
            error = std::move(error).withContext(fields == 1 ? "takes" : "and", line);
            line.clear();
        }
        line += (line.empty() ? "" : ", ") + parameter;
    }
    return std::move(error).withContext(fields == 0 ? "takes" : "and", line);
}

/// The slots one lifecycle term takes: a count, then a removal's values,
/// then entities.
std::size_t termSlots(world::LifecycleKind kind) noexcept {
    return kind == world::LifecycleKind::Removed ? 3 : 2;
}

/// What a system takes: the count, then one lent array per data column;
/// then for each scan a count, its values, and their entities; then for
/// each lifecycle term its count and arrays.
std::vector<kest::Argument>
systemArguments(std::size_t data, std::size_t scans, std::span<const world::LifecycleKind> terms) {
    std::vector<kest::Argument> takes(1 + data + (3 * scans), kest::Argument{.slot = kest::Slot::I32, .lent = true});
    takes[0].lent = false;
    for (std::size_t scan = 0; scan < scans; ++scan) {
        takes[1 + data + (3 * scan)].lent = false;
    }
    for (const world::LifecycleKind kKind : terms) {
        takes.push_back(kest::Argument{.slot = kest::Slot::I32, .lent = false});
        for (std::size_t slot = 1; slot < termSlots(kKind); ++slot) {
            takes.push_back(kest::Argument{.slot = kest::Slot::I32, .lent = true});
        }
    }
    return takes;
}

std::size_t slotsOf(std::span<const world::LifecycleKind> terms) noexcept {
    std::size_t slots = 0;
    for (const world::LifecycleKind kKind : terms) {
        slots += termSlots(kKind);
    }
    return slots;
}

std::size_t roundUp(std::size_t value, std::size_t alignment) noexcept {
    return (value + alignment - 1) / alignment * alignment;
}

} // namespace

namespace {

// What the doors take and give, as they are offered.
constexpr std::array<kest::Parameter, 2> kStreamAndBound = {kest::Slot::I32, kest::Slot::U32};
constexpr std::array<kest::Parameter, 2> kStreamAndWideBound = {kest::Slot::I32, kest::Slot::U64};
constexpr std::array<kest::Parameter, 1> kStream = {kest::Slot::I32};
constexpr std::array<kest::Parameter, 1> kU32 = {kest::Slot::U32};
constexpr std::array<kest::Parameter, 1> kU64 = {kest::Slot::U64};
constexpr std::array<kest::Parameter, 1> kF64 = {kest::Slot::F64};
constexpr std::array<kest::Parameter, 1> kBool = {kest::Slot::Bool};
constexpr std::array<kest::Parameter, 1> kI32 = {kest::Slot::I32};

} // namespace

/// A declaration with every view it borrowed copied into strings it owns.
struct KestSystems::Declared {
    struct Column {
        schema::ComponentTypeId component;
        std::string element;
        world::Access access;
        bool entities;
    };

    std::string identity;
    world::Phase phase;
    std::string entryName;
    kest::Entry entry;
    std::vector<Column> columns;
    std::vector<std::string> after;
    std::vector<std::string> before;
    std::vector<std::string> randomStreams;
    std::vector<schema::ComponentTypeId> lookups;
    /// Each scanned component and its Kest type.
    std::vector<std::pair<schema::ComponentTypeId, std::string>> scans;
    struct Term {
        world::LifecycleKind kind;
        schema::ComponentTypeId component;
        std::string element;
    };
    std::vector<Term> lifecycle;
    bool replaces = false;
    [[nodiscard]] std::vector<world::LifecycleKind> lifecycleKinds() const {
        std::vector<world::LifecycleKind> kinds;
        for (const Term& term : lifecycle) {
            kinds.push_back(term.kind);
        }
        return kinds;
    }
    std::vector<std::string_view> afterViews;
    std::vector<std::string_view> beforeViews;
    std::vector<std::string_view> streamViews;
};

class KestSystems::KestSystem final : public world::System {
public:
    struct DataColumn {
        std::string element;
        std::size_t size;
        std::size_t alignment;
        bool writes;
        /// Which of the chunk's columns, or -1 for its entities.
        int chunkColumn;
    };
    /// A component read whole: its holders, its Kest type and shape,
    /// and this run's copy of their values and entities.
    struct Scan {
        world::ColumnQuery holders;
        schema::ComponentRuntimeId component;
        std::string element;
        std::size_t size;
        std::vector<std::byte> values;
        std::vector<world::EntityHandle> entities;
    };
    /// A lifecycle term: what it watches, and this run's copy of what came
    /// or went. An addition's holders serve the system's first run.
    struct Term {
        world::LifecycleWatch watch;
        std::optional<world::ColumnQuery> holders;
        std::string element;
        std::size_t size;
        std::vector<std::byte> values;
        std::vector<world::EntityHandle> entities;
    };

    KestSystem(kest::Machine& machine,
               Doorway& doorway,
               kest::Entry entry,
               world::ColumnQuery query,
               std::vector<DataColumn> columns,
               std::vector<schema::ComponentRuntimeId> lookups,
               std::vector<Scan> scans,
               std::vector<Term> terms) noexcept
        : machine_(&machine), doorway_(&doorway), entry_(entry), query_(std::move(query)), columns_(std::move(columns)),
          lookups_(std::move(lookups)), scans_(std::move(scans)), terms_(std::move(terms)) {
        reads_ = query_.reads();
        // A lookup or a scan reads its component wherever it lies: the
        // schedule orders it as a read.
        for (const schema::ComponentRuntimeId kLookup : lookups_) {
            if (!std::ranges::contains(reads_, kLookup)) {
                reads_.push_back(kLookup);
            }
        }
        for (const Scan& kScan : scans_) {
            if (!std::ranges::contains(reads_, kScan.component)) {
                reads_.push_back(kScan.component);
            }
        }
        writes_ = query_.writes();
        frame_.resize(entry_.frameSlots);
    }

    /// Points the system at a reloaded program's machine and entry.
    void retarget(kest::Machine& machine, kest::Entry entry) noexcept {
        machine_ = &machine;
        entry_ = entry;
    }

    [[nodiscard]] std::span<const schema::ComponentRuntimeId> reads() const noexcept {
        return reads_;
    }
    [[nodiscard]] std::span<const schema::ComponentRuntimeId> writes() const noexcept {
        return writes_;
    }

    /// Runs `other` in its place while that one's mod is not put aside.
    void replacedBy(KestSystem& other) noexcept {
        instead_ = &other;
    }

    result::Status run(world::SystemContext& context) noexcept override {
        if (instead_ != nullptr && !instead_->putAside(context.tick.value)) {
            return instead_->run(context);
        }
        if (doorway_->timing == nullptr) {
            return runUntimed(context);
        }
        const execution::MonotonicInstant kStart = doorway_->timing->now();
        result::Status ran = runUntimed(context);
        doorway_->timing->add(context.tick.value, doorway_->timing->now() - kStart);
        return ran;
    }

private:
    /// Whether it does not run in `tick`, nor in any after it.
    [[nodiscard]] bool putAside(std::uint64_t tick) noexcept {
        SharedFuel* const kShared = doorway_->sharedFuel.get();
        return kShared != nullptr && kShared->left(tick) == 0 && kShared->aside();
    }

    /// Takes `steps` of the engine's own work from `fuel`, a mod's. One that
    /// has too few is refused and left none, as one whose program ran out.
    [[nodiscard]] result::Status pay(std::uint64_t steps, std::uint64_t& fuel) noexcept {
        SharedFuel* const kShared = doorway_->sharedFuel.get();
        if (kShared == nullptr) {
            return {};
        }
        kShared->take(std::min(steps, fuel));
        if (steps >= fuel) {
            return std::unexpected{kShared
                                       ->told(refuse(result::ErrorClass::ResourceExhausted,
                                                     WorldKestError::SharedFuelExhausted,
                                                     "calling a handler of the mod and copying what it may write take "
                                                     "more steps than the tick has left for it "
                                                     "(kest.mod_fuel_per_tick, kest.all_mods_fuel_per_tick)")
                                                  .error())
                                       .withContext("steps_needed", std::to_string(steps))};
        }
        fuel -= steps;
        return {};
    }

    [[nodiscard]] result::Status runUntimed(world::SystemContext& context) noexcept {
        RAWFRAME_TRY(watchLifecycle(context));
        std::uint64_t fuel = std::numeric_limits<std::uint64_t>::max();
        if (SharedFuel* const kShared = doorway_->sharedFuel.get(); kShared != nullptr) {
            fuel = kShared->left(context.tick.value);
            if (kShared->aside()) {
                // What comes and goes does not wait for it.
                if (!terms_.empty()) {
                    context.world.lifecycle().markRead(context.system);
                    fresh_ = false;
                }
                context.retired = true;
                return {};
            }
            if (fuel == 0) {
                return std::unexpected{kShared->told(
                    refuse(result::ErrorClass::ResourceExhausted,
                           WorldKestError::SharedFuelExhausted,
                           "the mod's other calls of the tick spent the steps it may take (kest.mod_fuel_per_tick, "
                           "kest.all_mods_fuel_per_tick)")
                        .error())};
            }
        }
        chunks_.clear();
        lendFrom_.clear();
        std::size_t journalBytes = 0;
        bool tooMany = false;
        const auto kTake = [&](const world::ColumnChunk& chunk) {
            const std::size_t kRows = chunk.entities.size();
            tooMany = tooMany || kRows > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max());
            chunks_.push_back(Chunk{.rows = kRows, .firstColumn = lendFrom_.size()});
            for (const DataColumn& column : columns_) {
                if (column.chunkColumn < 0) {
                    // Entities are read in place; their fields are the engine
                    // module's own, so a program cannot write them.
                    auto* entities = const_cast<world::EntityHandle*>(chunk.entities.data());
                    lendFrom_.push_back(Lent{.world = reinterpret_cast<std::byte*>(entities), .journal = kInPlace});
                } else if (column.writes) {
                    journalBytes = roundUp(journalBytes, column.alignment);
                    lendFrom_.push_back(Lent{.world = chunk.columns[static_cast<std::size_t>(column.chunkColumn)],
                                             .journal = journalBytes});
                    journalBytes += kRows * column.size;
                } else {
                    lendFrom_.push_back(Lent{.world = chunk.columns[static_cast<std::size_t>(column.chunkColumn)],
                                             .journal = kInPlace});
                }
            }
        };
        if (query_.terms().empty() && columns_.empty()) {
            // It asks for no entity: a spawner, a round's clock. Once a tick,
            // and not once for each archetype.
            chunks_.push_back(Chunk{.rows = 0, .firstColumn = 0});
        } else {
            query_.forEachChunk(context.world, kTake);
        }
        if (tooMany) {
            return refuse(result::ErrorClass::OutOfRange,
                          WorldKestError::TooManyRows,
                          "an archetype holds more rows than a Kest count can say");
        }
        if (chunks_.empty()) {
            context.idle = true;
            return {};
        }
        // Each call lends every column, and that is work of its own.
        RAWFRAME_TRY(pay(std::uint64_t{chunks_.size()} * (1 + columns_.size()), fuel));
        // What it scans, copied once for the run's calls: World memory is
        // not lent past the chunk it lies in.
        for (Scan& scan : scans_) {
            scan.values.clear();
            scan.entities.clear();
            scan.holders.forEachChunk(context.world, [&](const world::ColumnChunk& chunk) {
                scan.values.insert(
                    scan.values.end(), chunk.columns[0], chunk.columns[0] + (chunk.entities.size() * scan.size));
                scan.entities.insert(scan.entities.end(), chunk.entities.begin(), chunk.entities.end());
            });
            if (scan.entities.size() > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max())) {
                return refuse(result::ErrorClass::OutOfRange,
                              WorldKestError::TooManyRows,
                              "a scanned component has more holders than a Kest count can say");
            }
        }
        RAWFRAME_TRY(gatherLifecycle(context));
        // The journal per tick, counted across the machine's
        // systems before any is copied.
        if (doorway_->journalTick != context.tick.value) {
            doorway_->journalTick = context.tick.value;
            doorway_->journaled = 0;
            doorway_->operations = 0;
        }
        if (journalBytes > doorway_->journalLimit - doorway_->journaled) {
            return refuse(result::ErrorClass::ResourceExhausted,
                          WorldKestError::JournalExhausted,
                          "the tick's systems would journal more than they may");
        }
        // After the limit, or a mod would pay for what is not copied.
        RAWFRAME_TRY(pay(journalBytes / kCopiedBytesAStep, fuel));
        doorway_->journaled += journalBytes;
        // The journal grows to the largest tick seen and is then reused.
        if (journal_.size() < journalBytes) {
            journal_.resize(journalBytes);
        }
        forEachJournaled([this](const Lent& lent, std::size_t bytes) {
            std::memcpy(journalAt(lent), lent.world, bytes);
        });

        // The doors act on this run's command buffer, and only during it.
        doorway_->context = &context;
        doorway_->lookups = lookups_;
        ++doorway_->run;
        const std::size_t kCommandsBefore = context.commands.size();
        for (KestStaging* each : doorway_->staging) {
            each->begin(context);
        }
        result::Status called;
        const std::uint64_t kSpentBefore = machine_->fuelSpent();
        for (std::size_t at = 0; at < chunks_.size() && called.has_value(); ++at) {
            called = callOnce(chunks_[at], at == 0 ? kest::Fuel::Refill : kest::Fuel::Continue, fuel);
        }
        if (doorway_->sharedFuel != nullptr) {
            doorway_->sharedFuel->take(machine_->fuelSpent() - kSpentBefore);
            if (!called.has_value()) {
                called = std::unexpected{doorway_->sharedFuel->told(std::move(called).error())};
            }
        }
        doorway_->context = nullptr;
        doorway_->lookups = {};
        result::Status kept = keep(context, kCommandsBefore, std::move(called));
        for (KestStaging* each : doorway_->staging) {
            each->end(kept.has_value());
        }
        // What came and went is read once the run that saw it succeeded.
        if (kept.has_value() && !terms_.empty()) {
            context.world.lifecycle().markRead(context.system);
            fresh_ = false;
        }
        return kept;
    }

    /// Makes the system a reader of what its terms watch, on its first run
    /// in this World. A reader the World did not hold yet is fresh: its
    /// first run is given every holder as added.
    [[nodiscard]] result::Status watchLifecycle(world::SystemContext& context) {
        if (terms_.empty() || watching_) {
            return {};
        }
        world::Lifecycle& lifecycle = context.world.lifecycle();
        fresh_ = lifecycle.reader(context.system) == nullptr;
        for (const Term& term : terms_) {
            RAWFRAME_TRY(lifecycle.watch(context.system, term.watch));
        }
        watching_ = true;
        return {};
    }

    /// This run's copy of what came and went, for each term.
    [[nodiscard]] result::Status gatherLifecycle(world::SystemContext& context) {
        if (terms_.empty()) {
            return {};
        }
        const std::span<const world::LifecycleChange> kUnread = context.world.lifecycle().unread(context.system);
        for (Term& term : terms_) {
            term.values.clear();
            term.entities.clear();
            if (fresh_ && term.holders.has_value()) {
                term.holders->forEachChunk(context.world, [&](const world::ColumnChunk& chunk) {
                    term.entities.insert(term.entities.end(), chunk.entities.begin(), chunk.entities.end());
                });
            } else {
                for (const world::LifecycleChange& change : kUnread) {
                    if (change.kind != term.watch.kind || change.component != term.watch.component) {
                        continue;
                    }
                    term.entities.push_back(change.entity);
                    if (term.watch.kind == world::LifecycleKind::Removed) {
                        // A value of another size is none the World keeps for
                        // plain data; it is lent as nought.
                        const std::size_t kAt = term.values.size();
                        term.values.resize(kAt + term.size);
                        if (change.value.size() == term.size) {
                            std::memcpy(term.values.data() + kAt, change.value.data(), term.size);
                        }
                    }
                }
            }
            if (term.entities.size() > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max())) {
                return refuse(result::ErrorClass::OutOfRange,
                              WorldKestError::TooManyRows,
                              "more came or went than a Kest count can say");
            }
        }
        return {};
    }

    /// What a run's calls answered, made the World's when they succeeded
    /// within the tick's operations.
    [[nodiscard]] result::Status
    keep(world::SystemContext& context, std::size_t commandsBefore, result::Status called) noexcept {
        RAWFRAME_TRY(std::move(called));
        // The journal operations per tick, across the machine's
        // systems: past it, this run's commands and writes are discarded.
        const std::size_t kRecorded = context.commands.size() - commandsBefore;
        if (kRecorded > doorway_->operationLimit - doorway_->operations) {
            return refuse(result::ErrorClass::ResourceExhausted,
                          WorldKestError::JournalExhausted,
                          "the tick's systems would record more operations than they may");
        }
        doorway_->operations += kRecorded;

        // Every call succeeded: the journal becomes the World's values.
        forEachJournaled([this](const Lent& lent, std::size_t bytes) {
            std::memcpy(lent.world, journalAt(lent), bytes);
        });
        return {};
    }

    static constexpr std::size_t kInPlace = std::numeric_limits<std::size_t>::max();

    struct Chunk {
        std::size_t rows;
        std::size_t firstColumn;
    };

    /// Where one column of one chunk is lent from: the World in place, or an
    /// offset into the journal.
    struct Lent {
        std::byte* world;
        std::size_t journal;
    };

    template <typename Function> void forEachJournaled(Function&& function) {
        for (const Chunk& chunk : chunks_) {
            for (std::size_t index = 0; index < columns_.size(); ++index) {
                const Lent& lent = lendFrom_[chunk.firstColumn + index];
                if (lent.journal != kInPlace) {
                    function(lent, chunk.rows * columns_[index].size);
                }
            }
        }
    }

    [[nodiscard]] std::byte* journalAt(const Lent& lent) noexcept {
        return journal_.data() + lent.journal;
    }

    [[nodiscard]] result::Status callOnce(const Chunk& chunk, kest::Fuel fuel, std::uint64_t most) {
        std::fill(frame_.begin(), frame_.end(), kest::Value{});
        frame_[0].integer = static_cast<std::int64_t>(chunk.rows);
        lentSlots_.clear();
        std::optional<result::Error> failure;
        const auto kLend =
            [&](std::size_t slot, void* data, std::size_t rows, const std::string& element, std::size_t size) {
                auto handle = machine_->lend(data, static_cast<std::uint32_t>(rows), element, size);
                if (!handle.has_value()) {
                    failure.emplace(std::move(handle).error());
                    return false;
                }
                frame_[slot] = *handle;
                lentSlots_.push_back(slot);
                return true;
            };
        for (std::size_t made = 0; made < columns_.size(); ++made) {
            const Lent& lent = lendFrom_[chunk.firstColumn + made];
            if (!kLend(1 + made,
                       lent.journal == kInPlace ? lent.world : journalAt(lent),
                       chunk.rows,
                       columns_[made].element,
                       columns_[made].size)) {
                break;
            }
        }
        for (std::size_t at = 0; at < scans_.size() && !failure; ++at) {
            Scan& scan = scans_[at];
            const std::size_t kSlot = 1 + columns_.size() + (3 * at);
            const std::size_t kRows = scan.entities.size();
            frame_[kSlot].integer = static_cast<std::int64_t>(kRows);
            // Read only: a program writing what it scanned writes this copy.
            if (!kLend(kSlot + 1, kRows == 0 ? nullptr : scan.values.data(), kRows, scan.element, scan.size) ||
                !kLend(kSlot + 2,
                       kRows == 0 ? nullptr : scan.entities.data(),
                       kRows,
                       std::string{kEntityType},
                       sizeof(world::EntityHandle))) {
                break;
            }
        }
        std::size_t termSlot = 1 + columns_.size() + (3 * scans_.size());
        for (std::size_t at = 0; at < terms_.size() && !failure; ++at) {
            Term& term = terms_[at];
            const std::size_t kRows = term.entities.size();
            frame_[termSlot].integer = static_cast<std::int64_t>(kRows);
            std::size_t next = termSlot + 1;
            // Read only, as a scan is.
            if (term.watch.kind == world::LifecycleKind::Removed &&
                !kLend(next++, kRows == 0 ? nullptr : term.values.data(), kRows, term.element, term.size)) {
                break;
            }
            if (!kLend(next,
                       kRows == 0 ? nullptr : term.entities.data(),
                       kRows,
                       std::string{kEntityType},
                       sizeof(world::EntityHandle))) {
                break;
            }
            termSlot = next + 1;
        }
        if (!failure) {
            auto outcome = machine_->call(entry_, frame_, fuel, most);
            if (outcome.isCancelled()) {
                failure.emplace(refuse(result::ErrorClass::FailedPrecondition,
                                       WorldKestError::Cancelled,
                                       "the Kest machine was cancelled while the system ran")
                                    .error());
            } else if (outcome.isError()) {
                failure.emplace(std::move(outcome).takeError());
            }
        }
        // Lends end whatever happened: the program must hold nothing over
        // World memory once the call is over.
        for (const std::size_t kSlot : lentSlots_) {
            machine_->endLend(frame_[kSlot]);
        }
        if (failure) {
            return std::unexpected<result::Error>{std::move(*failure)};
        }
        return {};
    }

    kest::Machine* machine_;
    Doorway* doorway_;
    KestSystem* instead_ = nullptr;
    kest::Entry entry_;
    world::ColumnQuery query_;
    std::vector<DataColumn> columns_;
    std::vector<schema::ComponentRuntimeId> lookups_;
    std::vector<Scan> scans_;
    std::vector<Term> terms_;
    /// Whether it reads the World's lifecycle yet, and whether its first
    /// run there is still to succeed.
    bool watching_ = false;
    bool fresh_ = false;
    /// The frame's slots lent for the call being made.
    std::vector<std::size_t> lentSlots_;
    std::vector<schema::ComponentRuntimeId> reads_;
    std::vector<schema::ComponentRuntimeId> writes_;
    std::vector<kest::Value> frame_;
    std::vector<Chunk> chunks_;
    std::vector<Lent> lendFrom_;
    std::vector<std::byte> journal_;
};

KestSystems::KestSystems(std::shared_ptr<const kest::Program> program,
                         std::unique_ptr<Doorway> doorway,
                         kest::DoorTable doors,
                         kest::MachineLimits limits,
                         kest::Trust trust,
                         std::unique_ptr<kest::Machine> machine,
                         std::vector<Declared> declared) noexcept
    : program_(std::move(program)), doors_(std::move(doors)), limits_(limits), trust_(trust),
      doorway_(std::move(doorway)), machine_(std::move(machine)), declared_(std::move(declared)) {
}

void KestSystems::showTick(std::uint64_t tick) noexcept {
    doorway_->shownTick = tick;
}

void KestSystems::replacedBy(std::string identity, KestSystems& by) {
    replacements_.emplace_back(std::move(identity), &by);
}

SharedFuel* KestSystems::sharedFuel() noexcept {
    return doorway_->sharedFuel.get();
}

void KestSystems::keepToColumns(bool kept) noexcept {
    doorway_->columnsOnly = kept;
}

result::Status KestSystems::reload(std::shared_ptr<const kest::Program> program) {
    if (program == nullptr) {
        return refuse(result::ErrorClass::InvalidArgument, WorldKestError::EntryMismatch, "a reload needs a program");
    }
    // Every shape the World holds values of must be the same shape.
    const auto kSameShape = [&](std::string_view type) -> result::Status {
        RAWFRAME_TRY_ASSIGN(const kest::TypeLayout kOld, program_->layout(type));
        RAWFRAME_TRY_ASSIGN(const kest::TypeLayout kNew, program->layout(type));
        if (kOld.mark != kNew.mark) {
            return std::unexpected<result::Error>{refuse(result::ErrorClass::FailedPrecondition,
                                                         WorldKestError::ColumnMismatch,
                                                         "a reloaded program changes the shape of a type the World "
                                                         "holds")
                                                      .error()
                                                      .withContext("type", type)};
        }
        return {};
    };
    for (const Doorway::Component& component : doorway_->components) {
        RAWFRAME_TRY(kSameShape(component.kestType));
    }
    for (const Declared& declared : declared_) {
        for (const Declared::Column& column : declared.columns) {
            if (column.entities) {
                RAWFRAME_TRY(kSameShape(kEntityType));
            } else if (column.access == world::Access::Read || column.access == world::Access::Write) {
                RAWFRAME_TRY(kSameShape(column.element));
            }
        }
    }
    RAWFRAME_TRY_ASSIGN(std::unique_ptr<kest::Machine> machine, kest::Machine::start(program, doors_, trust_, limits_));
    std::vector<kest::Entry> entries;
    for (const Declared& declared : declared_) {
        auto entry = machine->entry(declared.entryName);
        if (!entry.has_value()) {
            return std::unexpected<result::Error>{std::move(entry.error()).withContext("system", declared.identity)};
        }
        const kest::Entry kEntry = *entry;
        const auto kData =
            static_cast<std::size_t>(std::ranges::count_if(declared.columns, &carriesData<Declared::Column>));
        if (kEntry.frameSlots != declared.entry.frameSlots ||
            !machine->checkArguments(kEntry, systemArguments(kData, declared.scans.size(), declared.lifecycleKinds()))
                 .has_value()) {
            return ofSystem(refuse(result::ErrorClass::FailedPrecondition,
                                   WorldKestError::EntryMismatch,
                                   "a reloaded system takes other columns than it was declared with")
                                .error(),
                            declared.identity,
                            declared.entryName);
        }
        entries.push_back(kEntry);
    }
    // Everything checked: the swap cannot fail.
    for (std::size_t index = 0; index < declared_.size(); ++index) {
        declared_[index].entry = entries[index];
        if (index < systems_.size()) {
            systems_[index]->retarget(*machine, entries[index]);
        }
    }
    machine_ = std::move(machine);
    program_ = std::move(program);
    return {};
}

KestSystems::~KestSystems() = default;

result::Result<std::unique_ptr<KestSystems>> KestSystems::create(KestSystemsSettings settings) {
    if (settings.program == nullptr) {
        return refuse(
            result::ErrorClass::InvalidArgument, WorldKestError::EntryMismatch, "Kest systems need a program");
    }
    // The doorway first: every door's context points into it.
    auto doorway = std::make_unique<Doorway>();
    doorway->timing = settings.timing;
    doorway->journalLimit = settings.journalBytesPerTick;
    doorway->operationLimit = settings.journalOperationsPerTick;
    doorway->sharedFuel = std::move(settings.sharedFuel);
    doorway->jumpsHeard = settings.jumpsHeard;
    doorway->staging.assign(settings.staging.begin(), settings.staging.end());
    doorway->components.reserve(settings.components.size() + 1);
    for (const KestComponent& component : settings.components) {
        Doorway::Component& added = doorway->components.emplace_back();
        added.doorway = doorway.get();
        added.id = component.component;
        added.kestType = std::string{component.kestType};
        added.entityFields.assign(component.entityFields.begin(), component.entityFields.end());
        const std::string kOwner{doorOwner(added.kestType)};
        added.insertName = kOwner + ".insert";
        added.removeName = kOwner + ".remove";
        added.getName = kOwner + ".get";
        added.hasName = kOwner + ".has";
        added.countName = kOwner + ".count";
        added.entityName = kOwner + ".entity";
    }
    // rawframe.world asks for the persistent identity's insert whether or
    // not the game lists it; any program that lays it out may insert it.
    if (std::ranges::none_of(settings.components,
                             [](const KestComponent& component) {
                                 return component.component == world::Persistent::kComponentTypeId;
                             }) &&
        settings.program->layout("Persistent").has_value()) {
        Doorway::Component& added = doorway->components.emplace_back();
        added.doorway = doorway.get();
        added.id = world::Persistent::kComponentTypeId;
        added.kestType = "Persistent";
        added.insertName = "Persistent.insert";
        added.removeName = "Persistent.remove";
        added.getName = "Persistent.get";
        added.hasName = "Persistent.has";
        added.countName = "Persistent.count";
        added.entityName = "Persistent.entity";
        added.optional = true;
    }
    for (const KestPrefab& prefab : settings.prefabs) {
        doorway->prefabs.push_back(Doorway::Prefab{.prefab = prefab, .runtimes = {}, .descriptors = {}});
    }
    kest::DoorTable doors = std::move(settings.doors);
    RAWFRAME_TRY(doors.add(kest::Door{
        .name = "World.create", .function = &createDoor, .context = doorway.get(), .gives = kEntityParameter}));
    RAWFRAME_TRY(doors.add(kest::Door{
        .name = "World.destroy", .function = &destroyDoor, .context = doorway.get(), .takes = kEntityParameter}));
    RAWFRAME_TRY(doors.add(kest::Door{
        .name = "World.jumped", .function = &jumpedDoor, .context = doorway.get(), .takes = kEntityParameter}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Scene.spawn",
                                      .function = &spawnDoor,
                                      .context = doorway.get(),
                                      .takes = kPrefabParameter,
                                      .gives = kEntityParameter}));
    // The tick the running system simulates, the server's or the one a
    // client predicts: nothing a program may not know.
    RAWFRAME_TRY(doors.add(kest::Door{.name = "World.tick",
                                      .function = &tickDoor,
                                      .context = doorway.get(),
                                      .gives = kU64,
                                      .safeForUntrusted = true}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Random.below",
                                      .function = &belowDoor,
                                      .context = doorway.get(),
                                      .takes = kStreamAndBound,
                                      .gives = kU32}));
    RAWFRAME_TRY(doors.add(kest::Door{.name = "Random.below64",
                                      .function = &below64Door,
                                      .context = doorway.get(),
                                      .takes = kStreamAndWideBound,
                                      .gives = kU64}));
    RAWFRAME_TRY(doors.add(kest::Door{
        .name = "Random.unit", .function = &unitDoor, .context = doorway.get(), .takes = kStream, .gives = kF64}));
    for (Doorway::Component& component : doorway->components) {
        if (!ownsDoors(settings.components, component.kestType)) {
            continue;
        }
        component.insertTakes[1] = kest::Parameter{kest::Slot::Value, component.kestType};
        RAWFRAME_TRY(doors.add(kest::Door{.name = component.insertName,
                                          .function = &insertDoor,
                                          .context = &component,
                                          .takes = component.insertTakes}));
        RAWFRAME_TRY(doors.add(kest::Door{
            .name = component.removeName, .function = &removeDoor, .context = &component, .takes = kEntityParameter}));
        // A lookup only reads a component the running system declared, of
        // a live entity, within its size.
        component.getGives[0] = kest::Parameter{kest::Slot::Value, component.kestType};
        RAWFRAME_TRY(doors.add(kest::Door{.name = component.getName,
                                          .function = &getDoor,
                                          .context = &component,
                                          .takes = kEntityParameter,
                                          .gives = component.getGives,
                                          .safeForUntrusted = true}));
        RAWFRAME_TRY(doors.add(kest::Door{.name = component.hasName,
                                          .function = &hasDoor,
                                          .context = &component,
                                          .takes = kEntityParameter,
                                          .gives = kBool,
                                          .safeForUntrusted = true}));
        RAWFRAME_TRY(doors.add(kest::Door{.name = component.countName,
                                          .function = &countDoor,
                                          .context = &component,
                                          .gives = kI32,
                                          .safeForUntrusted = true}));
        RAWFRAME_TRY(doors.add(kest::Door{.name = component.entityName,
                                          .function = &entityDoor,
                                          .context = &component,
                                          .takes = kI32,
                                          .gives = kEntityParameter,
                                          .safeForUntrusted = true}));
    }

    RAWFRAME_TRY(sayWhoShares(*settings.program, doors, settings.components));
    RAWFRAME_TRY_ASSIGN(std::unique_ptr<kest::Machine> machine,
                        kest::Machine::start(settings.program, doors, settings.trust, settings.limits));
    std::vector<Declared> declared;
    declared.reserve(settings.systems.size());
    for (const KestSystemDeclaration& system : settings.systems) {
        auto entry = machine->entry(system.entry);
        if (!entry.has_value()) {
            return std::unexpected<result::Error>{std::move(entry.error()).withContext("system", system.identity)};
        }
        const kest::Entry kEntry = *entry;
        Declared copy{.identity = std::string{system.identity},
                      .phase = system.phase,
                      .entryName = std::string{system.entry},
                      .entry = kEntry,
                      .columns = {},
                      .after = {system.after.begin(), system.after.end()},
                      .before = {system.before.begin(), system.before.end()},
                      .randomStreams = {system.randomStreams.begin(), system.randomStreams.end()},
                      .lookups = {system.lookups.begin(), system.lookups.end()},
                      .scans = {},
                      .lifecycle = {},
                      .replaces = system.replaces,
                      .afterViews = {},
                      .beforeViews = {},
                      .streamViews = {}};
        std::size_t data = 0;
        for (const KestColumn& column : system.columns) {
            if (carriesData(column)) {
                ++data;
                RAWFRAME_TRY(settings.program->layout(column.entities ? kEntityType : column.element));
            }
            copy.columns.push_back(Declared::Column{.component = column.component,
                                                    .element = std::string{column.element},
                                                    .access = column.access,
                                                    .entities = column.entities});
        }
        for (const KestScan& kScan : system.scans) {
            RAWFRAME_TRY(settings.program->layout(kScan.kestType));
            copy.scans.emplace_back(kScan.component, std::string{kScan.kestType});
        }
        for (const KestLifecycleTerm& kTerm : system.lifecycle) {
            if (kTerm.kind == world::LifecycleKind::Removed) {
                RAWFRAME_TRY(settings.program->layout(kTerm.kestType));
            }
            copy.lifecycle.push_back(Declared::Term{
                .kind = kTerm.kind, .component = kTerm.component, .element = std::string{kTerm.kestType}});
        }
        // The count, then one array per data column, then three slots per
        // scan, then each lifecycle term's; an answer, if any, is one slot
        // and fits over the count.
        const std::size_t kScans = system.scans.size();
        const std::vector<world::LifecycleKind> kTerms = copy.lifecycleKinds();
        if (kEntry.frameSlots != 1 + data + (3 * kScans) + slotsOf(kTerms) ||
            !machine->checkArguments(kEntry, systemArguments(data, kScans, kTerms)).has_value()) {
            return ofSystem(withParameters(refuse(result::ErrorClass::InvalidArgument,
                                                  WorldKestError::EntryMismatch,
                                                  "a system's function does not take what the system gives it")
                                               .error(),
                                           system),
                            system.identity,
                            system.entry);
        }
        declared.push_back(std::move(copy));
    }
    for (Declared& copy : declared) {
        copy.afterViews.assign(copy.after.begin(), copy.after.end());
        copy.beforeViews.assign(copy.before.begin(), copy.before.end());
        copy.streamViews.assign(copy.randomStreams.begin(), copy.randomStreams.end());
    }
    return std::make_unique<KestSystems>(std::move(settings.program),
                                         std::move(doorway),
                                         std::move(doors),
                                         settings.limits,
                                         settings.trust,
                                         std::move(machine),
                                         std::move(declared));
}

result::Status KestSystems::declareSystems(const schema::SchemaRegistry& registry,
                                           std::vector<world::SystemDeclaration>& systems) noexcept {
    const auto kShaped = [this](const schema::ComponentDescriptor& descriptor,
                                std::string_view element) -> result::Status {
        RAWFRAME_TRY_ASSIGN(const kest::TypeLayout kLayout, program_->layout(element));
        if (!descriptor.plainData || descriptor.size != kLayout.size || descriptor.alignment != kLayout.alignment) {
            return refuse(result::ErrorClass::InvalidArgument,
                          WorldKestError::ColumnMismatch,
                          "a Kest column's component is not plain data shaped like its Kest type");
        }
        return {};
    };
    doorway_->jumps = nullptr;
    if (const auto kJumps = registry.find(world::Jumps::kComponentTypeId)) {
        doorway_->jumpsRuntime = *kJumps;
        doorway_->jumps = &registry.descriptor(*kJumps);
    }
    for (Doorway::Component& component : doorway_->components) {
        if (component.optional && !registry.find(component.id).has_value()) {
            component.descriptor = nullptr;
            component.holders.reset();
            continue;
        }
        RAWFRAME_TRY_ASSIGN(component.runtime, registry.find(component.id));
        component.descriptor = &registry.descriptor(component.runtime);
        const std::array<world::ColumnTerm, 1> kHeld = {world::ColumnTerm{component.runtime, world::Access::With}};
        RAWFRAME_TRY_ASSIGN(component.holders, world::ColumnQuery::resolve(kHeld, registry));
        RAWFRAME_TRY(kShaped(*component.descriptor, component.kestType));
        component.scratch.resize(component.descriptor->size);
    }
    for (Doorway::Prefab& prefab : doorway_->prefabs) {
        prefab.runtimes.clear();
        prefab.descriptors.clear();
        doorway_->prefabMade.reserve(std::max(doorway_->prefabMade.capacity(), prefab.prefab.entities.size()));
        for (const KestPrefab::Entity& entity : prefab.prefab.entities) {
            for (const KestPrefab::Part& part : entity.parts) {
                doorway_->prefabScratch.reserve(std::max(doorway_->prefabScratch.capacity(), part.value.size()));
                doorway_->prefabOffsets.reserve(std::max(doorway_->prefabOffsets.capacity(), part.references.size()));
            }
            std::vector<schema::ComponentRuntimeId>& runtimes = prefab.runtimes.emplace_back();
            std::vector<const schema::ComponentDescriptor*>& descriptors = prefab.descriptors.emplace_back();
            for (const KestPrefab::Part& part : entity.parts) {
                RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kRuntime, registry.find(part.component));
                runtimes.push_back(kRuntime);
                descriptors.push_back(&registry.descriptor(kRuntime));
            }
        }
    }
    // A World that starts again gets systems of its own: queries serve one
    // World.
    systems_.clear();
    for (const Declared& declared : declared_) {
        std::vector<world::ColumnTerm> terms;
        std::vector<KestSystem::DataColumn> data;
        int chunkColumns = 0;
        for (const Declared::Column& column : declared.columns) {
            if (column.entities) {
                data.push_back(KestSystem::DataColumn{.element = std::string{kEntityType},
                                                      .size = sizeof(world::EntityHandle),
                                                      .alignment = alignof(world::EntityHandle),
                                                      .writes = false,
                                                      .chunkColumn = -1});
                continue;
            }
            RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kId, registry.find(column.component));
            terms.push_back(world::ColumnTerm{.component = kId, .access = column.access});
            if (column.access != world::Access::Read && column.access != world::Access::Write) {
                continue;
            }
            const schema::ComponentDescriptor& descriptor = registry.descriptor(kId);
            RAWFRAME_TRY(kShaped(descriptor, column.element));
            data.push_back(KestSystem::DataColumn{.element = column.element,
                                                  .size = descriptor.size,
                                                  .alignment = descriptor.alignment,
                                                  .writes = column.access == world::Access::Write,
                                                  .chunkColumn = chunkColumns++});
        }
        RAWFRAME_TRY_ASSIGN(world::ColumnQuery query, world::ColumnQuery::resolve(terms, registry));
        std::vector<schema::ComponentRuntimeId> lookups;
        for (const schema::ComponentTypeId kLookup : declared.lookups) {
            RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kId, registry.find(kLookup));
            // Its own writes are journaled until the run ends, so a lookup
            // of what it writes would read the value from before them.
            if (std::ranges::contains(query.writes(), kId)) {
                return refuse(result::ErrorClass::InvalidArgument,
                              WorldKestError::ColumnMismatch,
                              "a Kest system looks up a component it writes");
            }
            lookups.push_back(kId);
        }
        std::vector<KestSystem::Scan> scans;
        for (const auto& [kComponent, kElement] : declared.scans) {
            RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kId, registry.find(kComponent));
            if (std::ranges::contains(query.writes(), kId)) {
                return refuse(result::ErrorClass::InvalidArgument,
                              WorldKestError::ColumnMismatch,
                              "a Kest system scans a component it writes");
            }
            const schema::ComponentDescriptor& descriptor = registry.descriptor(kId);
            RAWFRAME_TRY(kShaped(descriptor, kElement));
            const std::array<world::ColumnTerm, 1> kHolders = {world::ColumnTerm{kId, world::Access::Read}};
            RAWFRAME_TRY_ASSIGN(world::ColumnQuery holders, world::ColumnQuery::resolve(kHolders, registry));
            scans.push_back(KestSystem::Scan{.holders = std::move(holders),
                                             .component = kId,
                                             .element = kElement,
                                             .size = descriptor.size,
                                             .values = {},
                                             .entities = {}});
        }
        std::vector<KestSystem::Term> lifecycleTerms;
        for (const Declared::Term& kTerm : declared.lifecycle) {
            KestSystem::Term& term =
                lifecycleTerms.emplace_back(KestSystem::Term{.watch = {.kind = kTerm.kind, .component = std::nullopt},
                                                             .holders = std::nullopt,
                                                             .element = {},
                                                             .size = 0,
                                                             .values = {},
                                                             .entities = {}});
            if (kTerm.kind == world::LifecycleKind::Destroyed) {
                continue;
            }
            RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kId, registry.find(kTerm.component));
            term.watch.component = kId;
            if (kTerm.kind == world::LifecycleKind::Added) {
                const std::array<world::ColumnTerm, 1> kHolders = {world::ColumnTerm{kId, world::Access::Read}};
                RAWFRAME_TRY_ASSIGN(world::ColumnQuery holders, world::ColumnQuery::resolve(kHolders, registry));
                term.holders.emplace(std::move(holders));
                continue;
            }
            const schema::ComponentDescriptor& descriptor = registry.descriptor(kId);
            if (!descriptor.plainData) {
                return refuse(result::ErrorClass::InvalidArgument,
                              WorldKestError::ColumnMismatch,
                              "a Kest system learns of the removal of plain data alone");
            }
            RAWFRAME_TRY(kShaped(descriptor, kTerm.element));
            term.element = kTerm.element;
            term.size = descriptor.size;
        }
        auto system = std::make_unique<KestSystem>(*machine_,
                                                   *doorway_,
                                                   declared.entry,
                                                   std::move(query),
                                                   std::move(data),
                                                   std::move(lookups),
                                                   std::move(scans),
                                                   std::move(lifecycleTerms));
        if (const auto kBy =
                std::ranges::find(replacements_, declared.identity, &decltype(replacements_)::value_type::first);
            kBy != replacements_.end()) {
            KestSystems& by = *kBy->second;
            const auto kOther = std::ranges::find(by.declared_, declared.identity, &Declared::identity);
            const auto kPlace = static_cast<std::size_t>(kOther - by.declared_.begin());
            if (kPlace >= by.systems_.size()) {
                return refuse(result::ErrorClass::FailedPrecondition,
                              WorldKestError::EntryMismatch,
                              "a system is replaced by one that was not made before it");
            }
            system->replacedBy(*by.systems_[kPlace]);
        }
        if (declared.replaces) {
            systems_.push_back(std::move(system));
            continue;
        }
        systems.push_back(world::SystemDeclaration{.identity = declared.identity,
                                                   .phase = declared.phase,
                                                   .reads = system->reads(),
                                                   .writes = system->writes(),
                                                   .after = declared.afterViews,
                                                   .before = declared.beforeViews,
                                                   .randomStreams = declared.streamViews,
                                                   .system = system.get()});
        systems_.push_back(std::move(system));
    }
    return {};
}

} // namespace rawframe::world_kest
