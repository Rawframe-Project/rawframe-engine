#pragma once

// The one place Maul Window's types live: the running context, and the
// conversions between its records and the engine's. Nothing outside this
// module's sources includes it.

#include "rawframe/result/result.h"
#include "rawframe/window/events.h"
#include "rawframe/window/windows.h"

#include <maul-window/context.h>
#include <maul-window/event.h>
#include <maul-window/input.h>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::window {

struct Platform {
    explicit Platform(Program& running) noexcept : program(&running) {
    }

    Program* program;
    mwinContext* context = nullptr;
    Windows windows{*this};
    /// What start said, for stop and for run's own result.
    result::Status started;
    /// Run returned while the page's frames run the program on (the web):
    /// stop frees this Platform.
    bool outlivesRun = false;
    /// The image cursor each window keeps, made by requestCursorImage.
    std::vector<std::pair<WindowId, mwinCursorId>> cursors;

    /// The context behind a Windows, for the test platform's calls.
    [[nodiscard]] static mwinContext* contextOf(Windows& windows) noexcept {
        return windows.platform_->context;
    }

    /// Runs `program` on the backend: Maul Window's loop, its three calls
    /// forwarded to the program.
    [[nodiscard]] static result::Status run(Program& program, const RunSettings& settings, mwinBackendKind backend);

    /// The application Maul Window runs for `platform`'s program: its three
    /// calls, and the context's limits and backend.
    [[nodiscard]] static mwinAppDef define(Platform& platform, const RunSettings& settings, mwinBackendKind backend);
};

/// The Error for a Maul Window failure; `what` names the call.
[[nodiscard]] std::unexpected<result::Error> failure(mwinResult status, std::string_view what);

[[nodiscard]] inline mwinWindowId toMaul(WindowId id) noexcept {
    return {.index1 = id.index, .generation = id.generation};
}
[[nodiscard]] inline WindowId fromMaul(mwinWindowId id) noexcept {
    return {.index = id.index1, .generation = id.generation};
}
[[nodiscard]] inline RequestId fromMaul(mwinRequestId id) noexcept {
    return {.index = id.index1, .generation = id.generation};
}
[[nodiscard]] inline GamepadId fromMaul(mwinGamepadId id) noexcept {
    return {.index = id.index1, .generation = id.generation};
}
[[nodiscard]] inline mwinGamepadId toMaul(GamepadId id) noexcept {
    return {.index1 = id.index, .generation = id.generation};
}
[[nodiscard]] inline MonitorId fromMaul(mwinMonitorId id) noexcept {
    return {.index = id.index1, .generation = id.generation};
}
[[nodiscard]] inline mwinMonitorId toMaul(MonitorId id) noexcept {
    return {.index1 = id.index, .generation = id.generation};
}

[[nodiscard]] mwinWindowMode toMaul(Mode mode) noexcept;
[[nodiscard]] mwinRequestKind toMaul(RequestKind kind) noexcept;
[[nodiscard]] mwinOutcome toMaul(Outcome outcome) noexcept;

/// The engine's record for one of Maul Window's, with its text and a
/// drop's paths copied out; nothing for a record past the window
/// vocabularies, which the stream skips.
[[nodiscard]] std::optional<Event> fromMaul(const mwinContext& context, const mwinEvent& record);

/// Maul Window's record for a report the test platform takes; Invalid for
/// a kind it takes elsewhere or never. Its text points into `event`.
[[nodiscard]] result::Result<mwinEvent> toMaul(const Event& event);

} // namespace rawframe::window
