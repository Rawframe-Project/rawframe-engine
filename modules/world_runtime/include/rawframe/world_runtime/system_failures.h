#pragma once

#include "rawframe/diagnostics/emitter.h"
#include "rawframe/world/schedule.h"
#include "rawframe/world/time.h"

#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>

namespace rawframe::world_runtime {

/// Says which of a World's systems fail, and when they run again, without a
/// record a tick: a system that failed is run again in the next tick, so one
/// that a client's input or its own state keeps failing would fill a disk.
///
/// The first failure is said at once, with all it has. While the system goes
/// on failing it is said once a minute, or once a second where the error is
/// another; each record counts the failures since the one before. A system
/// that has not failed for a second is said to run again, and one that does
/// not run any more is forgotten without a word.
class SystemFailures {
public:
    /// `failed` and `runsAgain` name the records; `message` says what a
    /// failure means where these systems run.
    SystemFailures(diagnostics::EventIdentity failed,
                   diagnostics::EventIdentity runsAgain,
                   std::string_view message) noexcept
        : failed_(failed), runsAgain_(runsAgain), message_(message) {
    }

    /// Takes one tick's report, `tick` being what its records call it. Ticks
    /// are given in order; one before the last starts afresh. Those in
    /// `unproven` have not run well since they failed, as what is run only
    /// when it is asked may not: none of them is said to run again.
    void report(const world::TickReport& report,
                std::uint64_t tick,
                world::TickRate rate,
                diagnostics::Emitter& emitter,
                std::span<const std::string_view> unproven = {});

private:
    struct Failing {
        std::string error;
        std::uint64_t saidAt = 0;
        std::uint64_t failedAt = 0;
        /// Since the last record, and in all.
        std::uint64_t untold = 0;
        std::uint64_t total = 0;
    };

    diagnostics::EventIdentity failed_;
    diagnostics::EventIdentity runsAgain_;
    std::string_view message_;
    std::map<std::string, Failing, std::less<>> failing_;
    std::uint64_t last_ = 0;
};

} // namespace rawframe::world_runtime
