#include "predictor.h"

#include "animation_doors.h"
#include "command_doors.h"
#include "effect_doors.h"
#include "message_doors.h"
#include "mod_services.h"
#include "navigation.h"
#include "physics_doors.h"
#include "physics_facts.h"
#include "player_doors.h"
#include "queue_doors.h"
#include "rawframe/world/jumps.h"
#include "rawframe/world/schedule.h"
#include "rawframe/world/world.h"
#include "rawframe/world_kest/cursor_doors.h"
#include "rawframe/world_kest/debug_doors.h"
#include "rawframe/world_kest/errors.h"
#include "rawframe/world_kest/frame_doors.h"
#include "rawframe/world_kest/kest_systems.h"
#include "rawframe/world_kest/log_doors.h"
#include "rawframe/world_kest/sound_doors.h"
#include "rawframe/world_kest/view_doors.h"
#include "rawframe/world_runtime/system_failures.h"
#include "sequences.h"
#include "splines.h"
#include "ui_doors.h"
#include "waypoints.h"
#include "winds.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace rawframe::world_kest {

namespace {

constexpr diagnostics::EventIdentity kPredictedFailed{"world_kest", "predicted_failed"};
constexpr diagnostics::EventIdentity kPredictedRunsAgain{"world_kest", "predicted_runs_again"};

/// A system that is only put in order.
class Placeholder final : public world::System {
public:
    [[nodiscard]] result::Status run(world::SystemContext& /*context*/) noexcept override {
        return {};
    }
};

/// `scheduled`, what a client runs of `game`, a game's systems and the engine's
/// alike, compiled to run as the server runs them: what a client leaves out has
/// its place among them there, by its own order's words or by its name, and is
/// only left out here.
result::Result<world::Schedule> scheduleOfTheServer(const GameDescription& game,
                                                    const schema::SchemaRegistry& registry,
                                                    std::vector<world::SystemDeclaration> scheduled) {
    Placeholder placeholder;
    std::vector<world::SystemDeclaration> all = scheduled;
    std::set<std::string_view> known;
    for (const world::SystemDeclaration& system : all) {
        known.insert(system.identity);
    }
    // Once for each identity: who asks adds it.
    const auto kLacks = [&known](std::string_view identity) {
        return known.insert(identity).second;
    };
    std::vector<std::vector<std::string_view>> named;
    named.reserve(2 * game.systems.size());
    for (const GameSystem& system : game.systems) {
        if (kLacks(system.identity)) {
            const std::vector<std::string_view>& after = named.emplace_back(system.after.begin(), system.after.end());
            const std::vector<std::string_view>& before =
                named.emplace_back(system.before.begin(), system.before.end());
            all.push_back({.identity = system.identity,
                           .phase = system.phase,
                           .after = after,
                           .before = before,
                           .system = &placeholder});
        }
    }
    if (game.navigation.has_value()) {
        for (world::SystemDeclaration& each : navigationOrder()) {
            each.system = &placeholder;
            known.insert(each.identity);
            all.push_back(each);
        }
    }
    // The engine's other systems a client leaves out say no order of their own,
    // so each counts only where one of these names it.
    for (std::size_t at = 0; at < all.size(); ++at) {
        const world::SystemDeclaration kEach = all[at];
        for (const std::span<const std::string_view> kNames : {kEach.after, kEach.before}) {
            for (const std::string_view kName : kNames) {
                if (kLacks(kName)) {
                    all.push_back({.identity = kName, .phase = kEach.phase, .system = &placeholder});
                }
            }
        }
    }
    RAWFRAME_TRY_ASSIGN(const world::Schedule kServers, world::Schedule::compile(all, registry));
    // Each after the one before it in its phase.
    std::vector<world::SystemDeclaration*> ordered;
    std::map<std::string_view, world::SystemDeclaration*> byIdentity;
    for (world::SystemDeclaration& system : scheduled) {
        byIdentity.emplace(system.identity, &system);
    }
    for (const std::string& identity : kServers.order()) {
        const auto kHere = byIdentity.find(identity);
        if (kHere != byIdentity.end()) {
            ordered.push_back(kHere->second);
        }
    }
    for (std::size_t at = 0; at < ordered.size(); ++at) {
        world::SystemDeclaration& system = *ordered[at];
        const bool kFollows = at > 0 && ordered[at - 1]->phase == system.phase;
        system.after = kFollows ? std::span{&ordered[at - 1]->identity, 1} : std::span<const std::string_view>{};
        system.before = {};
        system.first = false;
    }
    return world::Schedule::compile(scheduled, registry);
}

class KestPredictor final : public world_replication::Predictor {
public:
    KestPredictor() = default;
    ~KestPredictor() override {
        // Taken back before its physics ends, so no reader meets it gone.
        if (statics_ != nullptr) {
            statics_->remove(physics3d_.get());
        }
    }

