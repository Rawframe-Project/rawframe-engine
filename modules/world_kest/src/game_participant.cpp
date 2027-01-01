#include "admission.h"
#include "analyses.h"
#include "animation_doors.h"
#include "animation_plan.h"
#include "command_doors.h"
#include "effect_doors.h"
#include "game_debugging.h"
#include "game_files_participant.h"
#include "game_persistence.h"
#include "game_plans.h"
#include "game_scenes.h"
#include "message_doors.h"
#include "mod_handlers.h"
#include "mod_services.h"
#include "navigation.h"
#include "physics_doors.h"
#include "physics_facts.h"
#include "predictor.h"
#include "presentation.h"
#include "queue_doors.h"
#include "rawframe/base/platform.h"
#include "rawframe/base/sha256.h"
#include "rawframe/composition/composition.h"
#include "rawframe/kest/errors.h"
#include "rawframe/physics2d/components.h"
#include "rawframe/physics2d/physics.h"
#include "rawframe/physics3d/components.h"
#include "rawframe/physics3d/physics.h"
#include "rawframe/world_kest/errors.h"
#include "rawframe/world_kest/game.h"
#include "rawframe/world_kest/game_files.h"
#include "rawframe/world_kest/kest_systems.h"
#include "rawframe/world_kest/layouts.h"
#include "rawframe/world_kest/log_doors.h"
#include "rawframe/world_kest/registrar.h"
#include "rawframe/world_kest/replication.h"
#include "rawframe/world_kest/settings.h"
#include "rawframe/world_replication/perception.h"
#include "rawframe/world_replication/plan.h"
#include "rawframe/world_runtime/checkpoint.h"
#include "rawframe/world_runtime/debugging.h"
#include "rawframe/world_runtime/picking.h"
#include "rawframe/world_runtime/save.h"
#include "scene_follower.h"
#include "sequences.h"
#include "server_systems.h"
#include "splines.h"
#include "timers.h"
#include "waypoints.h"
#include "winds.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>

#if RAWFRAME_FILE_SYSTEM
#include <filesystem>
#endif

