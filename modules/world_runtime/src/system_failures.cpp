#include "rawframe/world_runtime/system_failures.h"

#include <algorithm>
#include <utility>

namespace rawframe::world_runtime {

void SystemFailures::report(const world::TickReport& report,
                            std::uint64_t tick,
                            world::TickRate rate,
                            diagnostics::Emitter& emitter,
                            std::span<const std::string_view> unproven) {
    if (tick < last_) {
        failing_.clear();
    }
    last_ = tick;
    const std::uint64_t kSecond =
        std::max<std::uint64_t>(rate.ticksIn(execution::MonotonicDuration::fromSeconds(1)), 1);
    for (const world::TickReport::Failure& failure : report.failures) {
        std::string error{failure.error.description()};
        const auto [at, kFirst] = failing_.try_emplace(failure.system);
        Failing& failing = at->second;
        failing.failedAt = tick;
        ++failing.untold;
        ++failing.total;
        if (!kFirst && tick - failing.saidAt < (error == failing.error ? 60 * kSecond : kSecond)) {
            continue;
        }
        // Why, as the system's owner recorded it: `key: value` pairs.
        std::string context;
        for (const result::ContextField& each : failure.error.context()) {
            context += context.empty() ? "" : "; ";
            context += each.key;
            context += ": ";
            context += each.value;
        }
        emitter.log(diagnostics::Severity::Warning,
                    failed_,
                    message_,
                    {diagnostics::field("system", std::string_view{failure.system}),
                     diagnostics::field("tick", tick),
                     diagnostics::field("failures", std::exchange(failing.untold, 0)),
                     diagnostics::field("error", std::string_view{error}),
                     diagnostics::field("errorClass", result::describe(failure.error.errorClass())),
                     diagnostics::field("context", std::string_view{context})});
        failing.error = std::move(error);
        failing.saidAt = tick;
    }
    std::erase_if(failing_, [&](const auto& each) {
        const auto& [kSystem, kFailing] = each;
        if (std::ranges::contains(report.retired, kSystem)) {
            return true;
        }
        if (tick - kFailing.failedAt < kSecond || std::ranges::contains(unproven, kSystem)) {
            return false;
        }
        emitter.log(diagnostics::Severity::Info,
                    runsAgain_,
                    "a system that failed runs again",
                    {diagnostics::field("system", std::string_view{kSystem}),
                     diagnostics::field("tick", tick),
                     diagnostics::field("failures", kFailing.total)});
        return true;
    });
}

} // namespace rawframe::world_runtime