    result::Status build(const PredictorSettings& settings) {
        const GameDescription& game = *settings.game;
        emitter_ = settings.emitter;
        schema::RegistryBuilder builder;
        for (const schema::ComponentDescriptor& descriptor : settings.descriptors) {
            builder.add(descriptor);
        }
        RAWFRAME_TRY_ASSIGN(registry_, builder.freeze());
        world_.emplace(registry_);
        RAWFRAME_TRY_ASSIGN(player_, world_->create());
        // parseGame has checked every name.
        const auto kIdOf = [&game](std::string_view name) {
            return componentNamed(game, name)->id;
        };
        for (const std::string& name : game.player) {
            const schema::ComponentTypeId kId = kIdOf(name);
            RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kRuntime, registry_->find(kId));
            std::vector<std::byte> zero(registry_->descriptor(kRuntime).size);
            RAWFRAME_TRY(world_->insertErased(player_, kRuntime, zero.data()));
        }
        RAWFRAME_TRY_ASSIGN(input_, registry_->find(kIdOf(game.input)));

        // The predicted systems, with storage of their own for everything a
        // declaration views.
        for (const GameComponent& component : game.components) {
            if (settings.program->layout(component.kestType).has_value()) {
                components_.push_back(KestComponent{.component = component.id, .kestType = component.kestType});
            }
        }
        for (const GameSystem& system : game.systems) {
            if (!system.predicted) {
                continue;
            }
            Declared& declared = declared_.emplace_back();
            declared.system = &system;
            for (const GameColumn& column : system.columns) {
                if (column.entities) {
                    declared.columns.push_back(KestColumn{.component = {}, .element = {}, .entities = true});
                    continue;
                }
                const GameComponent& component = *componentNamed(game, column.component);
                declared.columns.push_back(
                    KestColumn{.component = component.id, .element = component.kestType, .access = column.access});
            }
            declared.after.assign(system.after.begin(), system.after.end());
            declared.before.assign(system.before.begin(), system.before.end());
            for (const std::string& name : system.lookups) {
                declared.lookups.push_back(kIdOf(name));
            }
        }
        std::vector<KestSystemDeclaration> declarations;
        for (const Declared& declared : declared_) {
            declarations.push_back(KestSystemDeclaration{.identity = declared.system->identity,
                                                         .phase = declared.system->phase,
                                                         .entry = declared.system->entry,
                                                         .columns = declared.columns,
                                                         .after = declared.after,
                                                         .before = declared.before,
                                                         .randomStreams = {},
                                                         .lookups = declared.lookups});
        }
        kest::DoorTable doors;
        RAWFRAME_TRY(kest::addStandardMath(doors));
        // A predicting client plays no animation: its doors refuse.
        RAWFRAME_TRY(addAnimationDoors(doors, &animationDoors_));
        // Nor tells its systems whose client it is: they must decide what
        // the server's do.
        RAWFRAME_TRY(addPlayerDoor(doors, nullptr));
        RAWFRAME_TRY(addUiDoors(doors, nullptr));
        RAWFRAME_TRY(addViewDoors(doors, nullptr));
        RAWFRAME_TRY(addSoundDoors(doors, nullptr));
        RAWFRAME_TRY(addCursorDoors(doors, nullptr));
        RAWFRAME_TRY(addFrameDoors(doors, nullptr));
        RAWFRAME_TRY(addDebugDoors(doors, nullptr));
        // Nor runs a mod: a service answers the value it is given, and the
        // server's state corrects what a provider would have changed.
        std::vector<std::size_t> sizes;
        for (const schema::ComponentDescriptor& descriptor : settings.descriptors) {
            sizes.push_back(descriptor.size);
        }
        services_ = std::make_unique<ModServices>(game, sizes);
        RAWFRAME_TRY(services_->addDoors(doors));
        effects_ = std::make_unique<EffectDoors>(game, true);
        RAWFRAME_TRY(effects_->addDoors(doors));
        // A client sends no message and reads none while it predicts.
        RAWFRAME_TRY_ASSIGN(messages_, MessageDoors::create(game, *settings.program, MessageDoors::Role::Quiet));
        RAWFRAME_TRY(messages_->addDoors(doors));
        RAWFRAME_TRY_ASSIGN(commands_, CommandDoors::create(game, *settings.program, CommandDoors::Role::Quiet));
        RAWFRAME_TRY(commands_->addDoors(doors));
        // A predicted system writes and reads no queue; the doors refuse.
        RAWFRAME_TRY_ASSIGN(queues_, QueueDoors::create(game, *settings.program));
        RAWFRAME_TRY(queues_->addDoors(doors));
        // Nor logs: what it predicts again and again, the server writes once.
        log_ = std::make_unique<GameLog>(LogSettings{});
        RAWFRAME_TRY(log_->addDoors(doors));
        dimensions_ = settings.physics3d.has_value() ? 3 : settings.physics.has_value() ? 2 : 0;
        if (dimensions_ != 0) {
            RAWFRAME_TRY(addPhysicsDoors(doors, dimensions_, &doorContext_));
        }
        // A client bakes no navmesh: its prediction is told there is no way.
        RAWFRAME_TRY(
            addNavigationDoors(doors, nullptr, game.navigation.has_value() ? &game.navigation->areas : nullptr));
        RAWFRAME_TRY(addGridDoors(doors, nullptr));
        RAWFRAME_TRY(addWaypointDoors(doors, nullptr));
        winds_ = GameWinds::of(game);
        RAWFRAME_TRY(addWindDoors(doors, winds_.get()));
        // Nor does it measure splines: a predicted follower finds none.
        RAWFRAME_TRY(addSplineDoors(doors, nullptr));
        // Nor sequences: a predicted reader finds no event.
        RAWFRAME_TRY(addSequenceDoors(doors, nullptr));
        // A sound's analysis it reads as the server does.
        analyses_ = settings.analyses;
        RAWFRAME_TRY(addAnalysisDoors(doors, analyses_.get()));
        const std::array<KestStaging*, 1> kStaging = {&doorContext_.held};
        RAWFRAME_TRY_ASSIGN(systems_,
                            KestSystems::create(KestSystemsSettings{
                                .program = settings.program,
                                .doors = std::move(doors),
                                .components = components_,
                                .limits = settings.limits,
                                .systems = declarations,
                                .staging = kStaging,
                                .jumpsHeard = std::ranges::contains(game.predicted, world::Jumps::kComponentName)}));
        std::vector<world::SystemDeclaration> scheduled;
        RAWFRAME_TRY(systems_->declareSystems(*registry_, scheduled));
        if (winds_ != nullptr) {
            RAWFRAME_TRY(winds_->declareSystems(*registry_, scheduled));
        }
        if (settings.timers.has_value()) {
            GameTimerSettings counted = *settings.timers;
            counted.destroys = false;
            timers_ = std::make_unique<GameTimers>(std::move(counted));
            RAWFRAME_TRY(timers_->declareSystems(*registry_, scheduled));
        }
        if (settings.physics.has_value()) {
            // In the air of its own World, not the server's.
            physics2d::Physics2DSettings flat = *settings.physics;
            flat.air = winds_ != nullptr ? winds_->field() : nullptr;
            RAWFRAME_TRY_ASSIGN(physics_, physics2d::Physics2D::create(flat));
            RAWFRAME_TRY(physics_->declareSystems(*registry_, scheduled));
            doorContext_.queries = physics_.get();
        }
        if (settings.physics3d.has_value()) {
            physics3d::Physics3DSettings solid = *settings.physics3d;
            solid.air = winds_ != nullptr ? winds_->field() : nullptr;
            RAWFRAME_TRY_ASSIGN(physics3d_, physics3d::Physics3D::create(solid));
            RAWFRAME_TRY(physics3d_->declareSystems(*registry_, scheduled));
            doorContext_.queries3d = physics3d_.get();
            if (settings.statics != nullptr) {
                settings.statics->add(StaticsView{.geometry = physics3d_.get(), .world = &*world_});
                statics_ = settings.statics;
            }
        }
        if (dimensions_ != 0) {
            for (const auto& entity : settings.level) {
                RAWFRAME_TRY_ASSIGN(const world::EntityHandle kMade, world_->create());
                for (const auto& [kComponent, kBytes] : entity) {
                    RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kRuntime, registry_->find(kComponent));
                    std::vector<std::byte> value = kBytes;
                    RAWFRAME_TRY(world_->insertErased(kMade, kRuntime, value.data()));
                }
            }
        }
        RAWFRAME_TRY_ASSIGN(world::Schedule schedule, scheduleOfTheServer(game, *registry_, std::move(scheduled)));
        schedule_.emplace(std::move(schedule));
        schedule_->recordOn(settings.timeline);
        return {};
    }

    std::optional<std::span<const std::byte>> get(schema::ComponentTypeId component) const noexcept override {
        const auto kRuntime = registry_->find(component);
        if (!kRuntime.has_value() || !world_->hasErased(player_, *kRuntime)) {
            return std::nullopt;
        }
        return std::span{static_cast<const std::byte*>(world_->getErased(player_, *kRuntime)),
                         registry_->descriptor(*kRuntime).size};
    }

    result::Status set(schema::ComponentTypeId component, std::optional<std::span<const std::byte>> value) override {
        RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kRuntime, registry_->find(component));
        if (!value.has_value()) {
            return world_->hasErased(player_, kRuntime) ? world_->removeErased(player_, kRuntime) : result::Status{};
        }
        return put(player_, kRuntime, *value);
    }

    void rate(world::TickRate rate) noexcept override {
        rate_ = rate;
        // A session begins, whose ticks may be before the last one's.
        newest_ = 0;
    }

    result::Status place(std::span<const world_replication::NeighborValue> values) override {
        // Static bodies are the level's already.
        const PhysicsFacts kFacts = physicsFacts(dimensions_);
        const auto kStatic = [&kFacts, this](const world_replication::NeighborValue& value) {
            return dimensions_ != 0 && value.component == kFacts.body && value.value.size() > kFacts.motion &&
                   std::to_integer<std::uint8_t>(value.value[kFacts.motion]) ==
                       static_cast<std::uint8_t>(physics::Motion::Static);
        };
        std::map<std::uint32_t, Neighbor> kept;
        for (std::size_t first = 0; first < values.size();) {
            std::size_t last = first;
            bool skip = false;
            while (last < values.size() && values[last].entity == values[first].entity) {
                skip = skip || kStatic(values[last]);
                ++last;
            }
            if (!skip) {
                RAWFRAME_TRY(placeOne(values.subspan(first, last - first), kept));
            }
            first = last;
        }
        // Whatever the client no longer mirrors is gone here too.
        for (const auto& [net, neighbor] : neighbors_) {
            if (!kept.contains(net)) {
                static_cast<void>(world_->destroy(neighbor.entity));
            }
        }
        neighbors_ = std::move(kept);
        return {};
    }

    result::Status step(std::span<const std::byte> input, world::TickIndex tick) override {
        effects_->clear();
        // As the server does, only where the player has the component.
        if (world_->hasErased(player_, input_)) {
            RAWFRAME_TRY(put(player_, input_, input));
        }
        // A system that fails leaves the tick to the server's correction.
        // Run as the tick it predicts, resimulated or not.
        world::TickIndex running = tick;
        RAWFRAME_TRY_ASSIGN(const world::TickReport kReport, schedule_->runTick(*world_, running, rate_));
        // By the newest tick: a tick is stepped again after each correction.
        newest_ = std::max(newest_, tick.value);
        failures_.report(kReport, newest_, rate_, emitter_);
        if (!kReport.failures.empty()) {
            return result::fail(result::ErrorClass::Internal,
                                kWorldKestDomain,
                                code(WorldKestError::Cancelled),
                                "a predicted system failed");
        }
        return {};
    }

    std::span<const world_replication::StepEffect> effects() const noexcept override {
        return effects_->emitted();
    }

