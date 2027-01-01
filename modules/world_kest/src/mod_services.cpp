#include "mod_services.h"

#include "rawframe/world_kest/errors.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace rawframe::world_kest {

namespace {

std::unexpected<result::Error> refuse(result::ErrorClass errorClass, WorldKestError error, std::string_view why) {
    return result::fail(errorClass, kWorldKestDomain, code(error), why);
}

/// Counts a failure, and keeps why of the first one not told yet.
void failed(ModServices::Service& service, const auto& why) {
    ++service.failures;
    service.failing = true;
    if (!service.failed.has_value()) {
        result::Error error = why().error();
        service.failed = service.sharedFuel != nullptr ? service.sharedFuel->told(std::move(error)) : std::move(error);
    }
}

void serve(kest::DoorCall& call, void* context) noexcept {
    ModServices::Service& service = *static_cast<ModServices::Service*>(context);
    if (!call.value(0, service.value)) {
        call.fail("a service's value is not the point's type");
        return;
    }
    call.spendFuel(service.value.size());
    std::uint64_t most = std::numeric_limits<std::uint64_t>::max();
    if (service.sharedFuel != nullptr) {
        most = service.sharedFuel->left(*service.tick);
        // The call, its one lend, and the copy of the value.
        const std::uint64_t kCall = std::min(most, std::uint64_t{2} + (service.value.size() / kCopiedBytesAStep));
        service.sharedFuel->take(kCall);
        most -= kCall;
    }
    if (service.machine != nullptr && most == 0) {
        // Of a mod put aside the value comes back as without a provider.
        if (!service.sharedFuel->aside()) {
            failed(service, [] {
                return refuse(result::ErrorClass::ResourceExhausted,
                              WorldKestError::SharedFuelExhausted,
                              "the mod's other calls of the tick spent the steps it may take (kest.mod_fuel_per_tick, "
                              "kest.all_mods_fuel_per_tick)");
            });
        }
    } else if (service.machine != nullptr) {
        // The provider works on a copy, which comes back only if its call
        // succeeded.
        service.lent = service.value;
        auto lent = service.machine->lend(service.lent.data(), 1, service.kestType, service.lent.size());
        if (lent.has_value()) {
            service.frame[0] = *lent;
            const std::uint64_t kSpentBefore = service.machine->fuelSpent();
            auto outcome = service.machine->call(service.entry, service.frame, kest::Fuel::Refill, most);
            if (service.sharedFuel != nullptr) {
                service.sharedFuel->take(service.machine->fuelSpent() - kSpentBefore);
            }
            service.machine->endLend(*lent);
            if (outcome.hasValue()) {
                service.value = service.lent;
                service.failing = false;
            } else {
                failed(service, [&outcome]() -> std::unexpected<result::Error> {
                    return outcome.isError() ? std::unexpected{std::move(outcome).takeError()}
                                             : refuse(result::ErrorClass::FailedPrecondition,
                                                      WorldKestError::Cancelled,
                                                      "the mod's machine was cancelled while its service ran");
                });
            }
        } else {
            failed(service, [&lent] {
                return std::unexpected{std::move(lent).error()};
            });
        }
    }
    static_cast<void>(call.answerValue(service.value));
}

} // namespace

ModServices::ModServices(const GameDescription& game, std::span<const std::size_t> sizes) {
    for (const GameExtensionPoint& point : game.mods.points) {
        if (point.kind != GameExtensionPoint::Kind::Service) {
            continue;
        }
        const auto kComponent = std::ranges::find(game.components, point.accepts, &GameComponent::name);
        auto& service = *services_.emplace_back(std::make_unique<Service>());
        service.door = "Mods." + point.name;
        service.point = point.name;
        service.kestType = kComponent->kestType;
        service.takes = {kest::Parameter{kest::Slot::Value, service.kestType}};
        service.gives = {kest::Parameter{kest::Slot::Value, service.kestType}};
        service.value.resize(sizes[static_cast<std::size_t>(kComponent - game.components.begin())]);
    }
}

result::Status ModServices::addDoors(kest::DoorTable& doors) {
    for (const std::unique_ptr<Service>& service : services_) {
        RAWFRAME_TRY(doors.add(kest::Door{.name = service->door,
                                          .function = &serve,
                                          .context = service.get(),
                                          .takes = service->takes,
                                          .gives = service->gives}));
    }
    return {};
}

result::Status ModServices::bind(std::span<const GameModProgram> programs,
                                 std::span<const std::unique_ptr<KestSystems>> machines) {
    for (std::size_t at = 0; at < programs.size() && at < machines.size(); ++at) {
        for (const ModProvider& provider : programs[at].providers) {
            const auto kService = std::ranges::find(services_, provider.point, [](const auto& each) {
                return each->point;
            });
            if (kService == services_.end()) {
                continue;
            }
            Service& service = **kService;
            kest::Machine& machine = machines[at]->machine();
            RAWFRAME_TRY_ASSIGN(service.entry, machine.entry(provider.function));
            service.machine = &machine;
            service.provider = programs[at].mod + "/" + provider.point + "/" + provider.function;
            service.sharedFuel = machines[at]->sharedFuel();
            service.tick = &tick_;
            service.frame.assign(std::max<std::size_t>(service.entry.frameSlots, 1), kest::Value{.integer = 0});
        }
    }
    return {};
}

std::uint64_t ModServices::failures() const noexcept {
    std::uint64_t total = 0;
    for (const std::unique_ptr<Service>& service : services_) {
        total += service->failures;
    }
    return total;
}

void ModServices::tellFailures(diagnostics::Emitter& emitter) {
    world::TickReport report;
    for (const std::unique_ptr<Service>& service : services_) {
        if (std::optional<result::Error> failed = std::exchange(service->failed, std::nullopt); failed.has_value()) {
            report.failures.push_back({.system = service->provider, .error = std::move(*failed)});
        }
        if (service->sharedFuel != nullptr && service->sharedFuel->aside()) {
            report.retired.push_back(service->provider);
        }
        if (service->failing) {
            report.unproven.push_back(service->provider);
        }
    }
    told_.report(report, tick_, rate_, emitter);
}

} // namespace rawframe::world_kest