namespace rawframe::world_kest {

namespace {

/// How what hangs by an `Attach` finds its `Pose`: as the physics places it.
template <typename Attach, typename Pose> [[nodiscard]] world_replication::Fastening fasteningOf() noexcept {
    return {.attachment = Attach::kComponentTypeId,
            .pose = Pose::kComponentTypeId,
            .carrierOf =
                [](const std::byte* attachment) noexcept {
                    Attach attach;
                    std::memcpy(&attach, attachment, sizeof attach);
                    return attach.parent;
                },
            .place =
                [](const std::byte* carrier, const std::byte* attachment, std::byte* pose) noexcept {
                    Attach attach;
                    Pose parent;
                    std::memcpy(&attach, attachment, sizeof attach);
                    std::memcpy(&parent, carrier, sizeof parent);
                    const Pose kPlaced = placed(parent, attach);
                    std::memcpy(pose, &kPlaced, sizeof kPlaced);
                }};
}

constexpr std::string_view kIdentity = "rawframe.world_kest.game";
constexpr std::string_view kNeeds[] = {world_runtime::kSimulation.name, kGameFiles.name};
constexpr std::string_view kProvides[] = {world_replication::kReplicationPlan.name,
                                          world_runtime::kCheckpointPlan.name,
                                          world_runtime::kSavePlan.name,
                                          physics2d::kPhysics2DPlan.name,
                                          physics3d::kPhysics3DPlan.name,
                                          world_animation::kAnimationPlan.name,
                                          world_runtime::kComponentFields.name,
                                          world_runtime::kPicking.name,
                                          world_runtime::kDebugging.name,
                                          kPresentationPlan.name,
                                          kClientStatics.name};
/// A presenting client's machine: its heap, and the fuel of one call.
constexpr kest::MachineLimits kPresentationLimits{.heapBytes = std::size_t{4} << 20U, .fuelPerCall = 1'000'000};

constexpr diagnostics::EventIdentity kGameLoaded{"world_kest", "game_loaded"};
constexpr diagnostics::EventIdentity kGameSets{"world_kest", "game_settings"};
constexpr diagnostics::EventIdentity kGameReloaded{"world_kest", "game_reloaded"};
constexpr diagnostics::EventIdentity kReloadRefused{"world_kest", "game_reload_refused"};
#if RAWFRAME_FILE_SYSTEM
constexpr diagnostics::EventIdentity kSceneFollowed{"world_kest", "scene_followed"};
constexpr diagnostics::EventIdentity kSceneRefused{"world_kest", "scene_refused"};
#endif
constexpr diagnostics::EventIdentity kAdmissionFailed{"world_kest", "admission_rule_failed"};
constexpr diagnostics::EventIdentity kModParts{"world_kest", "mod_fuel"};
constexpr diagnostics::EventIdentity kModPutAside{"world_kest", "mod_put_aside"};
constexpr diagnostics::EventIdentity kKestSummary{"world_kest", "kest_summary"};

#if RAWFRAME_FILE_SYSTEM
/// The newest modification among the `.kest` files beside the program, or
/// nullopt when the directory cannot be read.
std::optional<std::filesystem::file_time_type> newestSource(const std::filesystem::path& directory) {
    std::error_code error;
    std::filesystem::directory_iterator entries{directory, error};
    if (error) {
        return std::nullopt;
    }
    std::optional<std::filesystem::file_time_type> newest;
    for (const std::filesystem::directory_entry& entry : entries) {
        if (entry.path().extension() != ".kest") {
            continue;
        }
        const auto kWritten = entry.last_write_time(error);
        if (!error && (!newest || kWritten > *newest)) {
            newest = kWritten;
        }
    }
    return newest;
}
#endif

std::unexpected<result::Error> refuse(result::ErrorClass errorClass, WorldKestError error, std::string_view why) {
    return result::fail(errorClass, kWorldKestDomain, code(error), why);
}

/// The loaded game. Everything the registry and the systems borrow (names,
/// declarations) lives here, and this participant lives as long as the World.
class GameParticipant final : public composition::Participant,
                              public world_replication::ReplicationPlan,
                              public world_runtime::CheckpointPlan,
                              public world_runtime::SavePlan,
                              public physics2d::Physics2DPlan,
                              public physics3d::Physics3DPlan,
                              public world_animation::AnimationPlan,
                              public world_runtime::ComponentFields,
                              public world_runtime::Picking,
                              public PresentationPlan {
public:
    GameParticipant() noexcept = default;

    result::Status load(composition::ParticipantContext& context, const GameFiles& files) {
        const composition::Configuration& configuration = context.configuration();
        RAWFRAME_TRY_ASSIGN(simulation_, context.capability(world_runtime::kSimulation));
        files_ = &files;
        analyses_ = std::make_shared<const GameAnalyses>(files.analyses());
        timing_ = std::make_unique<KestTiming>(context.machineClock());
        game_ = files.description();
        RAWFRAME_TRY_ASSIGN(reloadEvery_, configuration.unsignedInteger("kest.reload_every", 0));
        const auto kPlanOnly = configuration.text("kest.plan_only");
        if (kPlanOnly.has_value() && *kPlanOnly != "true" && *kPlanOnly != "false") {
            return refuse(
                result::ErrorClass::InvalidArgument, WorldKestError::UnknownName, "kest.plan_only is true or false");
        }
        planOnly_ = kPlanOnly == "true";
        RAWFRAME_TRY_ASSIGN(logSettings_, readLogSettings(configuration));
#if RAWFRAME_FILE_SYSTEM
        if (files.directory()) {
            sourcesWritten_ = newestSource(*files.directory());
        }
#endif
        auto program = files.compileAlone(game_.program);
        if (!program.has_value()) {
            // The compiler's first diagnostic is on the error already.
            return std::unexpected<result::Error>{std::move(program).error().withContext("program", game_.program)};
        }
        program_ = std::move(*program);

        RAWFRAME_TRY(boundedTypes(game_, *program_));
        for (const GameComponent& component : game_.components) {
            RAWFRAME_TRY_ASSIGN(kest::TypeLayout layout, componentLayout(game_, *program_, component));
            descriptors_.push_back(schema::ComponentDescriptor{.id = component.id,
                                                               .name = component.name,
                                                               .size = layout.size,
                                                               .alignment = layout.alignment,
                                                               .plainData = true,
                                                               .operations = {}});
            if (!planOnly_) {
                RAWFRAME_TRY(simulation_->addComponent(descriptors_.back()));
            }
            layouts_.push_back(std::move(layout));
        }
        fieldSets_ = componentFieldSets(game_, layouts_);
        const GameScenes& kScenes = sceneReader_.emplace(game_, layouts_);
        // One sum for all that the game's scenes and spawns make.
        scene::ResolvedScenes kept;
        RAWFRAME_TRY(kScenes.addScenes(files, kept, game_.spawns, references_, &sceneRanges_));
        RAWFRAME_TRY(kScenes.addScatters(files, kept, game_.spawns, references_));
        RAWFRAME_TRY(kScenes.addModScenes(files, kept, game_.spawns));
        RAWFRAME_TRY(kScenes.takeValues(game_.spawns, kept));
        RAWFRAME_TRY(kScenes.addPrefabs(files, kept, prefabs_));
        RAWFRAME_TRY(planReplication(files.digest()));
        for (const content::BuildReference& build : files.modBuilds()) {
            mods_.push_back(world_snapshot::CheckpointMod{.subject = build.subject, .version = build.version});
        }
        RAWFRAME_TRY(planPrediction(configuration));
        RAWFRAME_TRY_ASSIGN(interest_, interestOf(game_, layouts_));
        // Bodies reach from their poses, so only an interest measured from
        // a pose measures to their shapes.
        if (interest_.has_value()) {
            bodyReach_.flat = interest_->position == physics2d::Pose2D::kComponentTypeId;
            bodyReach_.solid = interest_->position == physics3d::Pose3D::kComponentTypeId;
        }
        RAWFRAME_TRY(planPhysics());
        // A process that plays elsewhere animates the World it mirrors.
        RAWFRAME_TRY_ASSIGN(animation_, animationSettings(files, layouts_));
        RAWFRAME_TRY_ASSIGN(interpolated_,
                            replicatedAmong(game_, game_.interpolated, "an interpolated component replicates"));
        RAWFRAME_TRY_ASSIGN(own_, replicatedAmong(game_, game_.own, "a component kept to its holder replicates"));
        RAWFRAME_TRY_ASSIGN(persistence_, planPersistence(game_, layouts_));
        // Both sides declare the game's message lane, so a process that
        // plays elsewhere measures the messages too. These systems,
        // where they run, run where the World is authoritative: what they
        // send goes out after the tick.
        RAWFRAME_TRY_ASSIGN(messages_, MessageDoors::create(game_, *program_, MessageDoors::Role::Send));
        for (const GameMessage& message : game_.messages) {
            messageDeliveries_.push_back(message.delivery);
        }
        for (const GameCommand& command : game_.commands) {
            commandDeliveries_.push_back(command.delivery);
        }
        // And the command lane, by the commands' sizes.
        RAWFRAME_TRY_ASSIGN(commands_, CommandDoors::create(game_, *program_, CommandDoors::Role::Read));
        // And its queues between systems, by their types' sizes.
        RAWFRAME_TRY_ASSIGN(queues_, QueueDoors::create(game_, *program_));
        if (planOnly_) {
            // A process that plays the game elsewhere needs what replicates,
            // not the game running here.
            return {};
        }

        planned_.plan(game_, *program_, layouts_);
        std::vector<std::size_t> sizes;
        for (const kest::TypeLayout& layout : layouts_) {
            sizes.push_back(layout.size);
        }
        modServices_ = std::make_unique<ModServices>(game_, sizes);
        // A server presents nothing: its effect doors keep nothing.
        effects_ = std::make_unique<EffectDoors>(game_, false);
        log_ = std::make_unique<GameLog>(logSettings_);
        staging_ = {messages_.get(),
                    commands_.get(),
                    queues_.get(),
                    log_.get(),
                    &doorContext_.held,
                    modServices_.get(),
                    nullptr};
        for (const GameEffect& effect : game_.effects) {
            effectClasses_.push_back(effect.effectClass);
        }
        // Splines its programs follow, measured from their points.
        RAWFRAME_TRY(planSplines());
        // Sequences it plays, and the events they fire.
        RAWFRAME_TRY(planSequences());
        // Lifespans and timers it counts.
        RAWFRAME_TRY(planTimers());
        // The server bakes the navmesh its programs ask the way across.
        if (game_.navigation.has_value()) {
            navmesh_ = std::make_unique<GameNavmesh>(*game_.navigation);
            navmesh_->attach(doorContext_.queries3d);
        }
        // And its tilemaps as grids, each made on its first asking.
        grids_ = std::make_unique<GameGrids>(files_->tilemaps());
        navigationTicks_ = std::make_unique<NavigationTicks>(navmesh_.get(), grids_.get());
        staging_.back() = navigationTicks_.get();
        // And the graph its waypoints make, where it places any.
        if (game_.waypoints) {
            waypoints_ = std::make_unique<GameWaypoints>();
        }
        winds_ = GameWinds::of(game_);
        kest::DoorTable doors;
        // Without a navmesh, rawframe.navigation's programs are told there is
        // no way.
        RAWFRAME_TRY(addServerDoors(doors,
                                    game_,
                                    ServerDoors{.mods = *modServices_,
                                                .effects = *effects_,
                                                .messages = *messages_,
                                                .commands = *commands_,
                                                .queues = *queues_,
                                                .log = *log_,
                                                .animation = &animationDoors_,
                                                .physics = &doorContext_,
                                                .splines = splines_.get(),
                                                .sequences = sequences_.get(),
                                                .analyses = analyses_.get(),
                                                .navmesh = navmesh_.get(),
                                                .grids = grids_.get(),
                                                .waypoints = waypoints_.get(),
                                                .winds = winds_.get()}));
        if (winds_ != nullptr && physics3d_.has_value()) {
            physics3d_->air = winds_->field();
        }
        if (winds_ != nullptr && physics2d_.has_value()) {
            physics2d_->air = winds_->field();
        }
        const Settings kSettings{configuration, game_.settings};
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kHeap, kSettings.unsignedInteger("kest.heap_bytes", 64U << 20U));
        // Half a million steps end a system that runs away, at the same place on
        // every machine: after some 15 ms of common code here, and 75 ms of the
        // dearest. That bounds no tick, and need not, since the game's own
        // program is trusted. The busiest systems known take a few tens of
        // thousands.
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kFuel, kSettings.unsignedInteger("kest.fuel_per_system", 500'000));
        RAWFRAME_TRY_ASSIGN(systems_,
                            KestSystems::create(KestSystemsSettings{
                                .program = program_,
                                .doors = std::move(doors),
                                .components = planned_.components(),
                                .prefabs = prefabs_,
                                .limits = {.heapBytes = static_cast<std::size_t>(kHeap), .fuelPerCall = kFuel},
                                .systems = planned_.systems(),
                                .timing = timing_.get(),
                                .staging = staging_}));
        if (!game_.admission.empty()) {
            RAWFRAME_TRY_ASSIGN(const std::uint64_t kAdmissionHeap,
                                kSettings.unsignedInteger("kest.admission_heap_bytes", 1U << 20U));
            RAWFRAME_TRY_ASSIGN(const std::uint64_t kAdmissionFuel,
                                kSettings.unsignedInteger("kest.admission_fuel", 100'000));
            admissionLimits_ = kest::MachineLimits{.heapBytes = static_cast<std::size_t>(kAdmissionHeap),
                                                   .fuelPerCall = kAdmissionFuel};
            RAWFRAME_TRY_ASSIGN(admission_,
                                KestAdmission::create(program_, game_.admission, systems_->doors(), admissionLimits_));
        }
        // Each taken mod's handlers on a machine of its own.
        // Nought: what its steps can walk.
        RAWFRAME_TRY_ASSIGN(modHeapBytes_, configuration.unsignedInteger("kest.mod_heap_bytes", 0));
        // One number says it all unless the others are set: a mod may take what
        // all may, and a handler what its mod may, whatever number of them the
        // game's points ask for.
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kModsTick,
                            configuration.unsignedInteger("kest.all_mods_fuel_per_tick", kModStepsATick));
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kModTick,
                            configuration.unsignedInteger("kest.mod_fuel_per_tick", kModsTick));
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kModFuel,
                            configuration.unsignedInteger("kest.mod_fuel_per_handler", kModTick));
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kModSpent, configuration.unsignedInteger("kest.mod_spent_ticks", 60));
        RAWFRAME_TRY_ASSIGN(
            modHandlers_,
            modHandlers(game_,
                        layouts_,
                        files,
                        kest::MachineLimits{.heapBytes = static_cast<std::size_t>(std::min<std::uint64_t>(
                                                modHeapBytes_, std::numeric_limits<std::size_t>::max())),
                                            .fuelPerCall = kModFuel},
                        ModTickLimits{.fuel = kModTick,
                                      .all = kModsTick,
                                      .mostSpent = static_cast<std::uint32_t>(std::min<std::uint64_t>(
                                          kModSpent, std::numeric_limits<std::uint32_t>::max()))},
                        modFuel_,
                        timing_.get()));
        for (const std::unique_ptr<KestSystems>& handlers : modHandlers_) {
            RAWFRAME_TRY(simulation_->addSystems(*handlers));
        }
        if (!modHandlers_.empty()) {
            RAWFRAME_TRY(simulation_->addCheckpointPart(modFuel_));
        }
        RAWFRAME_TRY(modServices_->bind(files.modPrograms(), modHandlers_));
        for (std::size_t at = 0; at < files.modPrograms().size(); ++at) {
            const GameModProgram& modProgram = files.modPrograms()[at];
            // A system a mod replaces runs the mod's function instead, on the
            // mod's machine, and its own again once the mod is put aside.
            for (const ModReplacement& replacement : modProgram.replacements) {
                const auto kPoint = std::ranges::find(game_.mods.points, replacement.point, &GameExtensionPoint::name);
                systems_->replacedBy(kPoint->accepts, *modHandlers_[at]);
            }
            modHandlerCount_ += modProgram.handlers.size();
            modProviderCount_ += modProgram.providers.size();
            modReplacementCount_ += modProgram.replacements.size();
        }
        if (navmesh_ != nullptr) {
            RAWFRAME_TRY(simulation_->addSystems(*navmesh_));
        }
        if (waypoints_ != nullptr) {
            RAWFRAME_TRY(simulation_->addSystems(*waypoints_));
        }
        if (winds_ != nullptr) {
            RAWFRAME_TRY(simulation_->addSystems(*winds_));
        }
        if (splines_ != nullptr) {
            RAWFRAME_TRY(simulation_->addSystems(*splines_));
        }
        if (sequences_ != nullptr) {
            RAWFRAME_TRY(simulation_->addSystems(*sequences_));
        }
        if (timers_ != nullptr) {
            RAWFRAME_TRY(simulation_->addSystems(*timers_));
        }
        debugging_.attach(systems_->machine());
        // Time a breakpoint holds a tick is not owed.
        debugging_.tellStood(context.clock(), [this](execution::MonotonicDuration stood) {
            simulation_->excuse(stood);
        });
        return simulation_->addSystems(*systems_);
    }