private:
    /// The entity standing for another entity the client mirrors, and the
    /// components it was given of it.
    struct Neighbor {
        world::EntityHandle entity;
        std::vector<schema::ComponentRuntimeId> given;
    };

    /// Gives the entity the value, over its own where it has the component.
    result::Status
    put(world::EntityHandle entity, schema::ComponentRuntimeId component, std::span<const std::byte> value) {
        if (value.size() != registry_->descriptor(component).size) {
            return result::fail(result::ErrorClass::InvalidArgument,
                                kWorldKestDomain,
                                code(WorldKestError::UnknownName),
                                "the value is not of its component's size");
        }
        if (void* const into = world_->writeErased(entity, component); into != nullptr) {
            std::memcpy(into, value.data(), value.size());
            return {};
        }
        std::vector<std::byte> copy(value.begin(), value.end());
        // A tag has no bytes, and is given from somewhere all the same.
        copy.resize(std::max<std::size_t>(copy.size(), 1));
        return world_->insertErased(entity, component, copy.data());
    }

    /// One other entity's values, onto the entity that stands for it here.
    result::Status placeOne(std::span<const world_replication::NeighborValue> values,
                            std::map<std::uint32_t, Neighbor>& kept) {
        const std::uint32_t kNet = values.front().entity;
        Neighbor& neighbor = kept[kNet];
        std::vector<schema::ComponentRuntimeId> before;
        if (const auto kFound = neighbors_.find(kNet); kFound != neighbors_.end()) {
            neighbor.entity = kFound->second.entity;
            before = kFound->second.given;
        } else {
            RAWFRAME_TRY_ASSIGN(neighbor.entity, world_->create());
        }
        for (const world_replication::NeighborValue& value : values) {
            RAWFRAME_TRY_ASSIGN(const schema::ComponentRuntimeId kRuntime, registry_->find(value.component));
            if (value.value.size() != registry_->descriptor(kRuntime).size) {
                continue;
            }
            RAWFRAME_TRY(put(neighbor.entity, kRuntime, value.value));
            neighbor.given.push_back(kRuntime);
        }
        // What it has no more is gone from here too, such as a collider taken
        // off, which the player would else still run into.
        for (const schema::ComponentRuntimeId kBefore : before) {
            if (std::ranges::find(neighbor.given, kBefore) == neighbor.given.end() &&
                world_->hasErased(neighbor.entity, kBefore)) {
                RAWFRAME_TRY(world_->removeErased(neighbor.entity, kBefore));
            }
        }
        return {};
    }

    struct Declared {
        const GameSystem* system = nullptr;
        std::vector<KestColumn> columns;
        std::vector<std::string_view> after;
        std::vector<std::string_view> before;
        std::vector<schema::ComponentTypeId> lookups;
    };

    std::shared_ptr<const schema::SchemaRegistry> registry_;
    std::optional<world::World> world_;
    world::EntityHandle player_;
    schema::ComponentRuntimeId input_;
    std::vector<KestComponent> components_;
    std::vector<Declared> declared_;
    std::unique_ptr<ModServices> services_;
    diagnostics::Emitter emitter_;
    world_runtime::SystemFailures failures_{
        kPredictedFailed, kPredictedRunsAgain, "a predicted system returned an error; the tick is the server's to say"};
    std::uint64_t newest_ = 0;
    /// What each step's predicted systems emitted.
    std::unique_ptr<EffectDoors> effects_;
    std::unique_ptr<MessageDoors> messages_;
    std::unique_ptr<CommandDoors> commands_;
    std::unique_ptr<GameTimers> timers_;
    std::unique_ptr<QueueDoors> queues_;
    std::unique_ptr<GameLog> log_;
    std::shared_ptr<const GameAnalyses> analyses_;
    std::unique_ptr<KestSystems> systems_;
    /// The game's physics dimensions, nought for none, and its physics.
    std::uint8_t dimensions_ = 0;
    std::unique_ptr<physics2d::Physics2D> physics_;
    std::unique_ptr<physics3d::Physics3D> physics3d_;
    /// Where its static geometry is lent while it lives.
    std::shared_ptr<PredictedStatics> statics_;
    /// A client knows no one's interest but its own: nothing is gated.
    PhysicsDoorContext doorContext_;
    std::unique_ptr<GameWinds> winds_;
    /// Never set: prediction plays no animation.
    AnimationDoorContext animationDoors_;
    std::optional<world::Schedule> schedule_;
    world::TickRate rate_;
    std::map<std::uint32_t, Neighbor> neighbors_;
};

} // namespace

result::Result<std::unique_ptr<world_replication::Predictor>> makePredictor(const PredictorSettings& settings) {
    auto predictor = std::make_unique<KestPredictor>();
    RAWFRAME_TRY(predictor->build(settings));
    return std::unique_ptr<world_replication::Predictor>{std::move(predictor)};
}

} // namespace rawframe::world_kest
