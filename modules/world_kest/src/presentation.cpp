#include "presentation.h"

#include "animation_doors.h"
#include "command_doors.h"
#include "effect_doors.h"
#include "game_plans.h"
#include "message_doors.h"
#include "mod_services.h"
#include "navigation.h"
#include "physics_doors.h"
#include "player_doors.h"
#include "queue_doors.h"
#include "rawframe/composition/composition.h"
#include "rawframe/composition/configuration.h"
#include "rawframe/world/column_query.h"
#include "rawframe/world/schedule.h"
#include "rawframe/world_kest/debug_doors.h"
#include "rawframe/world_kest/errors.h"
#include "rawframe/world_kest/frame_doors.h"
#include "rawframe/world_kest/kest_systems.h"
#include "rawframe/world_kest/shown_riders.h"
#include "rawframe/world_kest/sound_doors.h"
#include "rawframe/world_kest/starts.h"
#include "rawframe/world_kest/ui_queries.h"
#include "rawframe/world_kest/view_doors.h"
#include "rawframe/world_replication/client_worlds.h"
#include "rawframe/world_runtime/system_failures.h"
#include "riders.h"
#include "sequences.h"
#include "splines.h"
#include "ui_doors.h"
#include "waypoints.h"
#include "winds.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace rawframe::world_kest {

namespace {

constexpr diagnostics::EventIdentity kPresentFailed{"world_kest", "present_failed"};
constexpr diagnostics::EventIdentity kPresentRunsAgain{"world_kest", "present_runs_again"};
constexpr diagnostics::EventIdentity kFrameFailed{"world_kest", "frame_system_failed"};
constexpr diagnostics::EventIdentity kFrameRunsAgain{"world_kest", "frame_system_runs_again"};
constexpr diagnostics::EventIdentity kLooksUpNothing{"world_kest", "present_looks_up_nothing"};

const GameComponent* componentNamed(const GameDescription& game, std::string_view name) {
    const auto kFound = std::ranges::find(game.components, name, &GameComponent::name);
    return kFound == game.components.end() ? nullptr : &*kFound;
}

} // namespace

struct ClientPresentation::State {
    PresentationSettings settings;
    /// The present systems, then the frame systems; and beside them each
    /// one's columns, and the one before it of its kind.
    std::vector<const GameSystem*> all;
    std::vector<std::vector<KestColumn>> columns;
    std::vector<std::vector<std::string_view>> after;
    std::vector<std::vector<schema::ComponentTypeId>> lookups;
    std::vector<KestComponent> components;
    /// What the present systems' doors answer from: the mirror's animation
    /// and the player presented; no physics steps on a mirror, so its doors
    /// refuse, and no mod runs.
    AnimationDoorContext animationDoors;
    PlayerDoorContext playerDoor;
    UiDoorContext uiDoor;
    ViewDoorContext viewDoor;
    SoundDoorContext soundDoor;
    CursorDoorContext cursorDoor;
    DebugDoorContext debugDoor;
    /// What the frame systems are told, and the doors they may not call.
    FrameDoorContext frameDoor;
    OncePerTickDoors once;
    const PresentationStarts* starts = nullptr;
    PhysicsDoorContext physicsDoors;
    std::unique_ptr<GameWinds> winds;
    std::unique_ptr<ModServices> services;
    std::unique_ptr<EffectDoors> effects;
    std::unique_ptr<MessageDoors> messages;
    std::unique_ptr<CommandDoors> commands;
    std::unique_ptr<QueueDoors> queues;
    std::unique_ptr<GameLog> log;

    /// What is bound to the mirror, made again for another one.
    const world::World* bound = nullptr;
    std::unique_ptr<KestSystems> systems;
    std::optional<world::Schedule> schedule;
    /// The frame systems' order, over the same machine; none without any.
    std::optional<world::Schedule> frameSchedule;
    execution::Timeline* timeline = nullptr;
    std::unique_ptr<world_animation::WorldAnimation> animation;
    /// Each presentation line's components and what has its `on`, in the
    /// mirror's terms; no query for `on player`.
    struct Attached {
        std::vector<schema::ComponentRuntimeId> components;
        /// What an entity has to have, unless it is the player's own.
        std::optional<schema::ComponentRuntimeId> on;
        std::optional<world::ColumnQuery> query;
    };
    std::vector<Attached> attached;
    /// What presentation gave to which entity, in the order it did.
    struct Given {
        world::EntityHandle entity;
        schema::ComponentRuntimeId component;
    };
    std::vector<Given> given;
    /// What rides in another entity of `carried`.
    const world::World* carried = nullptr;
    std::optional<Riders2D> flatRiders;
    std::optional<Riders3D> riders;
    world::TickIndex tick;
    /// The frames the frame systems ran for.
    world::TickIndex frame;
    std::vector<world::EntityHandle> missing;
    std::vector<std::byte> started;
    /// What each component started as at the starts' revision last seen.
    std::optional<std::uint64_t> startsRevision;
    std::vector<std::pair<schema::ComponentTypeId, std::vector<std::byte>>> startedAs;
    PresentationStatistics statistics;
    world_runtime::SystemFailures failures{
        kPresentFailed, kPresentRunsAgain, "a present system returned an error; its commands were discarded"};
    world_runtime::SystemFailures frameFailures{
        kFrameFailed, kFrameRunsAgain, "a frame system returned an error; it changed nothing in that frame"};