    result::Status start(composition::ParticipantContext& context) noexcept override {
        emitter_ = context.emitter();
        timeline_ = context.timeline();
        context_ = &context;
        // A client's too, where the picture's stand.
        tellSettings(context.configuration());
        if (simulation_ == nullptr || planOnly_) {
            return {};
        }
        if (modFuel_.mods() != 0) {
            emitter_.log(
                diagnostics::Severity::Info,
                kModParts,
                "each mod may take an even part of a tick's steps for mods",
                {diagnostics::field("mods", std::uint64_t{modFuel_.mods()}),
                 diagnostics::field("stepsATick", modFuel_.perTick()),
                 diagnostics::field("heapBytes", modHeapBytes_ != 0 ? modHeapBytes_ : modHeapBytes(modFuel_.perTick())),
                 // What its handlers may write of it, as it is copied.
                 diagnostics::field(
                     "writtenBytesATick",
                     std::min<std::uint64_t>(modFuel_.perTick() * kCopiedBytesAStep, kMaximumJournalBytes))});
        }
        world::World& world = *simulation_->world();
        // Its queues, empty; a restored World brings its own.
        for (world::QueueDeclaration& declaration : queues_->declarations()) {
            RAWFRAME_TRY(world.queues().declare(std::move(declaration)));
        }
        // Every entity first, so a scene's references have something to
        // name; then each one's components, references written in.
        std::vector<std::vector<world::EntityHandle>> made(game_.spawns.size());
        for (std::size_t index = 0; index < game_.spawns.size(); ++index) {
            for (std::uint32_t count = 0; count < game_.spawns[index].count; ++count) {
                RAWFRAME_TRY_ASSIGN(const world::EntityHandle kEntity, world.create());
                made[index].push_back(kEntity);
            }
        }
        std::size_t spawned = 0;
        std::vector<SpawnValues> authored(game_.spawns.size());
        for (std::size_t index = 0; index < game_.spawns.size(); ++index) {
            RAWFRAME_TRY_ASSIGN(SpawnValues spawnedValues, spawnValues(game_.spawns[index]));
            for (const SceneReference& reference : referencesOf(references_, index)) {
                const auto kValue =
                    std::ranges::find(spawnedValues, reference.component, &SpawnValues::value_type::first);
                const world::EntityHandle kTarget = made[reference.target].front();
                std::memcpy(kValue->second.data() + reference.slot, &kTarget.slot, sizeof kTarget.slot);
                std::memcpy(
                    kValue->second.data() + reference.generation, &kTarget.generation, sizeof kTarget.generation);
            }
            authored[index] = spawnedValues;
            std::vector<std::pair<schema::ComponentRuntimeId, std::vector<std::byte>>> values;
            for (const auto& [kComponent, kBytes] : spawnedValues) {
                RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kId, world.registry().find(kComponent));
                values.emplace_back(kId, kBytes);
            }
            for (const world::EntityHandle kEntity : made[index]) {
                for (auto& [id, bytes] : values) {
                    RAWFRAME_TRY(world.insertErased(kEntity, id, bytes.data()));
                }
                ++spawned;
            }
        }
        // Its scenes' districts, streamed as units to clients.
        districts_.held.clear();
        for (const SceneRange& range : sceneRanges_) {
            for (const SceneUnit& unit : range.units) {
                world_replication::StreamedUnit& district =
                    districts_.held.emplace_back(world_replication::StreamedUnit{.persistent = unit.persistent});
                for (const std::size_t kSpawn : unit.spawns) {
                    std::ranges::copy(made[range.first + kSpawn], std::back_inserter(district.entities));
                }
            }
        }
        ++districts_.changed;
        // A game's own scenes are followed where its sources are watched.
        scenes_ = SceneFollower::spawned(*files_, sceneRanges_, made, authored);
        context.emitter().log(diagnostics::Severity::Info,
                              kGameLoaded,
                              "a Kest game was loaded into the World",
                              {diagnostics::field("components", game_.components.size()),
                               diagnostics::field("systems", game_.systems.size()),
                               diagnostics::field("modHandlers", modHandlerCount_),
                               diagnostics::field("modProviders", modProviderCount_),
                               diagnostics::field("modReplacements", modReplacementCount_),
                               diagnostics::field("modClaimsSetAside", files_->setAside().size()),
                               diagnostics::field("entities", spawned)});
        return {};
    }

    /// What the game sets of the engine's own, and which of it the process has
    /// otherwise: whoever wonders why a machine is slow finds it here.
    void tellSettings(const composition::Configuration& configuration) {
        std::string sets;
        std::string otherwise;
        for (const GameSetting& kSetting : game_.settings) {
            const bool kOver = configuration.text(kSetting.key).has_value();
            std::string& into = kOver ? otherwise : sets;
            into += (into.empty() ? "" : "; ") + kSetting.key + " " + kSetting.value;
        }
        if (!game_.settings.empty()) {
            emitter_.log(diagnostics::Severity::Info,
                         kGameSets,
                         "the game sets some of the engine's settings for itself",
                         {diagnostics::field("settings", sets), diagnostics::field("overruled", otherwise)});
        }
    }

    /// The aggregate script time per World tick, once, at stop.
    void stop() noexcept override {
        if (navmesh_ != nullptr) {
            navmesh_->report(emitter_);
        }
        if (grids_ != nullptr) {
            grids_->report(emitter_);
        }
        if (splines_ != nullptr) {
            emitter_.log(diagnostics::Severity::Info,
                         kSplineSummary,
                         "the splines measured",
                         {diagnostics::field("measured", splines_->measured())});
        }
        if (sequences_ != nullptr) {
            emitter_.log(diagnostics::Severity::Info,
                         kSequenceSummary,
                         "the sequences played",
                         {diagnostics::field("fired", sequences_->fired()),
                          diagnostics::field("unknown", sequences_->unknown())});
        }
        if (timing_ == nullptr) {
            return;
        }
        const KestTiming::Summary kSummary = timing_->summary();
        if (kSummary.ticks == 0) {
            return;
        }
        emitter_.log(diagnostics::Severity::Info,
                     kKestSummary,
                     "Kest system time per World tick, in microseconds",
                     {diagnostics::field("ticks", kSummary.ticks),
                      diagnostics::field("p50", kSummary.p50),
                      diagnostics::field("p95", kSummary.p95),
                      diagnostics::field("p99", kSummary.p99),
                      diagnostics::field("max", kSummary.max)});
    }

    /// Between ticks, on the Host thread: when the program's sources changed,
    /// compiles and swaps it in, or says why not and keeps the old one.
    void runHostPhase(composition::HostPhase, const composition::HostFrame& frame) noexcept override {
        // The Kest attribution: what the game's machine and
        // each mod's hold on their heaps.
        if (context_ != nullptr && systems_ != nullptr) {
            std::uint64_t heap = systems_->machine().heapUsed();
            for (const std::unique_ptr<KestSystems>& handlers : modHandlers_) {
                heap += handlers->machine().heapUsed();
            }
            context_->reportMemory(heap);
        }
        if (modServices_ != nullptr && context_ != nullptr) {
            modServices_->tellFailures(emitter_);
        }
        modFuel_.tellAside([this](std::string_view mod, std::uint32_t ticks) {
            emitter_.log(
                diagnostics::Severity::Warning,
                kModPutAside,
                "a mod left none of the steps it may take, tick after tick, and does not run any more",
                {diagnostics::field("mod", std::string{mod}), diagnostics::field("ticks", std::uint64_t{ticks})});
        });
        // A process that plays elsewhere reloads the program its present
        // systems run, and nothing of the World.
        if ((systems_ == nullptr && !planOnly_) || reloadEvery_ == 0 || frame.iteration % reloadEvery_ != 0) {
            return;
        }
        // A reload watches a game's directory; from content, nothing changes.
#if RAWFRAME_FILE_SYSTEM
        if (!files_->directory()) {
            return;
        }
        if (!planOnly_) {
            followScenes(*files_->directory());
        }
        const auto kWritten = newestSource(*files_->directory());
        if (!kWritten || kWritten == sourcesWritten_) {
            return;
        }
        sourcesWritten_ = kWritten;
#else
        return;
#endif
        std::string report;
        auto program = files_->compile(game_.program, {}, &report);
        result::Status reloaded;
        if (!program.has_value()) {
            reloaded = std::unexpected<result::Error>{std::move(program).error()};
        } else {
            reloaded = planOnly_ ? keepsShapes(**program) : reloadSystems(*program);
        }
        if (!reloaded.has_value()) {
            emitter_.log(diagnostics::Severity::Warning,
                         kReloadRefused,
                         "a changed Kest program was not reloaded; the running one continues",
                         {diagnostics::field("error", reloaded.error().description()),
                          diagnostics::field("report", std::string_view{report})});
            return;
        }
        // The plan's program from now on, which a client's present systems
        // take (PresentationPlan::program).
        program_ = std::move(*program);
        emitter_.log(diagnostics::Severity::Info, kGameReloaded, "the Kest program was reloaded");
    }

    /// The systems, and the admission rule with them, running `program`;
    /// refused, both stay as they were.
    result::Status reloadSystems(const std::shared_ptr<const kest::Program>& program) {
        std::unique_ptr<KestAdmission> admission;
        if (admission_ != nullptr) {
            RAWFRAME_TRY_ASSIGN(admission,
                                KestAdmission::create(program, game_.admission, systems_->doors(), admissionLimits_));
        }
        RAWFRAME_TRY(systems_->reload(program));
        debugging_.attach(systems_->machine());
        if (admission != nullptr) {
            admission_ = std::move(admission);
        }
        return {};
    }

    /// Where the game plays elsewhere, whether `program` lays out every
    /// component as the running one does: the mirror holds them, and
    /// replication reads them as the running one laid them out.
    result::Status keepsShapes(const kest::Program& program) const {
        for (const GameComponent& component : game_.components) {
            const auto kOld = program_->layout(component.kestType);
            const auto kNew = program.layout(component.kestType);
            if (kOld.has_value() != kNew.has_value() || (kOld.has_value() && kOld->mark != kNew->mark)) {
                return std::unexpected<result::Error>{refuse(result::ErrorClass::FailedPrecondition,
                                                             WorldKestError::ColumnMismatch,
                                                             "a reloaded program changes the shape of a type the "
                                                             "World holds")
                                                          .error()
                                                          .withContext("type", component.kestType)};
            }
        }
        return {};
    }

