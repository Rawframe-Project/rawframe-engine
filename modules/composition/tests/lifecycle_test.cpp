// Running a plan: construction and start order, exact reverse rollback at
// every participant position, repeated lifecycle, typed capabilities, and
// shutdown budgets.

#include "fixtures.h"
#include "rawframe/diagnostics/router.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <string>
#include <vector>

using namespace rawframe::composition;
using namespace rawframe::composition::testing;
using rawframe::execution::CancellationScope;
using rawframe::execution::ManualClock;

namespace {

const std::array<RegistrarEntry, 1> kModuleA = {RegistrarEntry{"module_a", &registerModuleA, kAllScopes}};

/// Three independent participants: plan order is identity order.
Plan threeParticipants() {
    resetFixture().moduleA = {declare("a"), declare("b"), declare("c")};
    std::vector<Problem> problems;
    auto plan = compose(request(kModuleA), problems);
    RAWFRAME_EXPECT(plan.has_value());
    return plan.has_value() ? std::move(*plan) : Plan{};
}

std::vector<std::string> expectedUnwind(std::size_t constructed, std::size_t started) {
    const std::array<std::string, 3> kNames = {"a", "b", "c"};
    std::vector<std::string> events;
    for (std::size_t index = started; index-- > 0;) {
        events.push_back("quiesce " + kNames[index]);
    }
    for (std::size_t index = started; index-- > 0;) {
        events.push_back("stop " + kNames[index]);
    }
    for (std::size_t index = constructed; index-- > 0;) {
        events.push_back("destroy " + kNames[index]);
    }
    return events;
}

} // namespace

RAWFRAME_TEST(StartRunsInPlanOrderAndStopInReverse) {
    const Plan kPlan = threeParticipants();
    ManualClock clock;
    CancellationScope root{clock};
    {
        Composition composition{kPlan, HostServices{.clock = &clock, .scope = &root}};
        RAWFRAME_EXPECT(composition.start().has_value());
        RAWFRAME_EXPECT(composition.running());
        RAWFRAME_EXPECT(composition.state("b") == ParticipantState::Running);
    }
    std::vector<std::string> expected = {"construct a", "construct b", "construct c", "start a", "start b", "start c"};
    for (const auto& event : expectedUnwind(3, 3)) {
        expected.push_back(event);
    }
    RAWFRAME_EXPECT(fixture().journal == expected);
    RAWFRAME_EXPECT(fixture().quiesceSawCancellation);
    RAWFRAME_EXPECT(!root.cancelled());
}

RAWFRAME_TEST(WhatStartsAheadRunsBeforeTheRestIsConstructed) {
    const auto kPlan = [](std::vector<std::string_view> ahead, std::vector<Problem>& problems) {
        static constexpr std::string_view kFirst[] = {"a"};
        resetFixture().moduleA = {declare("a"), declare("b"), declare("c")};
        fixture().moduleA[2].requiredParticipants = kFirst;
        for (ParticipantDeclaration& each : fixture().moduleA) {
            each.ahead = std::ranges::contains(ahead, each.identity);
        }
        return compose(request(kModuleA), problems);
    };
    std::vector<Problem> problems;
    // One ahead of what it depends on is refused.
    RAWFRAME_EXPECT(!kPlan({"c"}, problems).has_value());
    RAWFRAME_EXPECT(kinds(problems) == std::vector{ProblemKind::AheadOfItsProvider});
    problems.clear();
    // The rest constructed beside their start, whatever of it fails, or none of
    // it once a stop was asked for.
    for (const std::string_view kFails : {"", "b", "c", "stop"}) {
        const auto kMade = kPlan({"a", "c"}, problems);
        RAWFRAME_EXPECT(kMade.has_value());
        if (!kMade.has_value()) {
            return;
        }
        RAWFRAME_EXPECT(kMade->ahead() == 2 && identities(*kMade) == (std::vector<std::string>{"a", "c", "b"}));
        const bool kRest = kFails.empty() || kFails == "c";
        const bool kAhead = kFails != "c";
        fixture().failConstruct = kFails == "b" ? "b" : "";
        fixture().failStart = kAhead ? "" : "c";
        ManualClock clock;
        CancellationScope root{clock};
        Composition composition{*kMade, HostServices{.clock = &clock, .scope = &root}};
        RAWFRAME_EXPECT(composition.constructAhead().has_value());
        if (kFails == "stop") {
            root.cancel(rawframe::execution::CancelReason::OwnerStopping);
        }
        RAWFRAME_EXPECT(composition.constructRest().has_value() == kRest);
        RAWFRAME_EXPECT(composition.startAhead().has_value() == kAhead && !composition.running());
        std::vector<std::string> expected = {"construct a", "construct c"};
        expected.insert(expected.end(), kRest ? 1 : 0, "construct b");
        expected.insert(expected.end(), {"start a", "start c"});
        if (kRest && kAhead) {
            RAWFRAME_EXPECT(composition.startRest().has_value() && composition.running());
            expected.insert(expected.end(), {"start b", "quiesce b"});
        }
        composition.stop();
        expected.insert(expected.end(), {"quiesce c", "quiesce a"});
        for (const std::string_view kDone : {"stop ", "destroy "}) {
            for (const std::string_view kEach : {"b", "c", "a"}) {
                if (kEach != "b" || (kRest && (kAhead || kDone == "destroy "))) {
                    expected.push_back(std::string{kDone} + std::string{kEach});
                }
            }
        }
        RAWFRAME_EXPECT(fixture().journal == expected);
    }
}

