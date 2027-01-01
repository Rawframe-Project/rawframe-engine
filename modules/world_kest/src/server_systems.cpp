#include "server_systems.h"

#include "admission.h"
#include "player_doors.h"
#include "rawframe/world_kest/cursor_doors.h"
#include "rawframe/world_kest/debug_doors.h"
#include "rawframe/world_kest/frame_doors.h"
#include "rawframe/world_kest/layouts.h"
#include "rawframe/world_kest/program_check.h"
#include "rawframe/world_kest/sound_doors.h"
#include "rawframe/world_kest/view_doors.h"
#include "ui_doors.h"

#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <utility>

namespace rawframe::world_kest {

void ServerSystems::plan(const GameDescription& game,
                         const kest::Program& program,
                         std::span<const kest::TypeLayout> layouts) {
    // The parser made sure that each name is a component's.
    const auto kNamed = [&game](std::string_view name) -> const GameComponent& {
        return *componentNamed(game, name);
    };
    columns_.resize(game.systems.size());
    for (std::size_t index = 0; index < game.systems.size(); ++index) {
        const GameSystem& system = game.systems[index];
        for (const GameColumn& column : system.columns) {
            if (column.entities) {
                columns_[index].push_back(KestColumn{.component = {}, .element = {}, .entities = true});
                continue;
            }
            const GameComponent& component = kNamed(column.component);
            columns_[index].push_back(
                KestColumn{.component = component.id, .element = component.kestType, .access = column.access});
        }
        after_.emplace_back(system.after.begin(), system.after.end());
        before_.emplace_back(system.before.begin(), system.before.end());
        streams_.emplace_back(system.randomStreams.begin(), system.randomStreams.end());
        std::vector<schema::ComponentTypeId>& lookups = lookups_.emplace_back();
        for (const std::string& name : system.lookups) {
            lookups.push_back(kNamed(name).id);
        }
        std::vector<KestScan>& scans = scans_.emplace_back();
        for (const std::string& name : system.scans) {
            const GameComponent& component = kNamed(name);
            scans.push_back(KestScan{.component = component.id, .kestType = component.kestType});
        }
        std::vector<KestLifecycleTerm>& terms = lifecycle_.emplace_back();
        for (const GameSystem::Lifecycle& term : system.lifecycle) {
            if (term.kind == world::LifecycleKind::Destroyed) {
                terms.push_back(KestLifecycleTerm{.kind = term.kind, .component = {}, .kestType = {}});
                continue;
            }
            const GameComponent& component = kNamed(term.component);
            terms.push_back(
                KestLifecycleTerm{.kind = term.kind, .component = component.id, .kestType = component.kestType});
        }
    }
    for (std::size_t index = 0; index < game.systems.size(); ++index) {
        const GameSystem& system = game.systems[index];
        systems_.push_back(KestSystemDeclaration{.identity = system.identity,
                                                 .phase = system.phase,
                                                 .entry = system.entry,
                                                 .columns = columns_[index],
                                                 .after = after_[index],
                                                 .before = before_[index],
                                                 .randomStreams = streams_[index],
                                                 .lookups = lookups_[index],
                                                 .scans = scans_[index],
                                                 .lifecycle = lifecycle_[index]});
    }
    entityOffsets_.reserve(game.components.size());
    std::map<std::string_view, std::set<std::string_view>> entities = entityFieldsOf(game);
    for (std::size_t index = 0; index < game.components.size(); ++index) {
        const GameComponent& component = game.components[index];
        // What the program never names it cannot insert or remove.
        if (!program.shape(component.kestType).has_value()) {
            continue;
        }
        std::vector<std::size_t>& offsets = entityOffsets_.emplace_back();
        if (const std::set<std::string_view>& named = entities[component.name]; !named.empty()) {
            constexpr std::string_view kSlot = ".slot";
            for (const kest::Field& field : layouts[index].fields) {
                const std::string_view kName = field.name;
                if (kName.ends_with(kSlot) && named.contains(kName.substr(0, kName.size() - kSlot.size()))) {
                    offsets.push_back(field.offset);
                }
            }
        }
        components_.push_back(
            KestComponent{.component = component.id, .kestType = component.kestType, .entityFields = offsets});
    }
}

result::Status addServerDoors(kest::DoorTable& doors, const GameDescription& game, const ServerDoors& to) {
    RAWFRAME_TRY(kest::addStandardMath(doors));
    RAWFRAME_TRY(addAnimationDoors(doors, to.animation));
    // A server plays for everyone: it shows no one player.
    RAWFRAME_TRY(addPlayerDoor(doors, nullptr));
    RAWFRAME_TRY(addUiDoors(doors, nullptr));
    RAWFRAME_TRY(addViewDoors(doors, nullptr));
    RAWFRAME_TRY(addSoundDoors(doors, nullptr));
    RAWFRAME_TRY(addCursorDoors(doors, nullptr));
    RAWFRAME_TRY(addFrameDoors(doors, nullptr));
    RAWFRAME_TRY(addDebugDoors(doors, nullptr));
    RAWFRAME_TRY(to.mods.addDoors(doors));
    RAWFRAME_TRY(to.effects.addDoors(doors));
    RAWFRAME_TRY(to.messages.addDoors(doors));
    RAWFRAME_TRY(to.commands.addDoors(doors));
    RAWFRAME_TRY(to.queues.addDoors(doors));
    RAWFRAME_TRY(to.log.addDoors(doors));
    if (game.physics.has_value()) {
        RAWFRAME_TRY(addPhysicsDoors(doors, game.physics->dimensions, to.physics));
    }
    RAWFRAME_TRY(addSplineDoors(doors, to.splines));
    RAWFRAME_TRY(addSequenceDoors(doors, to.sequences));
    RAWFRAME_TRY(addAnalysisDoors(doors, to.analyses));
    RAWFRAME_TRY(
        addNavigationDoors(doors, to.navmesh, game.navigation.has_value() ? &game.navigation->areas : nullptr));
    RAWFRAME_TRY(addGridDoors(doors, to.grids));
    RAWFRAME_TRY(addWaypointDoors(doors, to.waypoints));
    return addWindDoors(doors, to.winds);
}

result::Status checkProgram(const GameDescription& game, std::shared_ptr<const kest::Program> program) {
    RAWFRAME_TRY(boundedTypes(game, *program));
    std::vector<kest::TypeLayout> layouts;
    std::vector<std::size_t> sizes;
    for (const GameComponent& component : game.components) {
        RAWFRAME_TRY_ASSIGN(kest::TypeLayout layout, componentLayout(game, *program, component));
        sizes.push_back(layout.size);
        layouts.push_back(std::move(layout));
    }
    // Nothing of it runs, so no door is called and what one speaks to may be
    // left out where the door does not ask for it to be made.
    ModServices mods{game, sizes};
    EffectDoors effects{game, false};
    RAWFRAME_TRY_ASSIGN(const auto kMessages, MessageDoors::create(game, *program, MessageDoors::Role::Send));
    RAWFRAME_TRY_ASSIGN(const auto kCommands, CommandDoors::create(game, *program, CommandDoors::Role::Read));
    RAWFRAME_TRY_ASSIGN(const auto kQueues, QueueDoors::create(game, *program));
    GameLog log{LogSettings{}};
    kest::DoorTable doors;
    RAWFRAME_TRY(addServerDoors(doors,
                                game,
                                ServerDoors{.mods = mods,
                                            .effects = effects,
                                            .messages = *kMessages,
                                            .commands = *kCommands,
                                            .queues = *kQueues,
                                            .log = log}));
    ServerSystems systems;
    systems.plan(game, *program, layouts);
    RAWFRAME_TRY_ASSIGN(
        const auto kMade,
        KestSystems::create(KestSystemsSettings{.program = program,
                                                .doors = std::move(doors),
                                                .components = systems.components(),
                                                .limits = {.heapBytes = std::size_t{64} << 20U, .fuelPerCall = 500'000},
                                                .systems = systems.systems()}));
    if (game.admission.empty()) {
        return {};
    }
    return KestAdmission::check(std::move(program),
                                game.admission,
                                kMade->doors(),
                                {.heapBytes = std::size_t{1} << 20U, .fuelPerCall = 100'000});
}

} // namespace rawframe::world_kest