#if RAWFRAME_FILE_SYSTEM
    /// Applies to the World what changed in the game's scenes.
    void followScenes(const std::filesystem::path& directory) noexcept {
        std::vector<result::Error> refusals;
        const auto kChanges = scenes_.follow(
            *simulation_->world(), *sceneReader_, *files_, readScenes(directory, scenes_.paths()), refusals);
        for (const SceneChanges& changes : kChanges) {
            emitter_.log(diagnostics::Severity::Info,
                         kSceneFollowed,
                         "a changed scene was applied to the World",
                         {diagnostics::field("scene", std::string_view{changes.path}),
                          diagnostics::field("created", changes.created),
                          diagnostics::field("destroyed", changes.destroyed),
                          diagnostics::field("changed", changes.changed)});
        }
        for (const result::Error& refusal : refusals) {
            emitter_.log(diagnostics::Severity::Warning,
                         kSceneRefused,
                         "a changed scene was not applied; the World keeps what it had",
                         {diagnostics::field("error", refusal.description())});
        }
    }
#endif

    std::span<const schema::ComponentDescriptor> components() const noexcept override {
        return descriptors_;
    }
    const world_replication::ReplicationTable& table() const noexcept override {
        return table_;
    }
    std::span<const schema::ComponentTypeId> playerComponents() const noexcept override {
        return playerComponents_;
    }
    const std::optional<world_replication::ComponentCodec>& input() const noexcept override {
        return input_;
    }
    std::optional<std::uint64_t> setting(std::string_view key) const noexcept override {
        const auto kFound = std::ranges::find(game_.settings, key, &GameSetting::key);
        std::uint64_t value = 0;
        if (kFound == game_.settings.end() ||
            std::from_chars(kFound->value.data(), kFound->value.data() + kFound->value.size(), value).ec !=
                std::errc{}) {
            return std::nullopt;
        }
        return value;
    }
    network::Fingerprint game() const noexcept override {
        return fingerprint_;
    }

    std::span<const schema::ComponentTypeId> predictedComponents() const noexcept override {
        return predicted_;
    }
    result::Result<std::unique_ptr<world_replication::Predictor>> predictor() const override {
        if (predicted_.empty()) {
            return refuse(result::ErrorClass::Unsupported, WorldKestError::UnknownName, "the game predicts nothing");
        }
        return makePredictor(PredictorSettings{.program = program_,
                                               .game = &game_,
                                               .descriptors = descriptors_,
                                               .limits = predictionLimits_,
                                               .physics = predictedPhysics_,
                                               .physics3d = predictedPhysics3d_,
                                               .level = level_,
                                               .timers = timerSettings_,
                                               .statics = statics_,
                                               .analyses = analyses_,
                                               .emitter = emitter_,
                                               .timeline = timeline_});
    }

    std::span<const schema::ComponentTypeId> nearbyComponents() const noexcept override {
        return nearby_;
    }
    bool perceivedInput() const noexcept override {
        return game_.inputPerceived;
    }
    std::span<const schema::ComponentTypeId> interpolatedComponents() const noexcept override {
        return interpolated_;
    }
    std::span<const schema::ComponentTypeId> ownComponents() const noexcept override {
        return own_;
    }
    std::size_t messageRecord() const noexcept override {
        return messages_ != nullptr ? messages_->largest() : 0;
    }

    void takeMessages(std::vector<world_replication::PostedMessage>& into) noexcept override {
        if (messages_ != nullptr) {
            messages_->take(into);
        }
    }

    std::span<const world_replication::Delivery> messageDeliveries() const noexcept override {
        return messageDeliveries_;
    }
    std::span<const world_replication::Delivery> commandDeliveries() const noexcept override {
        return commandDeliveries_;
    }

    std::span<const world_replication::ValueForm> commandForms() const noexcept override {
        return commands_ != nullptr ? commands_->forms() : std::span<const world_replication::ValueForm>{};
    }
    void deliverCommands(std::span<const world_replication::ReceivedCommand> commands) noexcept override {
        if (commands_ != nullptr) {
            commands_->deliver(commands);
        }
    }
    void takeTerminations(std::vector<world_replication::PostedTermination>& into) noexcept override {
        if (messages_ != nullptr) {
            messages_->takeTerminations(into);
        }
    }

    std::span<const world_replication::EffectClass> effectClasses() const noexcept override {
        return effectClasses_;
    }
    const std::optional<world_replication::InterestSettings>& interest() const noexcept override {
        return interest_;
    }
    std::optional<world_replication::PlaceSettings> place() const override {
        if (interest_.has_value()) {
            return world_replication::PlaceSettings{.position = interest_->position, .axes = interest_->axes};
        }
        // The first fields of either pose are its coordinates.
        for (const auto& [pose, axes] : {std::pair{physics3d::Pose3D::kComponentTypeId, std::size_t{3}},
                                         std::pair{physics2d::Pose2D::kComponentTypeId, std::size_t{2}}}) {
            const auto kCodec =
                std::ranges::find(table().components, pose, &world_replication::ComponentCodec::component);
            if (kCodec != table().components.end() && kCodec->fields.size() >= axes) {
                return world_replication::PlaceSettings{
                    .position = pose, .axes = {kCodec->fields.begin(), kCodec->fields.begin() + axes}};
            }
        }
        return std::nullopt;
    }
    std::vector<world_replication::Fastening> fastenings() const override {
        std::vector<world_replication::Fastening> kinds;
        for (const world_replication::Fastening& kKind : {fasteningOf<physics3d::Attach3D, physics3d::Pose3D>(),
                                                          fasteningOf<physics2d::Attach2D, physics2d::Pose2D>()}) {
            const auto kReplicates = [&](schema::ComponentTypeId component) {
                return std::ranges::contains(
                    table().components, component, &world_replication::ComponentCodec::component);
            };
            if (kReplicates(kKind.attachment) && kReplicates(kKind.pose)) {
                kinds.push_back(kKind);
            }
        }
        return kinds;
    }
    const world_replication::StreamedUnits* streamedUnits() const noexcept override {
        return &districts_;
    }
    const world_replication::InterestReach* interestReach() const noexcept override {
        return bodyReach_.flat || bodyReach_.solid ? &bodyReach_ : nullptr;
    }
    std::size_t maximumMapped() const noexcept override {
        return game_.mapped;
    }
    std::optional<network::Reject> admit(const network::Hello& hello, std::uint64_t from) noexcept override {
        if (admission_ == nullptr) {
            return std::nullopt;
        }
        const std::uint64_t kFailures = admission_->failures();
        auto refusal = admission_->admit(hello, from, context_->clock().now());
        if (admission_->failures() != kFailures) {
            emitter_.log(diagnostics::Severity::Warning,
                         kAdmissionFailed,
                         "the game's admission rule failed; the client was refused as unavailable",
                         {diagnostics::field("report", std::string_view{admission_->lastReport()})});
        }
        return refusal;
    }

    const std::optional<physics2d::Physics2DSettings>& physics2d() const noexcept override {
        return physics2d_;
    }
    void attach(const physics2d::Physics2DQueries* queries) noexcept override {
        doorContext_.queries = queries;
        bodyReach_.queries = queries;
    }
    const std::optional<physics3d::Physics3DSettings>& physics3d() const noexcept override {
        return physics3d_;
    }
    void attach(const physics3d::Physics3DQueries* queries) noexcept override {
        doorContext_.queries3d = queries;
        bodyReach_.queries3d = queries;
        if (navmesh_ != nullptr) {
            navmesh_->attach(queries);
        }
    }
    void attach(const world_replication::InterestHistory* history) noexcept override {
        doorContext_.interest = history;
    }
    bool simulated() const noexcept override {
        return !planOnly_;
    }
    const std::optional<world_animation::AnimationSettings>& animation() const noexcept override {
        return animation_;
    }
    void attach(const world_animation::AnimationQueries* queries) noexcept override {
        animationDoors_.queries = queries;
    }
    std::shared_ptr<const kest::Program> program() const noexcept override {
        return program_;
    }

    result::Result<std::unique_ptr<ClientPresentation>> presentation() const override {
        return ClientPresentation::create(PresentationSettings{.program = program_,
                                                               .game = &game_,
                                                               .descriptors = descriptors_,
                                                               .limits = kPresentationLimits,
                                                               .animation = animation_,
                                                               .log = logSettings_,
                                                               .analyses = analyses_});
    }

    result::Result<const world_snapshot::SnapshotProjection*> projection() const override {
        if (persistence_.unwritable.has_value()) {
            return std::unexpected<result::Error>{refuse(result::ErrorClass::Unsupported,
                                                         WorldKestError::UnknownName,
                                                         "a component has a field a checkpoint cannot write")
                                                      .error()
                                                      .withContext("component", persistence_.unwritable->component)
                                                      .withContext("field", persistence_.unwritable->field)};
        }
        return &persistence_.projection;
    }
    world_snapshot::CheckpointIdentity identity() const noexcept override {
        return world_snapshot::CheckpointIdentity{.schema = fingerprint_.bytes, .mods = mods_};
    }

    result::Result<const world_save::SaveDeclaration*> saveDeclaration() const override {
        if (game_.save.document.empty()) {
            return std::unexpected<result::Error>{
                refuse(result::ErrorClass::FailedPrecondition, WorldKestError::BadGameLine, "the game declares no save")
                    .error()};
        }
        return &persistence_.save;
    }
    const world_save::SaveDeclaration* playerSaveDeclaration() const noexcept override {
        return game_.playerSave.document.empty() ? nullptr : &persistence_.playerSave;
    }

    std::span<const world_runtime::ComponentFieldSet> fieldSets() const noexcept override {
        return fieldSets_;
    }

    composition::CapabilityObject provide(std::string_view capability) noexcept override {
        if (capability == world_replication::kReplicationPlan.name) {
            return composition::provideAs<world_replication::ReplicationPlan>(*this);
        }
        if (capability == world_runtime::kCheckpointPlan.name) {
            return composition::provideAs<world_runtime::CheckpointPlan>(*this);
        }
        if (capability == world_runtime::kSavePlan.name) {
            return composition::provideAs<world_runtime::SavePlan>(*this);
        }
        if (capability == physics2d::kPhysics2DPlan.name) {
            return composition::provideAs<physics2d::Physics2DPlan>(*this);
        }
        if (capability == physics3d::kPhysics3DPlan.name) {
            return composition::provideAs<physics3d::Physics3DPlan>(*this);
        }
        if (capability == world_animation::kAnimationPlan.name) {
            return composition::provideAs<world_animation::AnimationPlan>(*this);
        }
        if (capability == world_runtime::kComponentFields.name) {
            return composition::provideAs<world_runtime::ComponentFields>(*this);
        }
        if (capability == kClientStatics.name) {
            return composition::provideAs<ClientStatics>(*statics_);
        }
        if (capability == kPresentationPlan.name) {
            return composition::provideAs<PresentationPlan>(*this);
        }
        if (capability == world_runtime::kPicking.name) {
            return composition::provideAs<world_runtime::Picking>(*this);
        }
        if (capability == world_runtime::kDebugging.name) {
            return composition::provideAs<world_runtime::Debugging>(debugging_);
        }
        return {};
    }

    /// The first 3D body along the ray, and the scene that brought it:
    /// the physics' answer from its last step, and the scenes the
    /// World follows.
    std::optional<world_runtime::Picked> pick(const std::array<double, 3>& origin,
                                              const std::array<double, 3>& toward) const noexcept override {
        if (doorContext_.queries3d == nullptr) {
            return std::nullopt;
        }
        const physics3d::RayHit3D kHit = doorContext_.queries3d->castRay(origin[0],
                                                                         origin[1],
                                                                         origin[2],
                                                                         static_cast<float>(toward[0]),
                                                                         static_cast<float>(toward[1]),
                                                                         static_cast<float>(toward[2]),
                                                                         physics::kEveryClass);
        if (!kHit.hit) {
            return std::nullopt;
        }
        world_runtime::Picked made{.entity = kHit.entity, .point = {kHit.x, kHit.y, kHit.z}};
        if (const auto kSource = scenes_.sourceOf(kHit.entity); kSource.has_value()) {
            made.scene = kSource->first;
            made.source = kSource->second;
        }
        return made;
    }

    std::optional<std::pair<std::string, base::Bits128>>
    authoredAt(world::EntityHandle entity) const noexcept override {
        return scenes_.sourceOf(entity);
    }