RAWFRAME_TEST(AFailedConstructionUnwindsExactlyWhatWasBuilt) {
    const std::array<std::string, 3> kNames = {"a", "b", "c"};
    for (std::size_t failAt = 0; failAt < kNames.size(); ++failAt) {
        const Plan kPlan = threeParticipants();
        fixture().failConstruct = kNames[failAt];
        ManualClock clock;
        CancellationScope root{clock};
        Composition composition{kPlan, HostServices{.clock = &clock, .scope = &root}};
        const auto kStarted = composition.start();
        RAWFRAME_EXPECT(!kStarted.has_value() && kStarted.error().code() == kInjected);
        RAWFRAME_EXPECT(!composition.running());

        std::vector<std::string> expected;
        for (std::size_t index = 0; index < failAt; ++index) {
            expected.push_back("construct " + kNames[index]);
        }
        for (const auto& event : expectedUnwind(failAt, 0)) {
            expected.push_back(event);
        }
        RAWFRAME_EXPECT(fixture().journal == expected);
    }
}

RAWFRAME_TEST(AFailedStartUnwindsInReverseIncludingTheFailure) {
    const std::array<std::string, 3> kNames = {"a", "b", "c"};
    for (std::size_t failAt = 0; failAt < kNames.size(); ++failAt) {
        const Plan kPlan = threeParticipants();
        fixture().failStart = kNames[failAt];
        ManualClock clock;
        CancellationScope root{clock};
        Composition composition{kPlan, HostServices{.clock = &clock, .scope = &root}};
        const auto kStarted = composition.start();
        RAWFRAME_EXPECT(!kStarted.has_value() && kStarted.error().code() == kInjected);

        std::vector<std::string> expected = {"construct a", "construct b", "construct c"};
        for (std::size_t index = 0; index <= failAt; ++index) {
            expected.push_back("start " + kNames[index]);
        }
        // The participant whose start failed may own work, so it quiesces too.
        for (const auto& event : expectedUnwind(3, failAt + 1)) {
            expected.push_back(event);
        }
        RAWFRAME_EXPECT(fixture().journal == expected);
        // Unwinding twice is harmless.
        composition.stop();
        RAWFRAME_EXPECT(fixture().journal == expected);
    }
}

namespace {

struct Counter {
    int value = 0;
};

constexpr Capability<Counter> kCounter{"counter"};
constexpr Capability<int> kWrongType{"counter"};

class CounterProvider final : public Participant {
public:
    CapabilityObject provide(std::string_view capability) noexcept override {
        return capability == kCounter.name ? provideAs(counter_) : CapabilityObject{};
    }

private:
    Counter counter_;
};

rawframe::result::Result<ParticipantOwner> makeProvider(ParticipantContext&) noexcept {
    return ParticipantOwner{new CounterProvider};
}

rawframe::result::Result<ParticipantOwner> makeConsumer(ParticipantContext& context) noexcept {
    RAWFRAME_TRY_ASSIGN(Counter* const counter, context.capability(kCounter));
    ++counter->value;
    fixture().journal.push_back("counted " + std::to_string(counter->value));
    // Admitted with its declared quota; it may submit work from start on.
    RAWFRAME_EXPECT(context.cpuExecutor() != nullptr);
    RAWFRAME_EXPECT(context.blockingIoExecutor() == nullptr);
    return ParticipantOwner{new Participant};
}

rawframe::result::Result<ParticipantOwner> makeConfused(ParticipantContext& context) noexcept {
    RAWFRAME_TRY_ASSIGN(int* const wrong, context.capability(kWrongType));
    static_cast<void>(wrong);
    return ParticipantOwner{new Participant};
}

constexpr std::string_view kCounterName[] = {"counter"};

Plan counterPlan(FactoryFunction consumerFactory) {
    Fixture& setup = resetFixture();
    auto provider = declare("provider");
    provider.factory = &makeProvider;
    provider.providedCapabilities = kCounterName;
    auto consumer = declare("consumer");
    consumer.factory = consumerFactory;
    consumer.requiredCapabilities = kCounterName;
    consumer.executor = {.cpu = true, .quota = {.maximumPendingTasks = 4}};
    setup.moduleA = {provider, consumer};
    std::vector<Problem> problems;
    auto plan = compose(request(kModuleA), problems);
    RAWFRAME_EXPECT(plan.has_value());
    return plan.has_value() ? std::move(*plan) : Plan{};
}

} // namespace

