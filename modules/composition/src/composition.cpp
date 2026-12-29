#include "rawframe/composition/composition.h"

#include "rawframe/base/assert.h"

#include <algorithm>
#include <string>
#include <utility>

namespace rawframe::composition {

namespace {

constexpr diagnostics::EventIdentity kStopOverran{"composition", "participant_stop_overran"};
constexpr diagnostics::EventIdentity kDestroyOverran{"composition", "participant_destroy_overran"};

} // namespace

result::Status Participant::start(ParticipantContext&) noexcept {
    return {};
}

void Participant::quiesce() noexcept {
}

void Participant::stop() noexcept {
}

void Participant::runHostPhase(HostPhase, const HostFrame&) noexcept {
}

bool Participant::showsLoading() const noexcept {
    return false;
}

CapabilityObject Participant::provide(std::string_view) noexcept {
    return {};
}

bool ParticipantContext::has(std::string_view capability) const noexcept {
    for (const auto& resolved : composition_->slots_[index_].planned->capabilities) {
        if (resolved.capability == capability) {
            return true;
        }
    }
    return false;
}

std::string_view ParticipantContext::identity() const noexcept {
    return composition_->slots_[index_].planned->identity;
}

execution::CancellationScope& ParticipantContext::scope() noexcept {
    return *composition_->slots_[index_].scope->scope;
}

execution::OwnerId ParticipantContext::owner() const noexcept {
    return Composition::ownerFor(identity());
}

execution::Executor* ParticipantContext::cpuExecutor() const noexcept {
    return composition_->slots_[index_].cpuAdmitted ? composition_->services_.cpu : nullptr;
}

execution::Executor* ParticipantContext::blockingIoExecutor() const noexcept {
    return composition_->slots_[index_].blockingIoAdmitted ? composition_->services_.blockingIo : nullptr;
}

const execution::MonotonicSource& ParticipantContext::clock() const noexcept {
    return *composition_->services_.clock;
}

const execution::MonotonicSource& ParticipantContext::machineClock() const noexcept {
    return *composition_->services_.machine;
}

diagnostics::Emitter ParticipantContext::emitter() const noexcept {
    return composition_->services_.emitter;
}

execution::Timeline* ParticipantContext::timeline() const noexcept {
    return composition_->services_.timeline;
}

const Configuration& ParticipantContext::configuration() const noexcept {
    static const Configuration kEmpty;
    const Configuration* configuration = composition_->services_.configuration;
    return configuration != nullptr ? *configuration : kEmpty;
}

const HeldFiles* ParticipantContext::heldFiles() const noexcept {
    return composition_->services_.files;
}

bool ParticipantContext::admitting() const noexcept {
    const HostLifecycle* lifecycle = composition_->services_.lifecycle;
    return lifecycle != nullptr ? lifecycle->admitting() : composition_->running_;
}

void ParticipantContext::reportConnections(std::size_t connections) noexcept {
    Composition::Slot& slot = composition_->slots_[index_];
    if (composition_->reportsBeside(slot)) {
        slot.besideConnections = connections;
        return;
    }
    slot.connections = connections;
}

void ParticipantContext::reportMemory(std::uint64_t bytes) noexcept {
    Composition::Slot& slot = composition_->slots_[index_];
    if (composition_->reportsBeside(slot)) {
        slot.besideMemory = bytes;
        return;
    }
    slot.memory = bytes;
}

void ParticipantContext::keepInRow(bool keeps) noexcept {
    composition_->slots_[index_].inRow = keeps;
}

void ParticipantContext::holdTime(bool holds) noexcept {
    composition_->slots_[index_].holdsTime = holds;
}

void ParticipantContext::reportHealth(Health health, std::string_view reason) noexcept {
    Composition::Slot& slot = composition_->slots_[index_];
    if (composition_->reportsBeside(slot)) {
        slot.besideHealth = std::pair{health, reason};
        return;
    }
    slot.health = health;
    slot.healthReason = health == Health::Healthy ? std::string_view{} : reason;
}

void ParticipantContext::reportUndone(std::string_view reason) noexcept {
    if (Composition::Slot& slot = composition_->slots_[index_]; composition_->reportsBeside(slot)) {
        slot.besideUndone = slot.besideUndone.empty() ? reason : slot.besideUndone;
        return;
    }
    if (!composition_->undone_.has_value()) {
        composition_->undone_ = Undone{.reason = reason, .participant = composition_->slots_[index_].planned->identity};
    }
}

result::Result<CapabilityObject> ParticipantContext::resolve(std::string_view capability) noexcept {
    for (const auto& resolved : composition_->slots_[index_].planned->capabilities) {
        if (resolved.capability != capability) {
            continue;
        }
        if (resolved.provider == PlannedParticipant::kLent) {
            for (const LentCapability& lent : composition_->services_.lent) {
                if (lent.name == capability && lent.object.object != nullptr) {
                    return lent.object;
                }
            }
            return result::fail(result::ErrorClass::Internal,
                                kCompositionDomain,
                                code(CompositionError::CapabilityNotProvided),
                                "the plan names a capability the host did not lend");
        }
        // Providers come earlier in plan order, so this one is constructed.
        Participant& provider = *composition_->slots_[resolved.provider].object;
        const CapabilityObject kObject = provider.provide(capability);
        if (kObject.object == nullptr) {
            return result::fail(result::ErrorClass::Internal,
                                kCompositionDomain,
                                code(CompositionError::CapabilityNotProvided),
                                "a participant declared a capability it does not provide");
        }
        return kObject;
    }
    return result::fail(result::ErrorClass::FailedPrecondition,
                        kCompositionDomain,
                        code(CompositionError::CapabilityNotResolved),
                        "the plan did not resolve this capability for this participant");
}

Composition::Composition(const Plan& plan, const HostServices& services) noexcept : plan_(&plan), services_(services) {
    RAWFRAME_CHECK(services.clock != nullptr && services.scope != nullptr, "a composition needs a clock and a scope");
    if (services_.machine == nullptr) {
        services_.machine = services_.clock;
    }
}

Composition::~Composition() {
    stop();
}

execution::OwnerId Composition::ownerFor(std::string_view identity) noexcept {
    std::uint64_t hash = 0xCBF29CE484222325ULL;
    for (const char kCharacter : identity) {
        hash ^= static_cast<unsigned char>(kCharacter);
        hash *= 0x100000001B3ULL;
    }
    return execution::OwnerId{hash};
}

result::Status Composition::admit(Slot& slot) {
    const ExecutorRequirement& requirement = slot.planned->executor;
    const execution::OwnerId kOwner = ownerFor(slot.planned->identity);
    if (requirement.cpu) {
        RAWFRAME_CHECK(services_.cpu != nullptr, "planning checked the CPU executor exists");
        RAWFRAME_TRY(services_.cpu->admitOwner(kOwner, requirement.quota, slot.planned->identity));
        slot.cpuAdmitted = true;
    }
    if (requirement.blockingIo) {
        RAWFRAME_CHECK(services_.blockingIo != nullptr, "planning checked the blocking-I/O executor exists");
        RAWFRAME_TRY(services_.blockingIo->admitOwner(kOwner, requirement.quota, slot.planned->identity));
        slot.blockingIoAdmitted = true;
    }
    return {};
}

result::Status Composition::construct(std::size_t from, std::size_t to) {
    for (std::size_t index = from; index < to; ++index) {
        // A stop meanwhile, which only a Host that shows something can be asked
        // for: what is not begun would only be taken down again.
        if (services_.scope->cancelled()) {
            return result::fail(result::ErrorClass::Unavailable,
                                kCompositionDomain,
                                code(CompositionError::Stopped),
                                "the start was stopped before every participant was constructed");
        }
        Slot& slot = slots_[index];
        slot.planned = &plan_->participants()[index];
        for (std::size_t phase = 0; services_.timeline != nullptr && phase < kHostPhaseCount; ++phase) {
            if ((slot.planned->hostPhases & (1U << phase)) != 0) {
                slot.named[phase] = services_.timeline->name(std::string{slot.planned->identity} + " " +
                                                             std::string{describe(static_cast<HostPhase>(phase))});
            }
        }
        slot.scope = std::make_unique<ScopeHolder>(*services_.scope, slot.planned->cancellation.failure);
        if (!slot.scope->scope.has_value()) {
            auto error = std::move(slot.scope->scope).error();
            slot.scope.reset();
            return std::unexpected<result::Error>{std::move(error)};
        }
        slot.context = std::make_unique<ParticipantContext>(*this, index);
        RAWFRAME_TRY(admit(slot));
        RAWFRAME_TRY_ASSIGN(slot.object, slot.planned->factory(*slot.context));
        slot.state = ParticipantState::Constructed;
    }
    return {};
}

result::Status Composition::begin(std::size_t from, std::size_t to) {
    for (std::size_t index = from; index < to; ++index) {
        Slot& slot = slots_[index];
        slot.state = ParticipantState::Starting;
        // One whose start fails may already own work, so it is unwound with the
        // ones before.
        started_ = index + 1;
        RAWFRAME_TRY(slot.object->start(*slot.context));
        slot.state = ParticipantState::Running;
    }
    return {};
}

result::Status Composition::start() {
    RAWFRAME_CHECK(!running_ && slots_.empty(), "start on a composition that is already running");
    slots_.resize(plan_->participants().size());
    undone_.reset();
    // Construction of all, in plan order: nothing starts work before it is done.
    result::Status done = construct(0, slots_.size());
    if (done.has_value()) {
        done = begin(0, slots_.size());
    }
    if (!done.has_value()) {
        unwind(started_);
    }
    running_ = done.has_value();
    return done;
}

result::Status Composition::constructAhead() {
    RAWFRAME_CHECK(!running_ && slots_.empty(), "start on a composition that is already running");
    slots_.resize(plan_->participants().size());
    undone_.reset();
    return construct(0, plan_->ahead());
}

bool Composition::showsLoading() const noexcept {
    return std::ranges::any_of(std::span{slots_}.first(plan_->ahead()), [](const Slot& slot) {
        return slot.object->showsLoading();
    });
}

result::Status Composition::startAhead() {
    return begin(0, plan_->ahead());
}

result::Status Composition::constructRest() {
    return construct(plan_->ahead(), slots_.size());
}

result::Status Composition::startRest() {
    RAWFRAME_TRY(begin(plan_->ahead(), slots_.size()));
    running_ = true;
    return {};
}

void Composition::stop() noexcept {
    if (slots_.empty()) {
        return;
    }
    running_ = false;
    const execution::MonotonicInstant kBegin = services_.machine->now();
    unwind(started_);
    overran_ = services_.machine->now() - kBegin > plan_->shutdownBudget();
}

void Composition::unwind(std::size_t started) noexcept {
    std::vector<execution::MonotonicDuration> spent(slots_.size());
    const auto kTimed = [&](std::size_t index, auto&& step) {
        const execution::MonotonicInstant kBegin = services_.machine->now();
        step();
        spent[index] = spent[index] + (services_.machine->now() - kBegin);
    };

    // Quiesce in reverse start order: cancel the participant's scope, then let
    // it close admission.
    for (std::size_t index = started; index-- > 0;) {
        Slot& slot = slots_[index];
        slot.state = ParticipantState::Quiescing;
        kTimed(index, [&] {
            slot.scope->scope->cancel(execution::CancelReason::OwnerStopping);
            slot.object->quiesce();
        });
    }
    // Stop in reverse start order: dependents before their dependencies.
    for (std::size_t index = started; index-- > 0;) {
        Slot& slot = slots_[index];
        kTimed(index, [&] {
            slot.object->stop();
        });
        slot.state = ParticipantState::Stopped;
        if (spent[index] > slot.planned->lifecycle.stopBudget) {
            // It returned, so nothing it references is at risk: reported, not
            // fatal.
            services_.emitter.log(diagnostics::Severity::Warning,
                                  kStopOverran,
                                  "a participant's quiesce and stop exceeded its stop budget",
                                  {diagnostics::field("participant", std::string_view{slot.planned->identity}),
                                   diagnostics::field("nanoseconds", spent[index].nanoseconds)});
        }
    }
    // Destroy everything constructed, in reverse, then release admissions and
    // scopes.
    for (std::size_t index = slots_.size(); index-- > 0;) {
        Slot& slot = slots_[index];
        // Its destruction is its shutdown too: one past its stop budget is
        // named, as a stop is, so a slow shutdown says whose it was.
        const execution::MonotonicInstant kDestroying = services_.machine->now();
        slot.object.reset();
        if (const execution::MonotonicDuration kDestroyed = services_.machine->now() - kDestroying;
            slot.planned != nullptr && kDestroyed > slot.planned->lifecycle.stopBudget) {
            services_.emitter.log(diagnostics::Severity::Warning,
                                  kDestroyOverran,
                                  "a participant's destruction exceeded its stop budget",
                                  {diagnostics::field("participant", std::string_view{slot.planned->identity}),
                                   diagnostics::field("nanoseconds", kDestroyed.nanoseconds)});
        }
        slot.state = ParticipantState::Destroyed;
        const execution::OwnerId kOwner = ownerFor(slot.planned != nullptr ? slot.planned->identity : "");
        if (slot.cpuAdmitted) {
            static_cast<void>(services_.cpu->retireOwner(kOwner));
        }
        if (slot.blockingIoAdmitted) {
            static_cast<void>(services_.blockingIo->retireOwner(kOwner));
        }
        slot.context.reset();
        slot.scope.reset();
    }
    slots_.clear();
    started_ = 0;
}

void Composition::runHostPhase(HostPhase phase, const HostFrame& frame) noexcept {
    const std::uint16_t kBit = hostPhaseBit(phase);
    execution::MonotonicInstant begun = services_.machine->now();
    for (Slot& slot : std::span{slots_}.first(started_)) {
        if ((slot.planned->hostPhases & kBit) != 0) {
            slot.object->runHostPhase(phase, frame);
            const execution::MonotonicInstant kEnded = services_.machine->now();
            if (services_.timeline != nullptr) {
                services_.timeline->add(
                    {.began = begun, .ended = kEnded, .name = slot.named[static_cast<std::size_t>(phase)]});
            }
            (reportsBeside(slot) && phase == HostPhase::Present ? slot.besideTook
                                                                : slot.took[static_cast<std::size_t>(phase)]) =
                kEnded - begun;
            begun = kEnded;
        }
    }
}

void Composition::beginBeside() noexcept {
    beside_ = true;
}

void Composition::endBeside() noexcept {
    beside_ = false;
    constexpr std::uint16_t kPresent = hostPhaseBit(HostPhase::Present);
    for (std::size_t index = 0; index < started_; ++index) {
        Slot& slot = slots_[index];
        if ((slot.planned->hostPhases & kPresent) == 0) {
            continue;
        }
        slot.took[static_cast<std::size_t>(HostPhase::Present)] = slot.besideTook;
        ParticipantContext& context = *slot.context;
        if (const auto kConnections = std::exchange(slot.besideConnections, std::nullopt)) {
            context.reportConnections(*kConnections);
        }
        if (const auto kMemory = std::exchange(slot.besideMemory, std::nullopt)) {
            context.reportMemory(*kMemory);
        }
        if (const auto kHealth = std::exchange(slot.besideHealth, std::nullopt)) {
            context.reportHealth(kHealth->first, kHealth->second);
        }
        if (const std::string_view kUndone = std::exchange(slot.besideUndone, {}); !kUndone.empty()) {
            context.reportUndone(kUndone);
        }
    }
}

bool Composition::reportsBeside(const Slot& slot) const noexcept {
    return beside_ && slot.planned != nullptr && (slot.planned->hostPhases & hostPhaseBit(HostPhase::Present)) != 0;
}

bool Composition::keepsInRow() const noexcept {
    return std::ranges::any_of(run(), &Slot::inRow);
}

bool Composition::holdsTime() const noexcept {
    return std::ranges::any_of(run(), &Slot::holdsTime);
}

void Composition::phaseTimes(std::vector<PhaseTime>& into) const {
    into.clear();
    for (std::size_t phase = 0; phase < kHostPhaseCount; ++phase) {
        for (const Slot& slot : run()) {
            if ((slot.planned->hostPhases & (1U << phase)) != 0) {
                into.push_back(PhaseTime{.participant = slot.planned->identity,
                                         .phase = static_cast<HostPhase>(phase),
                                         .took = slot.took[phase]});
            }
        }
    }
}

ParticipantState Composition::state(std::string_view identity) const noexcept {
    for (const Slot& slot : slots_) {
        if (slot.planned != nullptr && slot.planned->identity == identity) {
            return slot.state;
        }
    }
    return ParticipantState::Destroyed;
}

std::size_t Composition::connections() const noexcept {
    std::size_t total = 0;
    for (const Slot& slot : run()) {
        total += slot.connections;
    }
    return total;
}

void Composition::memory(std::vector<MemoryReport>& into) const {
    into.clear();
    for (const Slot& slot : run()) {
        if (slot.memory != 0) {
            into.push_back(MemoryReport{.participant = slot.planned->identity, .bytes = slot.memory});
        }
    }
}

HealthReport Composition::health() const noexcept {
    HealthReport worst;
    for (const Slot& slot : run()) {
        const HealthReport kReport{
            .health = slot.health, .reason = slot.healthReason, .participant = slot.planned->identity};
        if (worse(kReport, worst)) {
            worst = kReport;
        }
    }
    return worst;
}

} // namespace rawframe::composition
