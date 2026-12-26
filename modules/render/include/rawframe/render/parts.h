#pragma once

// What a picture can be without (its bloom, its mirrors, a kind of shadow). A
// recorder says by name whose failure an error is, and asks each frame which
// parts it is to be made without; what is not named so ends the game when it
// fails, as a picture without its models would show nothing of it.

#include "rawframe/execution/time.h"
#include "rawframe/result/result.h"

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>

namespace rawframe::render {

/// `said`, and where that is an error, that it is the failure of `part`.
[[nodiscard]] result::Status ofPart(std::string_view part, result::Status said);
[[nodiscard]] result::Error ofPart(std::string_view part, result::Error error);

/// The parts pictures are made without, since they failed. One is tried again
/// after a minute, as what kept it may have passed, and after its third failure
/// no more.
class PartsLeftOut {
public:
    /// Whether the next picture is made without `part`.
    [[nodiscard]] bool has(std::string_view part) const noexcept;
    /// Takes `error` as the end of a frame at `now`: the name of the part it is
    /// the failure of, left out from now on; none where the error names none, or
    /// one that was left out already, which leaving it out does not mend.
    [[nodiscard]] std::string_view failed(const result::Error& error, execution::MonotonicInstant now);
    /// Before a frame is planned at `now`: those whose minute is over are tried.
    void tryAgain(execution::MonotonicInstant now) noexcept;
    /// How often each has failed.
    struct Part {
        std::uint32_t failures = 0;
        bool out = false;
        execution::MonotonicInstant again;
    };
    [[nodiscard]] const std::map<std::string, Part, std::less<>>& all() const noexcept {
        return parts_;
    }

private:
    std::map<std::string, Part, std::less<>> parts_;
};

} // namespace rawframe::render