private:
    /// What replicates, from the description; and the game's identity: the
    /// description and its program, hashed together.
    result::Status planReplication(const base::Sha256Digest& game) {
        std::map<std::string_view, std::set<std::string_view>> named = entityFieldsOf(game_);
        const auto kCodec = [this, &named](std::string_view name) -> result::Result<world_replication::ComponentCodec> {
            const GameComponent& component = *componentNamed(name);
            const std::size_t kIndex = static_cast<std::size_t>(&component - game_.components.data());
            const std::set<std::string_view>& fields = named[component.name];
            const std::vector<std::string> entities{fields.begin(), fields.end()};
            return codecFor(component.id, layouts_[kIndex], entities);
        };
        std::vector<world_replication::ComponentCodec> codecs;
        for (const std::string& name : game_.replicated) {
            RAWFRAME_TRY_ASSIGN(world_replication::ComponentCodec codec, kCodec(name));
            codecs.push_back(std::move(codec));
        }
        // Wire order is stable identity order, whatever order the text lists.
        std::sort(codecs.begin(), codecs.end(), [](const auto& left, const auto& right) {
            return left.component < right.component;
        });
        table_.components = std::move(codecs);
        for (const std::string& name : game_.player) {
            playerComponents_.push_back(componentNamed(name)->id);
        }
        if (!game_.input.empty()) {
            RAWFRAME_TRY_ASSIGN(input_, kCodec(game_.input));
        }
        // The game is everything its files are, as peers must share it.
        base::Sha256 hasher;
        hasher.update("rawframe.world_kest.game.v2");
        hasher.update(game);
        fingerprint_.bytes = hasher.finish();
        return {};
    }

    /// What a client predicts (`predictionOf`), and the heap of the
    /// machine it predicts on.
    result::Status planPrediction(const composition::Configuration& configuration) {
        if (game_.predicted.empty()) {
            return {};
        }
        RAWFRAME_TRY_ASSIGN(PredictionPlan plan, predictionOf(game_, table_, layouts_, *files_));
        predicted_ = std::move(plan.predicted);
        nearby_ = std::move(plan.nearby);
        predictedPhysics_ = std::move(plan.physics2d);
        predictedPhysics3d_ = std::move(plan.physics3d);
        level_ = std::move(plan.level);
        RAWFRAME_TRY_ASSIGN(
            const std::uint64_t kHeap,
            (Settings{configuration, game_.settings}.unsignedInteger("kest.prediction_heap_bytes", 4U << 20U)));
        predictionLimits_ = kest::MachineLimits{.heapBytes = static_cast<std::size_t>(kHeap), .fuelPerCall = 1'000'000};
        return {};
    }

    /// The values one spawn gives each of its components.
    [[nodiscard]] result::Result<SpawnValues> spawnValues(const GameSpawn& spawn) const {
        return sceneReader_->spawnValues(spawn);
    }

    /// Splines: the game's components of the spline types, laid out
    /// as the engine reads them, measured by the pose of its physics.
    result::Status planSplines() {
        GameSplineComponents found{.dimensions =
                                       game_.physics.has_value() ? game_.physics->dimensions : std::uint8_t{3}};
        for (const GameComponent& component : game_.components) {
            if (ofEngineType(component, "rawframe.spline.Point")) {
                found.points.push_back(component.id);
            } else if (ofEngineType(component, "rawframe.spline.Spline")) {
                found.splines.push_back(component.id);
            }
        }
        if (found.points.empty()) {
            return {};
        }
        const bool kPoints = laidOutAs(*program_,
                                       "rawframe.spline.Point",
                                       sizeof(SplinePoint),
                                       {{"spline.slot", offsetof(SplinePoint, spline)},
                                        {"spline.generation", offsetof(SplinePoint, spline) + sizeof(std::uint32_t)},
                                        {"index", offsetof(SplinePoint, index)}});
        const bool kSplines =
            found.splines.empty() || laidOutAs(*program_, "rawframe.spline.Spline", sizeof(bool), {{"closed", 0}});
        if (!game_.physics.has_value() || !kPoints || !kSplines) {
            return std::unexpected<result::Error>{
                result::fail(result::ErrorClass::InvalidArgument,
                             kWorldKestDomain,
                             code(WorldKestError::BadGameLine),
                             "a spline's points stand where their physics poses put them, laid out as "
                             "rawframe.spline's: the game has a physics line and imports the module")
                    .error()};
        }
        splines_ = std::make_unique<GameSplines>(std::move(found));
        return {};
    }

    /// Sequences: the game's components of the sequence types, laid
    /// out as the engine reads them, and its sequences as read.
    result::Status planSequences() {
        GameSequenceSettings found;
        for (const GameComponent& component : game_.components) {
            if (ofEngineType(component, "rawframe.sequence.Player")) {
                found.players.push_back(component.id);
            } else if (ofEngineType(component, "rawframe.sequence.Cast")) {
                found.casts.push_back(component.id);
            }
        }
        if (found.players.empty()) {
            return {};
        }
        const bool kPlayers = laidOutAs(*program_,
                                        "rawframe.sequence.Player",
                                        sizeof(SequencePlayer),
                                        {{"sequence", offsetof(SequencePlayer, sequence)},
                                         {"time", offsetof(SequencePlayer, time)},
                                         {"playing", offsetof(SequencePlayer, playing)},
                                         {"events", offsetof(SequencePlayer, events)}});
        const bool kCasts = found.casts.empty() ||
                            laidOutAs(*program_,
                                      "rawframe.sequence.Cast",
                                      sizeof(SequenceCast),
                                      {{"player.slot", offsetof(SequenceCast, player)},
                                       {"player.generation", offsetof(SequenceCast, player) + sizeof(std::uint32_t)},
                                       {"track", offsetof(SequenceCast, track)}});
        if (!kPlayers || !kCasts) {
            return std::unexpected<result::Error>{
                result::fail(result::ErrorClass::InvalidArgument,
                             kWorldKestDomain,
                             code(WorldKestError::BadGameLine),
                             "a sequence's players and casts are laid out as rawframe.sequence's: the game imports "
                             "the module")
                    .error()};
        }
        for (const GameSequenceResource& each : files_->sequences()) {
            found.sequences.emplace(each.id, each.timeline);
        }
        sequences_ = std::make_unique<GameSequences>(std::move(found));
        return {};
    }

    /// Timers: the game's components of the timer types, laid out as the
    /// engine reads them.
    result::Status planTimers() {
        GameTimerSettings found;
        for (const GameComponent& component : game_.components) {
            if (ofEngineType(component, "rawframe.timer.Lifespan")) {
                found.lifespans.push_back(component.id);
            } else if (ofEngineType(component, "rawframe.timer.Timer")) {
                found.timers.push_back(component.id);
            }
        }
        if (found.lifespans.empty() && found.timers.empty()) {
            return {};
        }
        const bool kLifespans = found.lifespans.empty() ||
                                laidOutAs(*program_, "rawframe.timer.Lifespan", sizeof(TimerLifespan), {{"ticks", 0}});
        const bool kTimers = found.timers.empty() || laidOutAs(*program_,
                                                               "rawframe.timer.Timer",
                                                               sizeof(TimerCountdown),
                                                               {{"left", offsetof(TimerCountdown, left)},
                                                                {"period", offsetof(TimerCountdown, period)},
                                                                {"fired", offsetof(TimerCountdown, fired)}});
        if (!kLifespans || !kTimers) {
            return std::unexpected<result::Error>{
                result::fail(result::ErrorClass::InvalidArgument,
                             kWorldKestDomain,
                             code(WorldKestError::BadGameLine),
                             "a game's lifespans and timers are laid out as rawframe.timer's: the game imports the "
                             "module")
                    .error()};
        }
        timerSettings_ = found;
        timers_ = std::make_unique<GameTimers>(std::move(found));
        return {};
    }

    /// Physics: the program's physics types must be laid out exactly as the
    /// engine's components are, field by field. A process that plays the
    /// game elsewhere runs no physics.
    result::Status planPhysics() {
        if (!game_.physics.has_value()) {
            return {};
        }
        RAWFRAME_TRY(checkPhysicsLayouts(game_, *program_, layouts_));
        RAWFRAME_TRY(roomForBodies(game_));
        if (!planOnly_ && game_.physics->dimensions == 3) {
            physics3d_ = physics3dSettingsOf(game_, *files_);
        } else if (!planOnly_) {
            physics2d_ = physics2dSettingsOf(game_, files_->tilemaps());
        }
        return {};
    }

    [[nodiscard]] const GameComponent* componentNamed(std::string_view name) const noexcept {
        // parseGame has checked every name.
        const GameComponent* const kFound = world_kest::componentNamed(game_, name);
        return kFound != nullptr ? kFound : game_.components.data();
    }

    world_runtime::Simulation* simulation_ = nullptr;
    diagnostics::Emitter emitter_;
    execution::Timeline* timeline_ = nullptr;
    composition::ParticipantContext* context_ = nullptr;
    const GameFiles* files_ = nullptr;
    std::uint64_t reloadEvery_ = 0;
    bool planOnly_ = false;