    /// The present systems and the animation made for `mirror`'s registry.
    result::Status bind(world::World& mirror) {
        const schema::SchemaRegistry& registry = mirror.registry();
        const GameDescription& game = *settings.game;
        systems.reset();
        schedule.reset();
        frameSchedule.reset();
        animation.reset();
        attached.clear();
        given.clear();
        animationDoors.queries = nullptr;
        for (const GamePresentation& presentation : game.presentation) {
            if (!presentation.attached) {
                continue;
            }
            Attached made;
            for (const std::string& name : presentation.components) {
                RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kComponent,
                                    registry.find(componentNamed(game, name)->id));
                made.components.push_back(kComponent);
            }
            if (presentation.on.has_value()) {
                RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kOn,
                                    registry.find(componentNamed(game, *presentation.on)->id));
                const std::array<world::ColumnTerm, 1> kTerms = {world::ColumnTerm{kOn, world::Access::Read}};
                made.on = kOn;
                RAWFRAME_TRY_ASSIGN(made.query, world::ColumnQuery::resolve(kTerms, registry));
            }
            attached.push_back(std::move(made));
        }
        std::vector<world::SystemDeclaration> scheduled;
        if (!all.empty()) {
            std::vector<KestSystemDeclaration> declarations;
            for (std::size_t index = 0; index < all.size(); ++index) {
                const GameSystem& system = *all[index];
                // In line order: each after the one before it.
                declarations.push_back(KestSystemDeclaration{.identity = system.identity,
                                                             .phase = world::Phase::Simulation,
                                                             .entry = system.entry,
                                                             .columns = columns[index],
                                                             .after = after[index],
                                                             .before = {},
                                                             .randomStreams = {},
                                                             .lookups = lookups[index]});
            }
            kest::DoorTable doors;
            RAWFRAME_TRY(kest::addStandardMath(doors));
            RAWFRAME_TRY(addAnimationDoors(doors, &animationDoors));
            RAWFRAME_TRY(addPlayerDoor(doors, &playerDoor));
            RAWFRAME_TRY(addUiDoors(doors, &uiDoor));
            RAWFRAME_TRY(addViewDoors(doors, &viewDoor));
            RAWFRAME_TRY(addFrameDoors(doors, &frameDoor));
            RAWFRAME_TRY(services->addDoors(doors));
            kest::DoorTable tickly;
            RAWFRAME_TRY(addSoundDoors(tickly, &soundDoor));
            RAWFRAME_TRY(addCursorDoors(tickly, &cursorDoor));
            RAWFRAME_TRY(addDebugDoors(tickly, &debugDoor));
            RAWFRAME_TRY(effects->addDoors(tickly));
            RAWFRAME_TRY(messages->addDoors(tickly));
            RAWFRAME_TRY(commands->addDoors(tickly));
            RAWFRAME_TRY(once.addTo(doors, tickly, frameDoor));
            RAWFRAME_TRY(queues->addDoors(doors));
            log = std::make_unique<GameLog>(settings.log);
            RAWFRAME_TRY(log->addDoors(doors));
            const std::array<KestStaging*, 1> kStaging = {log.get()};
            if (game.physics.has_value()) {
                RAWFRAME_TRY(addPhysicsDoors(doors, game.physics->dimensions, &physicsDoors));
            }
            RAWFRAME_TRY(
                addNavigationDoors(doors, nullptr, game.navigation.has_value() ? &game.navigation->areas : nullptr));
            RAWFRAME_TRY(addGridDoors(doors, nullptr));
            RAWFRAME_TRY(addWaypointDoors(doors, nullptr));
            winds = GameWinds::of(game);
            RAWFRAME_TRY(addWindDoors(doors, winds.get()));
            RAWFRAME_TRY(addSplineDoors(doors, nullptr));
            RAWFRAME_TRY(addSequenceDoors(doors, nullptr));
            RAWFRAME_TRY(addAnalysisDoors(doors, settings.analyses.get()));
            RAWFRAME_TRY_ASSIGN(systems,
                                KestSystems::create(KestSystemsSettings{.program = settings.program,
                                                                        .doors = std::move(doors),
                                                                        .components = components,
                                                                        .limits = settings.limits,
                                                                        .systems = declarations,
                                                                        .staging = kStaging}));
            RAWFRAME_TRY(systems->declareSystems(registry, scheduled));
            if (winds != nullptr) {
                RAWFRAME_TRY(winds->declareSystems(registry, scheduled));
            }
        }
        // Each kind in an order of its own, over the one machine.
        const auto kFramed = std::ranges::stable_partition(scheduled, [&game](const world::SystemDeclaration& each) {
            return !std::ranges::contains(game.framed, each.identity, &GameSystem::identity);
        });
        RAWFRAME_TRY_ASSIGN(world::Schedule made,
                            world::Schedule::compile(std::span{scheduled.begin(), kFramed.begin()}, registry));
        schedule.emplace(std::move(made));
        schedule->recordOn(timeline);
        if (!kFramed.empty()) {
            RAWFRAME_TRY_ASSIGN(world::Schedule framed, world::Schedule::compile(std::span{kFramed}, registry));
            frameSchedule.emplace(std::move(framed));
            frameSchedule->recordOn(timeline);
        }
        if (settings.animation.has_value()) {
            RAWFRAME_TRY_ASSIGN(animation, world_animation::WorldAnimation::create(*settings.animation));
            RAWFRAME_TRY(animation->bind(registry));
            animationDoors.queries = animation.get();
        }
        bound = &mirror;
        tick = {};
        frame = {};
        ++statistics.bound;
        return {};
    }

    /// What `component` starts as now, `size` bytes: as `starts` says, or
    /// zeroed.
    void startOf(schema::ComponentTypeId component, std::size_t size, std::vector<std::byte>& into) const {
        const std::span<const std::byte> kStart =
            starts != nullptr ? starts->startOf(component) : std::span<const std::byte>{};
        if (kStart.size() == size) {
            into.assign(kStart.begin(), kStart.end());
        } else {
            into.assign(size, std::byte{});
        }
    }

    /// Where the starts changed since last seen, each field whose start
    /// changed written into every component of its kind presentation
    /// attached; what a present system wrote over another field stays.
    void restart(world::World& mirror) {
        if (starts == nullptr) {
            return;
        }
        const std::uint64_t kRevision = starts->revision();
        const bool kFirst = !startsRevision.has_value();
        if (!kFirst && *startsRevision == kRevision) {
            return;
        }
        startsRevision = kRevision;
        for (const Attached& each : attached) {
            for (const schema::ComponentRuntimeId kComponent : each.components) {
                const schema::ComponentDescriptor& kDescriptor = mirror.registry().descriptor(kComponent);
                startOf(kDescriptor.id, kDescriptor.size, started);
                auto was = std::ranges::find(startedAs, kDescriptor.id, &decltype(startedAs)::value_type::first);
                if (was == startedAs.end()) {
                    startedAs.emplace_back(kDescriptor.id, std::vector<std::byte>(kDescriptor.size));
                    was = std::prev(startedAs.end());
                }
                std::vector<std::byte>& before = was->second;
                if (kFirst || before == started) {
                    before = started;
                    continue;
                }
                // A field runs from its offset to the next field's, or to
                // the value's end.
                std::vector<std::size_t> offsets;
                const auto kKest = std::ranges::find(components, kDescriptor.id, &KestComponent::component);
                if (kKest != components.end()) {
                    if (const auto kLayout = settings.program->layout(kKest->kestType); kLayout.has_value()) {
                        for (const kest::Field& field : kLayout->fields) {
                            offsets.push_back(field.offset);
                        }
                    }
                }
                offsets.push_back(0);
                std::ranges::sort(offsets);
                offsets.erase(std::ranges::unique(offsets).begin(), offsets.end());
                std::vector<std::pair<std::size_t, std::size_t>> changed;
                for (std::size_t at = 0; at < offsets.size() && offsets[at] < kDescriptor.size; ++at) {
                    const std::size_t kEnd =
                        at + 1 < offsets.size() ? std::min(offsets[at + 1], kDescriptor.size) : kDescriptor.size;
                    if (!std::equal(before.begin() + static_cast<std::ptrdiff_t>(offsets[at]),
                                    before.begin() + static_cast<std::ptrdiff_t>(kEnd),
                                    started.begin() + static_cast<std::ptrdiff_t>(offsets[at]))) {
                        changed.emplace_back(offsets[at], kEnd);
                    }
                }
                before = started;
                const std::array<world::ColumnTerm, 1> kTerms = {world::ColumnTerm{kComponent, world::Access::Read}};
                auto query = world::ColumnQuery::resolve(kTerms, mirror.registry());
                if (!query.has_value()) {
                    continue;
                }
                missing.clear();
                query->forEachChunk(mirror, [this](const world::ColumnChunk& chunk) {
                    missing.insert(missing.end(), chunk.entities.begin(), chunk.entities.end());
                });
                for (const world::EntityHandle kEntity : missing) {
                    auto* value = static_cast<std::byte*>(mirror.writeErased(kEntity, kComponent));
                    for (const auto& [kFrom, kTo] : changed) {
                        std::copy(started.begin() + static_cast<std::ptrdiff_t>(kFrom),
                                  started.begin() + static_cast<std::ptrdiff_t>(kTo),
                                  value + kFrom);
                    }
                    ++statistics.restarted;
                }
            }
        }
    }

    /// Takes back what an entity was given for a component it has no more, unless
    /// another line gives the same for one it has. What it was not given stays.
    result::Status detach(world::World& mirror, world::EntityHandle player) {
        const auto kAsked = [&](const Given& each) {
            return std::ranges::any_of(attached, [&](const Attached& line) {
                return std::ranges::contains(line.components, each.component) &&
                       (line.on.has_value() ? mirror.hasErased(each.entity, *line.on) : each.entity == player);
            });
        };
        // In the order given, so what hangs on something given goes with it.
        std::size_t kept = 0;
        for (const Given& each : given) {
            if (!mirror.alive(each.entity) || !mirror.hasErased(each.entity, each.component)) {
                continue;
            }
            if (kAsked(each)) {
                given[kept++] = each;
                continue;
            }
            RAWFRAME_TRY(mirror.removeErased(each.entity, each.component));
        }
        given.resize(kept);
        return {};
    }

    /// Each presentation component onto every entity that has its `on`
    /// component (or is `player`) and lacks it: as `starts` says, or
    /// zeroed.
    result::Status attach(world::World& mirror, world::EntityHandle player) {
        for (Attached& each : attached) {
            for (const schema::ComponentRuntimeId kComponent : each.components) {
                missing.clear();
                if (!each.query.has_value()) {
                    if (!player.isNull() && mirror.alive(player) && mirror.getErased(player, kComponent) == nullptr) {
                        missing.push_back(player);
                    }
                } else {
                    each.query->forEachChunk(mirror, [&](const world::ColumnChunk& chunk) {
                        for (const world::EntityHandle kEntity : chunk.entities) {
                            if (mirror.getErased(kEntity, kComponent) == nullptr) {
                                missing.push_back(kEntity);
                            }
                        }
                    });
                }
                const schema::ComponentDescriptor& kDescriptor = mirror.registry().descriptor(kComponent);
                startOf(kDescriptor.id, kDescriptor.size, started);
                for (const world::EntityHandle kEntity : missing) {
                    RAWFRAME_TRY(mirror.insertErased(kEntity, kComponent, started.data()));
                    // The player's own stay with it.
                    if (each.on.has_value()) {
                        given.push_back({.entity = kEntity, .component = kComponent});
                    }
                    ++statistics.attached;
                }
            }
        }
        return {};
    }
};

