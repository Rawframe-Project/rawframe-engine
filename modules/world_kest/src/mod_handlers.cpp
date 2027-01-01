#include "mod_handlers.h"

#include "rawframe/kest/doors.h"
#include "rawframe/world_kest/errors.h"

#include <algorithm>
#include <array>
#include <optional>
#include <string>

namespace rawframe::world_kest {

namespace {

std::unexpected<result::Error> refused(std::string_view why, std::string_view mod, std::string_view name) {
    return std::unexpected<result::Error>{
        result::fail(result::ErrorClass::InvalidArgument, kWorldKestDomain, code(WorldKestError::ModRefused), why)
            .error()
            .withContext("mod", mod)
            .withContext("name", name)};
}

} // namespace

result::Result<std::vector<std::unique_ptr<KestSystems>>> modHandlers(const GameDescription& game,
                                                                      std::span<const kest::TypeLayout> layouts,
                                                                      const GameFiles& files,
                                                                      const kest::MachineLimits& limits,
                                                                      const ModTickLimits& tickLimits,
                                                                      ModFuelPart& fuel,
                                                                      KestTiming* timing) {
    std::vector<std::unique_ptr<KestSystems>> made;
    // Even parts, so that none is left less by what another takes.
    const std::uint64_t kEach =
        std::min(tickLimits.fuel, tickLimits.all / std::max<std::uint64_t>(files.modPrograms().size(), 1));
    for (const GameModProgram& mod : files.modPrograms()) {
        std::string report;
        auto program = GameFiles::compileMod(mod, {}, &report);
        if (!program.has_value()) {
            return std::unexpected<result::Error>{
                refused("a mod's program does not compile", mod.mod, mod.entry).error().withContext("report", report)};
        }
        // Its types of the game's components are the game's shapes: the
        // World holds the game's values, and the mod reads and writes them.
        const auto kSameShape = [&](const std::string& name) -> result::Result<const GameComponent*> {
            const auto kComponent = std::ranges::find(game.components, name, &GameComponent::name);
            const kest::TypeLayout& expected = layouts[static_cast<std::size_t>(kComponent - game.components.begin())];
            const auto kLayout = (*program)->layout(kComponent->kestType);
            if (!kLayout.has_value() || kLayout->mark != expected.mark) {
                return refused("a mod's Kest type of a component is not shaped as the game's", mod.mod, name);
            }
            return &*kComponent;
        };
        // Each handler's columns and names, kept while the systems are made.
        std::vector<std::vector<KestColumn>> columns;
        std::vector<std::string> identities;
        std::vector<std::vector<std::string_view>> after;
        for (const ModHandler& handler : mod.handlers) {
            const auto kPoint = std::ranges::find(game.mods.points, handler.point, &GameExtensionPoint::name);
            std::vector<KestColumn>& handlerColumns = columns.emplace_back();
            RAWFRAME_TRY_ASSIGN(const GameComponent* read, kSameShape(kPoint->accepts));
            handlerColumns.push_back(KestColumn{.component = read->id, .element = read->kestType});
            for (const std::string& name : kPoint->writes) {
                RAWFRAME_TRY_ASSIGN(const GameComponent* written, kSameShape(name));
                handlerColumns.push_back(
                    KestColumn{.component = written->id, .element = written->kestType, .access = world::Access::Write});
            }
            identities.push_back(mod.mod + "/" + handler.point + "/" + handler.function);
            after.push_back({kPoint->after});
        }
        for (const ModProvider& provider : mod.providers) {
            const auto kPoint = std::ranges::find(game.mods.points, provider.point, &GameExtensionPoint::name);
            RAWFRAME_TRY(kSameShape(kPoint->accepts));
        }
        // Each replacement takes the game system's place: its identity, phase,
        // columns, order, and streams, with the mod's function.
        std::vector<const GameSystem*> replaced;
        for (const ModReplacement& replacement : mod.replacements) {
            const auto kPoint = std::ranges::find(game.mods.points, replacement.point, &GameExtensionPoint::name);
            const GameSystem& system = *std::ranges::find(game.systems, kPoint->accepts, &GameSystem::identity);
            std::vector<KestColumn>& systemColumns = columns.emplace_back();
            for (const GameColumn& column : system.columns) {
                if (column.entities) {
                    systemColumns.push_back(KestColumn{.component = {}, .element = {}, .entities = true});
                    continue;
                }
                // A filter lends nothing, so the mod need not name its type.
                if (column.access != world::Access::Read && column.access != world::Access::Write) {
                    const auto kFilter = std::ranges::find(game.components, column.component, &GameComponent::name);
                    systemColumns.push_back(
                        KestColumn{.component = kFilter->id, .element = {}, .access = column.access});
                    continue;
                }
                RAWFRAME_TRY_ASSIGN(const GameComponent* component, kSameShape(column.component));
                systemColumns.push_back(
                    KestColumn{.component = component->id, .element = component->kestType, .access = column.access});
            }
            replaced.push_back(&system);
        }
        std::vector<KestSystemDeclaration> declarations;
        for (std::size_t at = 0; at < mod.handlers.size(); ++at) {
            declarations.push_back(KestSystemDeclaration{.identity = identities[at],
                                                         .phase = world::Phase::Simulation,
                                                         .entry = mod.handlers[at].function,
                                                         .columns = columns[at],
                                                         .after = after[at],
                                                         .before = {},
                                                         .randomStreams = {}});
        }
        std::vector<std::vector<std::string_view>> orders;
        for (std::size_t at = 0; at < replaced.size(); ++at) {
            const GameSystem& system = *replaced[at];
            orders.emplace_back(system.after.begin(), system.after.end());
            orders.emplace_back(system.before.begin(), system.before.end());
            orders.emplace_back(system.randomStreams.begin(), system.randomStreams.end());
        }
        for (std::size_t at = 0; at < replaced.size(); ++at) {
            const GameSystem& system = *replaced[at];
            declarations.push_back(KestSystemDeclaration{.identity = system.identity,
                                                         .phase = system.phase,
                                                         .entry = mod.replacements[at].function,
                                                         .columns = columns[mod.handlers.size() + at],
                                                         .after = orders[3 * at],
                                                         .before = orders[(3 * at) + 1],
                                                         .randomStreams = orders[(3 * at) + 2]});
        }
        kest::DoorTable doors;
        RAWFRAME_TRY(kest::addStandardMath(doors));
        const auto kShared = std::make_shared<SharedFuel>(kEach, tickLimits.mostSpent);
        auto systems = KestSystems::create(KestSystemsSettings{.program = std::move(*program),
                                                               .doors = std::move(doors),
                                                               .components = {},
                                                               .prefabs = {},
                                                               .limits = limits,
                                                               .sharedFuel = kShared,
                                                               .trust = kest::Trust::Untrusted,
                                                               .systems = declarations,
                                                               .timing = timing});
        if (!systems.has_value()) {
            return std::unexpected<result::Error>{std::move(systems).error().withContext("mod", mod.mod)};
        }
        // Each provider takes `values: [T]`, the point's type shaped as the
        // game's (checked above), and answers nothing: it rewrites
        // `values[0]`.
        for (const ModProvider& provider : mod.providers) {
            kest::Machine& machine = (*systems)->machine();
            const std::array<kest::Argument, 1> kTakes = {kest::Argument{.slot = kest::Slot::I64, .lent = true}};
            const auto kEntry = machine.entry(provider.function);
            if (!kEntry.has_value() || !machine.checkArguments(*kEntry, kTakes).has_value() ||
                !machine.checkAnswer(*kEntry, std::nullopt).has_value()) {
                return refused("a mod's provider is not a function of its program taking `values: [T]` and "
                               "answering nothing",
                               mod.mod,
                               provider.function);
            }
        }
        fuel.add(mod.mod, kShared);
        made.push_back(std::move(*systems));
    }
    return made;
}

} // namespace rawframe::world_kest