#if RAWFRAME_FILE_SYSTEM
    std::optional<std::filesystem::file_time_type> sourcesWritten_;
#endif
    GameDescription game_;
    std::shared_ptr<const kest::Program> program_;
    std::vector<kest::TypeLayout> layouts_;
    /// Of the two above, made once both stand.
    std::optional<GameScenes> sceneReader_;
    /// The components field by field, for a reader of the World.
    std::vector<world_runtime::ComponentFieldSet> fieldSets_;
    std::vector<schema::ComponentDescriptor> descriptors_;
    world_replication::ReplicationTable table_;
    std::vector<schema::ComponentTypeId> playerComponents_;
    std::vector<world_replication::Delivery> messageDeliveries_;
    std::vector<world_replication::Delivery> commandDeliveries_;
    std::optional<world_replication::ComponentCodec> input_;
    network::Fingerprint fingerprint_;
    /// The mods the game runs with, as a checkpoint records them.
    std::vector<world_snapshot::CheckpointMod> mods_;
    std::vector<schema::ComponentTypeId> predicted_;
    std::vector<schema::ComponentTypeId> nearby_;
    kest::MachineLimits predictionLimits_;
    kest::MachineLimits admissionLimits_;
    std::unique_ptr<KestAdmission> admission_;
    std::optional<physics2d::Physics2DSettings> predictedPhysics_;
    std::optional<physics3d::Physics3DSettings> predictedPhysics3d_;
    std::vector<SpawnValues> level_;
    std::vector<SceneReference> references_;
    std::vector<SceneRange> sceneRanges_;
    /// The districts its scenes spawned, as the replication server reads
    /// them.
    struct Districts final : world_replication::StreamedUnits {
        std::vector<world_replication::StreamedUnit> held;
        std::uint64_t changed = 0;

        std::span<const world_replication::StreamedUnit> units() const noexcept override {
            return held;
        }
        std::uint64_t version() const noexcept override {
            return changed;
        }
    };
    Districts districts_;
    /// How far the game's bodies reach from their poses, as its physics
    /// made them, for an interest measured from the 2D pose (`flat`) or the
    /// 3D one (`solid`).
    struct BodyReach final : world_replication::InterestReach {
        bool flat = false;
        bool solid = false;
        const physics2d::Physics2DQueries* queries = nullptr;
        const physics3d::Physics3DQueries* queries3d = nullptr;

        double reach(world::EntityHandle entity) const noexcept override {
            if (flat && queries != nullptr) {
                return queries->reach(entity);
            }
            if (solid && queries3d != nullptr) {
                return queries3d->reach(entity);
            }
            return 0;
        }

        std::uint64_t version() const noexcept override {
            return (queries != nullptr ? queries->reachVersion() : 0) +
                   (queries3d != nullptr ? queries3d->reachVersion() : 0);
        }
    };
    BodyReach bodyReach_;
    SceneFollower scenes_;
    std::vector<KestPrefab> prefabs_;
    std::optional<world_replication::InterestSettings> interest_;
    std::vector<schema::ComponentTypeId> interpolated_;
    std::vector<schema::ComponentTypeId> own_;
    std::optional<physics2d::Physics2DSettings> physics2d_;
    std::optional<physics3d::Physics3DSettings> physics3d_;
    PhysicsDoorContext doorContext_;
    std::unique_ptr<GameNavmesh> navmesh_;
    std::unique_ptr<GameGrids> grids_;
    std::unique_ptr<NavigationTicks> navigationTicks_;
    std::unique_ptr<GameWaypoints> waypoints_;
    std::unique_ptr<GameWinds> winds_;
    std::unique_ptr<GameSplines> splines_;
    std::unique_ptr<GameSequences> sequences_;
    /// Shared with predictors and the presentation, which may outlive it.
    std::shared_ptr<const GameAnalyses> analyses_;
    std::unique_ptr<GameTimers> timers_;
    /// The same, for a predicting client.
    std::optional<GameTimerSettings> timerSettings_;
    /// What predictors with 3D physics lend their static geometry to, for a
    /// client's presentation; shared, so it outlives whichever ends last.
    std::shared_ptr<PredictedStatics> statics_ = std::make_shared<PredictedStatics>();
    std::optional<world_animation::AnimationSettings> animation_;
    AnimationDoorContext animationDoors_;
    GamePersistence persistence_;
    ServerSystems planned_;
    /// Before the machines whose doors name its services.
    std::unique_ptr<ModServices> modServices_;
    /// Every Kest system's time per tick, the game's and its mods'.
    std::unique_ptr<KestTiming> timing_;
    std::unique_ptr<EffectDoors> effects_;
    std::unique_ptr<MessageDoors> messages_;
    std::unique_ptr<CommandDoors> commands_;
    std::unique_ptr<QueueDoors> queues_;
    LogSettings logSettings_;
    std::unique_ptr<GameLog> log_;
    std::array<KestStaging*, 7> staging_{};
    std::vector<world_replication::EffectClass> effectClasses_;
    /// Before the systems, so it outlives the machine that calls it.
    GameDebugging debugging_;
    std::unique_ptr<KestSystems> systems_;
    /// What each mod has of a tick's steps, which its machine takes from.
    ModFuelPart modFuel_;
    /// Of each mod's machine; nought for what its steps can walk.
    std::uint64_t modHeapBytes_ = 0;
    /// Each taken mod's handlers, on its own machine.
    std::vector<std::unique_ptr<KestSystems>> modHandlers_;
    std::size_t modHandlerCount_ = 0;
    std::size_t modProviderCount_ = 0;
    std::size_t modReplacementCount_ = 0;
};

result::Result<composition::ParticipantOwner> makeGame(composition::ParticipantContext& context) noexcept {
    auto game = std::make_unique<GameParticipant>();
    RAWFRAME_TRY_ASSIGN(const GameFiles* files, context.capability(kGameFiles));
    if (files->named()) {
        RAWFRAME_TRY(game->load(context, *files));
    }
    return composition::ParticipantOwner{game.release()};
}

} // namespace

void registerParticipants(composition::ParticipantRegistrar& registrar) noexcept {
    registerGameFiles(registrar);
    registerPresented(registrar);
    registrar.submit(composition::ParticipantDeclaration{
        .identity = kIdentity,
        .factory = &makeGame,
        .scope = composition::LifetimeScope::World,
        .providedCapabilities = kProvides,
        .requiredCapabilities = kNeeds,
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(100)},
        .observabilityIdentity = "world_kest.game",
        .budgetOwner = "world",
        .hostPhases = composition::hostPhaseBit(composition::HostPhase::Maintenance),
    });
}

} // namespace rawframe::world_kest