RAWFRAME_TEST(CapabilitiesArriveTypedAndRepeatedLifecyclesLeakNothing) {
    const Plan kPlan = counterPlan(&makeConsumer);
    ManualClock clock;
    CancellationScope root{clock};
    rawframe::execution::Executor cpu{
        rawframe::execution::ExecutorSettings{.kind = rawframe::execution::ExecutorKind::Cpu, .workers = 1}};
    Composition composition{kPlan, HostServices{.clock = &clock, .scope = &root, .cpu = &cpu}};
    // Each start is a new generation of participants; the executor owner is
    // retired at each stop, so it can be admitted again.
    for (int round = 0; round < 3; ++round) {
        RAWFRAME_EXPECT(composition.start().has_value());
        composition.stop();
    }
    RAWFRAME_EXPECT((fixture().journal == std::vector<std::string>{"counted 1", "counted 1", "counted 1"}));
    RAWFRAME_EXPECT(cpu.admitOwner(Composition::ownerFor("consumer"), {.maximumPendingTasks = 1}).has_value());
}

RAWFRAME_TEST(AWrongCapabilityTypeFailsTyped) {
    const Plan kPlan = counterPlan(&makeConfused);
    ManualClock clock;
    CancellationScope root{clock};
    rawframe::execution::Executor cpu{
        rawframe::execution::ExecutorSettings{.kind = rawframe::execution::ExecutorKind::Cpu, .workers = 1}};
    Composition composition{kPlan, HostServices{.clock = &clock, .scope = &root, .cpu = &cpu}};
    const auto kStarted = composition.start();
    RAWFRAME_EXPECT(!kStarted.has_value() && kStarted.error().code() == code(CompositionError::CapabilityTypeMismatch));
}

RAWFRAME_TEST(ALentCapabilityReachesItsConsumersFromTheHost) {
    // The consumer requires the counter and nobody provides it: the host
    // lends it. Planned without the lend, it is missing; with a provider
    // too, it is ambiguous.
    Fixture& setup = resetFixture();
    auto consumer = declare("consumer");
    consumer.factory = &makeConsumer;
    consumer.requiredCapabilities = kCounterName;
    consumer.executor = {.cpu = true, .quota = {.maximumPendingTasks = 4}};
    setup.moduleA = {consumer};
    std::vector<Problem> problems;
    RAWFRAME_EXPECT(!compose(request(kModuleA), problems).has_value() && problems.size() == 1 &&
                    problems[0].kind == ProblemKind::MissingProvider);
    problems.clear();
    CompositionRequest lending = request(kModuleA);
    lending.lent = kCounterName;
    auto plan = compose(lending, problems);
    RAWFRAME_EXPECT(plan.has_value() && problems.empty());
    if (plan.has_value()) {
        ManualClock clock;
        CancellationScope root{clock};
        rawframe::execution::Executor cpu{
            rawframe::execution::ExecutorSettings{.kind = rawframe::execution::ExecutorKind::Cpu, .workers = 1}};
        Counter counter{.value = 41};
        const std::array<LentCapability, 1> kLent = {LentCapability{"counter", provideAs(counter)}};
        Composition composition{*plan, HostServices{.clock = &clock, .scope = &root, .cpu = &cpu, .lent = kLent}};
        RAWFRAME_EXPECT(composition.start().has_value());
        composition.stop();
        RAWFRAME_EXPECT(counter.value == 42);
        // A host that composed with the name but lends nothing fails typed.
        Composition forgetful{*plan, HostServices{.clock = &clock, .scope = &root, .cpu = &cpu}};
        const auto kStarted = forgetful.start();
        RAWFRAME_EXPECT(!kStarted.has_value() &&
                        kStarted.error().code() == code(CompositionError::CapabilityNotProvided));
    }
    auto provider = declare("provider");
    provider.factory = &makeProvider;
    provider.providedCapabilities = kCounterName;
    fixture().moduleA = {provider, consumer};
    problems.clear();
    RAWFRAME_EXPECT(!compose(lending, problems).has_value() && problems.size() == 1 &&
                    problems[0].kind == ProblemKind::AmbiguousProvider);
}