ClientPresentation::ClientPresentation(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

ClientPresentation::~ClientPresentation() = default;

result::Result<std::unique_ptr<ClientPresentation>> ClientPresentation::create(PresentationSettings settings) {
    const GameDescription& game = *settings.game;
    const bool kRiders = std::ranges::any_of(game.replicated, [](const std::string& name) {
        return name == physics3d::Attach3D::kComponentName || name == physics2d::Attach2D::kComponentName;
    });
    if (game.presentation.empty() && game.presented.empty() && game.framed.empty() && !settings.animation.has_value() &&
        !kRiders) {
        return std::unique_ptr<ClientPresentation>{};
    }
    auto state = std::make_unique<State>();
    for (const std::vector<GameSystem>* const kSystems : {&game.presented, &game.framed}) {
        for (const GameSystem& system : *kSystems) {
            state->all.push_back(&system);
        }
    }
    for (std::size_t index = 0; index < state->all.size(); ++index) {
        const GameSystem& system = *state->all[index];
        std::vector<std::string_view>& after = state->after.emplace_back();
        // The first frame system is after no present system: they run apart.
        if (index != 0 && index != game.presented.size()) {
            after.emplace_back(state->all[index - 1]->identity);
        }
        std::vector<schema::ComponentTypeId>& lookups = state->lookups.emplace_back();
        for (const std::string& name : system.lookups) {
            lookups.push_back(componentNamed(game, name)->id);
        }
        std::vector<KestColumn>& columns = state->columns.emplace_back();
        for (const GameColumn& column : system.columns) {
            if (column.entities) {
                columns.push_back(KestColumn{.component = {}, .element = {}, .entities = true});
                continue;
            }
            const GameComponent& component = *componentNamed(game, column.component);
            columns.push_back(
                KestColumn{.component = component.id, .element = component.kestType, .access = column.access});
        }
    }
    for (const GameComponent& component : game.components) {
        if (settings.program->layout(component.kestType).has_value()) {
            state->components.push_back(KestComponent{.component = component.id, .kestType = component.kestType});
        }
    }
    std::vector<std::size_t> sizes;
    for (const schema::ComponentDescriptor& descriptor : settings.descriptors) {
        sizes.push_back(descriptor.size);
    }
    // A mod's service answers the value it is given, and effects are the
    // simulation's to emit: a present system emits none it keeps.
    state->services = std::make_unique<ModServices>(game, sizes);
    state->effects = std::make_unique<EffectDoors>(game, false);
    RAWFRAME_TRY_ASSIGN(state->messages, MessageDoors::create(game, *settings.program, MessageDoors::Role::Read));
    RAWFRAME_TRY_ASSIGN(state->commands, CommandDoors::create(game, *settings.program, CommandDoors::Role::Quiet));
    // Queues are the server's World's: a present system declares none, so
    // the doors answer only with a refusal.
    RAWFRAME_TRY_ASSIGN(state->queues, QueueDoors::create(game, *settings.program));
    state->settings = std::move(settings);
    return std::unique_ptr<ClientPresentation>{new ClientPresentation{std::move(state)}};
}

void ClientPresentation::tellEmptyLookups(diagnostics::Emitter emitter) const {
    const GameDescription& game = *state_->settings.game;
    if (game.replicated.empty()) {
        return;
    }
    for (const GameSystem* const kSystem : state_->all) {
        for (const std::string& component : kSystem->lookups) {
            if (!clientCanHave(game, component)) {
                emitter.log(
                    diagnostics::Severity::Warning,
                    kLooksUpNothing,
                    "a present or frame system looks up a component that no line gives a client, so it finds none: it "
                    "is on no `replicate` line and no `presentation` line",
                    {diagnostics::field("system", kSystem->identity), diagnostics::field("component", component)});
            }
        }
    }
}

result::Status ClientPresentation::reload(std::shared_ptr<const kest::Program> program) {
    State& state = *state_;
    // Not bound yet, its systems are made from the new program when they are.
    if (state.systems != nullptr) {
        RAWFRAME_TRY(state.systems->reload(program));
    }
    state.settings.program = std::move(program);
    return {};
}

result::Status ClientPresentation::present(world::World& mirror,
                                           world::EntityHandle player,
                                           std::span<const world_replication::ReceivedMessage> arrived,
                                           std::uint64_t shown,
                                           world::TickRate rate,
                                           diagnostics::Emitter emitter) {
    State& state = *state_;
    if (state.bound != &mirror) {
        RAWFRAME_TRY(state.bind(mirror));
    }
    ++state.statistics.ticks;
    state.restart(mirror);
    RAWFRAME_TRY(state.detach(mirror, player));
    RAWFRAME_TRY(state.attach(mirror, player));
    state.playerDoor.player = player;
    // What was drawn for the tick before goes as its time is up.
    state.debugDoor.rate = rate;
    if (state.debugDoor.drawings != nullptr) {
        state.debugDoor.drawings->advance();
    }
    state.messages->arrived(arrived);
    if (state.systems != nullptr) {
        state.systems->showTick(shown);
        state.log->showTick(shown);
    }
    RAWFRAME_TRY_ASSIGN(const world::TickReport kReport, state.schedule->runTick(mirror, state.tick, rate, emitter));
    state.statistics.systemsFailed += kReport.failures.size();
    state.failures.report(kReport, shown, rate, emitter);
    if (state.animation != nullptr) {
        RAWFRAME_TRY(state.animation->play(mirror, rate));
    }
    return {};
}

result::Status ClientPresentation::carry(world::World& mirror,
                                         world_replication::ShownInstead& instead,
                                         float seconds,
                                         ShownRiders& shown) {
    State& state = *state_;
    if (state.carried != &mirror) {
        const schema::SchemaRegistry& registry = mirror.registry();
        state.riders.reset();
        state.flatRiders.reset();
        if (registry.find(physics3d::Attach3D::kComponentTypeId).has_value()) {
            RAWFRAME_TRY_ASSIGN(state.riders, Riders3D::resolve(registry));
        }
        if (registry.find(physics2d::Attach2D::kComponentTypeId).has_value()) {
            RAWFRAME_TRY_ASSIGN(state.flatRiders, Riders2D::resolve(registry));
        }
        state.carried = &mirror;
    }
    if (state.riders.has_value()) {
        state.riders->carry(mirror, instead, seconds, shown);
    }
    if (state.flatRiders.has_value()) {
        state.flatRiders->carry(mirror, instead, seconds, shown);
    }
    return {};
}

result::Status ClientPresentation::frame(world::World& mirror,
                                         world::EntityHandle player,
                                         ShownFrame shown,
                                         world::TickRate rate,
                                         diagnostics::Emitter emitter,
                                         const execution::MonotonicSource* clock) {
    State& state = *state_;
    if (state.animation != nullptr) {
        state.animation->show(shown.share);
    }
    // Nothing is attached to a mirror before its first tick.
    if (state.bound != &mirror || !state.frameSchedule.has_value()) {
        return {};
    }
    state.playerDoor.player = player;
    state.systems->showTick(shown.tick);
    state.log->showTick(shown.tick);
    const float kSeconds = std::isfinite(shown.seconds) ? std::clamp(shown.seconds, 0.0F, kMostFrameSeconds) : 0;
    state.frameDoor = {.framing = true, .seconds = state.frame.value == 0 ? 0 : kSeconds, .tick = shown.at};
    state.animationDoors.framing = true;
    state.systems->keepToColumns(true);
    result::Result<world::TickReport> report = state.frameSchedule->runTick(mirror, state.frame, rate, emitter, clock);
    state.systems->keepToColumns(false);
    state.frameDoor.framing = false;
    state.animationDoors.framing = false;
    if (!report.has_value()) {
        return std::unexpected{std::move(report).error()};
    }
    ++state.statistics.frames;
    for (const world::TickReport::SystemTime& kTime : report->times) {
        state.statistics.frameNanoseconds += kTime.nanoseconds;
    }
    state.statistics.systemsFailed += report->failures.size();
    // By the ticks presented: a second is then a second at any frame rate.
    state.frameFailures.report(*report, state.tick.value, rate, emitter);
    return {};
}

void ClientPresentation::hover(std::int64_t code) noexcept {
    state_->uiDoor.hovered = code;
}

void ClientPresentation::askUi(const UiQueries* queries, std::size_t player) noexcept {
    state_->uiDoor.queries = queries;
    state_->uiDoor.player = player;
}

void ClientPresentation::seeThrough(const ViewQueries* views, std::size_t player) noexcept {
    state_->viewDoor = {.queries = views, .player = player};
}

void ClientPresentation::drawIn(PresentedDrawings* drawings) noexcept {
    state_->debugDoor.drawings = drawings;
}

void ClientPresentation::setVolumesIn(PresentedVolumes* volumes) noexcept {
    state_->soundDoor.volumes = volumes;
}

void ClientPresentation::hearLevelsIn(HeardLevels* heard) noexcept {
    state_->soundDoor.heard = heard;
}

void ClientPresentation::setCursorIn(PresentedCursor* cursor) noexcept {
    state_->cursorDoor.cursor = cursor;
}

void ClientPresentation::recordOn(execution::Timeline* timeline) noexcept {
    state_->timeline = timeline;
}

void ClientPresentation::startWith(const PresentationStarts* starts) noexcept {
    state_->starts = starts;
}

PresentationStatistics ClientPresentation::statistics() const noexcept {
    return state_->statistics;
}

const world_animation::AnimationQueries* ClientPresentation::poses(const world::World& world) const noexcept {
    return state_->bound == &world ? state_->animation.get() : nullptr;
}

world_animation::AnimationStatistics ClientPresentation::animationStatistics() const noexcept {
    return state_->animation != nullptr ? state_->animation->statistics() : world_animation::AnimationStatistics{};
}

namespace {

constexpr diagnostics::EventIdentity kPresentedSummary{"world_kest", "presented_summary"};
constexpr diagnostics::EventIdentity kUnpresented{"world_kest", "presentation_unavailable"};
constexpr diagnostics::EventIdentity kPresentReloaded{"world_kest", "present_reloaded"};
constexpr diagnostics::EventIdentity kPresentReloadRefused{"world_kest", "present_reload_refused"};
constexpr std::string_view kPresentedMaybe[] = {kPresentationPlan.name,
                                                world_replication::kClientWorlds.name,
                                                kUiQueries.name,
                                                kViewQueries.name,
                                                kPresentationStarts.name};
constexpr std::uint64_t kMostTicksPerFrame = 4;
constexpr std::uint32_t kServer = composition::only(composition::TargetRole::DedicatedServer);
constexpr std::string_view kPresentedProvided[] = {world_animation::kPresentedPoses.name,
                                                   kPresentedVolumes.name,
                                                   kHeardLevels.name,
                                                   kPresentedDrawings.name,
                                                   kPresentedCursor.name,
                                                   kShownRiders.name};

/// Presents the Worlds of the process's local players, each a frame,
/// and tells what draws them the poses it played them with.
class PresentedParticipant final : public composition::Participant, public world_animation::PresentedPoses {
public:
    result::Status load(composition::ParticipantContext& context) {
        if (!context.has(kPresentationPlan.name) || !context.has(world_replication::kClientWorlds.name)) {
            return {};
        }
        RAWFRAME_TRY_ASSIGN(const PresentationPlan* plan, context.capability(kPresentationPlan));
        RAWFRAME_TRY_ASSIGN(world_replication::ClientWorlds * clients,
                            context.capability(world_replication::kClientWorlds));
        for (std::size_t player = 0; player < std::max<std::size_t>(clients->localPlayers(), 1); ++player) {
            Presented presented;
            RAWFRAME_TRY_ASSIGN(presented.presentation, plan->presentation());
            if (presented.presentation == nullptr) {
                return {};
            }
            presented.presentation->setVolumesIn(&volumes_);
            presented.presentation->recordOn(context.timeline());
            presented.presentation->hearLevelsIn(&heard_);
            // One window, one cursor: the first player's present systems
            // ask for it.
            if (player == 0) {
                presented.presentation->setCursorIn(&cursor_);
            }
            // The first player's present systems draw over the scene, which
            // is the first player's view.
            if (player == 0) {
                presented.presentation->drawIn(&drawings_);
            }
            presented_.push_back(std::move(presented));
        }
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kRate, context.configuration().unsignedInteger("world.tick_rate", 60));
        RAWFRAME_TRY_ASSIGN(rate_,
                            world::TickRate::of(static_cast<std::uint32_t>(std::clamp<std::uint64_t>(kRate, 1, 1000))));
        clients_ = clients;
        plan_ = plan;
        program_ = plan->program();
        if (context.has(kUiQueries.name)) {
            RAWFRAME_TRY_ASSIGN(ui_, context.capability(kUiQueries));
            for (std::size_t player = 0; player < presented_.size(); ++player) {
                presented_[player].presentation->askUi(ui_, player);
            }
        }
        if (context.has(kViewQueries.name)) {
            RAWFRAME_TRY_ASSIGN(const ViewQueries* views, context.capability(kViewQueries));
            for (std::size_t player = 0; player < presented_.size(); ++player) {
                presented_[player].presentation->seeThrough(views, player);
            }
        }
        if (context.has(kPresentationStarts.name)) {
            RAWFRAME_TRY_ASSIGN(const PresentationStarts* starts, context.capability(kPresentationStarts));
            for (Presented& each : presented_) {
                each.presentation->startWith(starts);
            }
        }
        return {};
    }

    result::Status start(composition::ParticipantContext& context) noexcept override {
        emitter_ = context.emitter();
        clock_ = &context.clock();
        // The players' systems are the same, so they are told of once.
        if (!presented_.empty()) {
            presented_.front().presentation->tellEmptyLookups(emitter_);
        }
        return {};
    }

    composition::CapabilityObject provide(std::string_view capability) noexcept override {
        if (capability == world_animation::kPresentedPoses.name) {
            return composition::provideAs<world_animation::PresentedPoses>(*this);
        }
        if (capability == kPresentedVolumes.name) {
            return composition::provideAs<PresentedVolumes>(volumes_);
        }
        if (capability == kHeardLevels.name) {
            return composition::provideAs<HeardLevels>(heard_);
        }
        if (capability == kPresentedCursor.name) {
            return composition::provideAs<PresentedCursor>(cursor_);
        }
        if (capability == kPresentedDrawings.name) {
            return composition::provideAs<PresentedDrawings>(drawings_);
        }
        if (capability == kShownRiders.name) {
            return composition::provideAs<ShownRiders>(riders_);
        }
        return {};
    }

    const world_animation::AnimationQueries* posesOf(const world::World& world) const noexcept override {
        for (const Presented& each : presented_) {
            if (const world_animation::AnimationQueries* kPoses = each.presentation->poses(world)) {
                return kPoses;
            }
        }
        return nullptr;
    }

    void runHostPhase(composition::HostPhase phase, const composition::HostFrame& frame) noexcept override {
        if (phase != composition::HostPhase::RunWorlds || clients_ == nullptr) {
            return;
        }
        follow();
        // The frames are counted on the first player's World; the others
        // are presented as many ticks.
        const world_replication::ClientView kFirst = clients_->client(clients_->playerClient().value_or(0));
        if (kFirst.world == nullptr) {
            last_.reset();
            return;
        }
        if (!last_.has_value()) {
            last_ = frame.now;
        }
        const float kSeconds = static_cast<float>((frame.now - *last_).nanoseconds) / 1e9F;
        owed_.nanoseconds += (frame.now - *last_).nanoseconds;
        last_ = frame.now;
        const std::uint64_t kTicks = rate_.ticksIn(owed_);
        owed_.nanoseconds -=
            static_cast<std::int64_t>(kTicks * std::uint64_t{rate_.seconds} * 1'000'000'000U / rate_.ticks);
        riders_.shifts.clear();
        for (std::size_t player = 0; player < presented_.size(); ++player) {
            Presented& each = presented_[player];
            const std::size_t kClient = player == 0 ? clients_->playerClient().value_or(0) : player;
            const world_replication::ClientView kView = clients_->client(kClient);
            if (kView.world == nullptr) {
                continue;
            }
            // An editor's World is no mirror: what is written into it stays.
            if (kView.instead != nullptr &&
                !went(each.presentation->carry(*kView.world, *kView.instead, kSeconds, riders_))) {
                return;
            }
            // What arrived since the last frame is read by its first tick; a
            // frame with no tick leaves it for the next.
            if (kTicks != 0) {
                each.seenMessages = clients_->readMessages(kClient, each.seenMessages, each.arrived);
            }
            // The mouse is the first player's.
            each.presentation->hover(player == 0 && ui_ != nullptr ? ui_->hovered() : 0);
            for (std::uint64_t tick = 0; tick < std::min(kTicks, kMostTicksPerFrame); ++tick) {
                const std::span<const world_replication::ReceivedMessage> kArrived =
                    tick == 0 ? std::span{each.arrived} : std::span<const world_replication::ReceivedMessage>{};
                if (!went(each.presentation->present(
                        *kView.world, kView.owned, kArrived, kView.tick.value_or(0), rate_, emitter_))) {
                    return;
                }
            }
            // In every frame, whether it owed a tick or not.
            const std::uint64_t kTick = kView.tick.value_or(0);
            if (!went(each.presentation->frame(
                    *kView.world,
                    kView.owned,
                    {.tick = kTick,
                     .at = kView.moment.value_or(0),
                     .seconds = kSeconds,
                     .share = static_cast<double>(owed_.nanoseconds) * rate_.ticks / (1e9 * rate_.seconds)},
                    rate_,
                    emitter_,
                    clock_))) {
                return;
            }
        }
        dropped_ += kTicks - std::min(kTicks, kMostTicksPerFrame);
    }

    void stop() noexcept override {
        if (presented_.empty() || presented_.front().presentation->statistics().ticks == 0) {
            return;
        }
        // The first player's; the others' are presented alike.
        const PresentationStatistics kPresented = presented_.front().presentation->statistics();
        const world_animation::AnimationStatistics kAnimated = presented_.front().presentation->animationStatistics();
        emitter_.log(diagnostics::Severity::Info,
                     kPresentedSummary,
                     "what one client's World was presented",
                     {diagnostics::field("ticks", kPresented.ticks),
                      diagnostics::field("ticksDropped", dropped_),
                      diagnostics::field("attached", kPresented.attached),
                      diagnostics::field("restarted", kPresented.restarted),
                      diagnostics::field("bound", kPresented.bound),
                      diagnostics::field("systemsFailed", kPresented.systemsFailed),
                      diagnostics::field("frames", kPresented.frames),
                      diagnostics::field("frameSystemsNanoseconds", kPresented.frameNanoseconds),
                      diagnostics::field("animationSteps", kAnimated.steps),
                      diagnostics::field("instancesMade", kAnimated.instancesMade),
                      diagnostics::field("animatorsRefused", kAnimated.animatorsRefused),
                      diagnostics::field("players", static_cast<std::uint64_t>(presented_.size()))});
    }

private:
    /// Whether a client's World was presented; where it cannot be, it is said
    /// and none is from here on.
    bool went(const result::Status& presented) noexcept {
        if (!presented.has_value()) {
            emitter_.log(diagnostics::Severity::Warning,
                         kUnpresented,
                         "a client's World cannot be presented: it is drawn as it arrives",
                         {diagnostics::field("reason", std::string{presented.error().description()})});
            clients_ = nullptr;
        }
        return presented.has_value();
    }

    /// The game's program, where it reloaded since the last frame, given
    /// to each player's presentation; refused, the running one stays.
    void follow() noexcept {
        std::shared_ptr<const kest::Program> program = plan_->program();
        if (program == program_) {
            return;
        }
        program_ = program;
        for (Presented& each : presented_) {
            const result::Status kReloaded = each.presentation->reload(program);
            if (!kReloaded.has_value()) {
                emitter_.log(diagnostics::Severity::Warning,
                             kPresentReloadRefused,
                             "a reloaded program was not given to the present systems; the running one continues",
                             {diagnostics::field("error", kReloaded.error().description())});
                return;
            }
        }
        emitter_.log(diagnostics::Severity::Info, kPresentReloaded, "the present systems run the reloaded program");
    }

    const PresentationPlan* plan_ = nullptr;
    std::shared_ptr<const kest::Program> program_;
    world_replication::ClientWorlds* clients_ = nullptr;
    const UiQueries* ui_ = nullptr;
    /// The player's volumes its present systems set.
    PresentedVolumes volumes_;
    /// What the client hears: one mixer for every local player.
    HeardLevels heard_;
    PresentedCursor cursor_;
    ShownRiders riders_;
    PresentedDrawings drawings_;
    /// Each local player's presentation, and the game messages it has read.
    struct Presented {
        std::unique_ptr<ClientPresentation> presentation;
        std::uint64_t seenMessages = 0;
        std::vector<world_replication::ReceivedMessage> arrived;
    };
    std::vector<Presented> presented_;
    world::TickRate rate_;
    const execution::MonotonicSource* clock_ = nullptr;
    std::optional<execution::MonotonicInstant> last_;
    execution::MonotonicDuration owed_;
    std::uint64_t dropped_ = 0;
    diagnostics::Emitter emitter_;
};

result::Result<composition::ParticipantOwner> makePresented(composition::ParticipantContext& context) noexcept {
    auto participant = std::make_unique<PresentedParticipant>();
    RAWFRAME_TRY(participant->load(context));
    return composition::ParticipantOwner{participant.release()};
}

} // namespace

void registerPresented(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "rawframe.world_kest.presented",
        .factory = &makePresented,
        .scope = composition::LifetimeScope::World,
        .providedCapabilities = kPresentedProvided,
        .optionalCapabilities = kPresentedMaybe,
        .eligibility = {.roles = ~kServer},
        // Stopping only reports: nothing it holds is waited for.
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
        .observabilityIdentity = "world_kest.presented",
        .budgetOwner = "world",
        .hostPhases = composition::hostPhaseBit(composition::HostPhase::RunWorlds),
    });
}

} // namespace rawframe::world_kest