namespace {

struct Captured final : rawframe::diagnostics::Sink {
    std::vector<std::string> codes;
    void accept(const rawframe::diagnostics::Record& record) noexcept override {
        codes.emplace_back(record.identity.code);
    }
};

} // namespace

RAWFRAME_TEST(AnOverrunStopIsReportedNotFatal) {
    const Plan kPlan = threeParticipants();
    ManualClock clock;
    fixture().clock = &clock;
    fixture().stopTakes = rawframe::execution::MonotonicDuration::fromMilliseconds(50);
    CancellationScope root{clock};
    Captured sink;
    rawframe::diagnostics::Sink* const kSinks[] = {&sink};
    rawframe::diagnostics::Router router{rawframe::diagnostics::RouterSettings{}, kSinks};
    {
        Composition composition{kPlan, HostServices{.clock = &clock, .scope = &root, .emitter = router.emitter()}};
        RAWFRAME_EXPECT(composition.start().has_value());
    }
    RAWFRAME_EXPECT((sink.codes == std::vector<std::string>(3, "participant_stop_overran")));
}

namespace {

class Phased final : public Participant {
public:
    explicit Phased(std::string identity) : identity_(std::move(identity)) {
    }
    void runHostPhase(HostPhase phase, const HostFrame& frame) noexcept override {
        fixture().journal.push_back(identity_ + " " + std::to_string(static_cast<int>(phase)) + " " +
                                    std::to_string(frame.iteration));
    }

private:
    std::string identity_;
};

rawframe::result::Result<ParticipantOwner> makePhased(ParticipantContext& context) noexcept {
    return ParticipantOwner{new Phased{std::string{context.identity()}}};
}

} // namespace

RAWFRAME_TEST(HostPhasesReachOnlyTheParticipantsThatDeclaredThem) {
    Fixture& setup = resetFixture();
    auto worlds = declare("worlds");
    worlds.factory = &makePhased;
    worlds.hostPhases = hostPhaseBit(HostPhase::RunWorlds) | hostPhaseBit(HostPhase::Maintenance);
    auto quiet = declare("quiet");
    quiet.factory = &makePhased;
    auto sink = declare("sink");
    sink.factory = &makePhased;
    sink.hostPhases = hostPhaseBit(HostPhase::Maintenance);
    setup.moduleA = {worlds, quiet, sink};
    std::vector<Problem> problems;
    auto plan = compose(request(kModuleA), problems);
    RAWFRAME_EXPECT(plan.has_value());
    if (!plan.has_value()) {
        return;
    }
    ManualClock clock;
    CancellationScope root{clock};
    Composition composition{*plan, HostServices{.clock = &clock, .scope = &root}};
    composition.runHostPhase(HostPhase::RunWorlds, HostFrame{});
    RAWFRAME_EXPECT(composition.start().has_value());
    for (std::uint64_t iteration = 0; iteration < 2; ++iteration) {
        for (std::size_t phase = 0; phase < kHostPhaseCount; ++phase) {
            composition.runHostPhase(static_cast<HostPhase>(phase), HostFrame{.iteration = iteration});
        }
    }
    // Plan order is sink, worlds (identity), both after nothing.
    const std::vector<std::string> kExpected = {
        "worlds 3 0", "sink 7 0", "worlds 7 0", "worlds 3 1", "sink 7 1", "worlds 7 1"};
    RAWFRAME_EXPECT(fixture().journal == kExpected);

    auto renderer = declare("renderer");
    renderer.hostPhases = hostPhaseBit(HostPhase::Present);
    setup.moduleA = {renderer};
    auto server = request(kModuleA);
    server.role = TargetRole::DedicatedServer;
    problems.clear();
    RAWFRAME_EXPECT(!compose(server, problems).has_value());
    RAWFRAME_EXPECT((kinds(problems) == std::vector<ProblemKind>{ProblemKind::PresentationInDedicatedServer}));
}
