#pragma once

// A game's own admission rule: a function of the game's program,
// named by an `admission` line, asked about each client the engine would
// admit. rawframe.admission, the engine's Kest module, says its shape and
// what it answers.

#include "rawframe/execution/time.h"
#include "rawframe/kest/doors.h"
#include "rawframe/kest/machine.h"
#include "rawframe/kest/program.h"
#include "rawframe/network/admission.h"
#include "rawframe/result/result.h"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::world_kest {

class KestAdmission {
public:
    /// Starts a machine of its own over `program` and finds `entry`. The
    /// program's systems ask for `doors`, so its machine has them all, but the
    /// rule runs outside a tick and may call none: a call fails it. The
    /// rule is called once with an empty session and ticket, so a function
    /// of the wrong shape is refused here, with Kest's report, rather than
    /// refusing every client later.
    [[nodiscard]] static result::Result<std::unique_ptr<KestAdmission>>
    create(std::shared_ptr<const kest::Program> program,
           std::string_view entry,
           const kest::DoorTable& doors,
           const kest::MachineLimits& limits);

    /// Whether `program` has a rule of that name and shape, without calling
    /// it: what a cook asks. What a rule does with an empty ticket only its
    /// start shows.
    [[nodiscard]] static result::Status check(std::shared_ptr<const kest::Program> program,
                                              std::string_view entry,
                                              const kest::DoorTable& doors,
                                              const kest::MachineLimits& limits);

    /// On the Host thread: a rejection, or none to admit. A rule that fails
    /// or answers what rawframe.admission does not name refuses the client
    /// as unavailable, and is counted. Whoever knocks has it asked, so the
    /// steps all of its calls take are held to a twentieth of the thread's
    /// time, and those for one `from` (network::Event) to a quarter of that:
    /// past it a client is refused as unavailable and it is not asked.
    [[nodiscard]] std::optional<network::Reject>
    admit(const network::Hello& hello, std::uint64_t from, execution::MonotonicInstant now) noexcept;

    /// Rule calls that failed or answered out of turn, and why the last did.
    [[nodiscard]] std::uint64_t failures() const noexcept {
        return failures_;
    }
    [[nodiscard]] const std::string& lastReport() const noexcept {
        return report_;
    }

private:
    KestAdmission(std::unique_ptr<kest::Machine> machine, kest::Entry entry) noexcept;

    /// One whose rule has the shape of one and was not called yet.
    static result::Result<std::unique_ptr<KestAdmission>> begin(std::shared_ptr<const kest::Program> program,
                                                                std::string_view entry,
                                                                const kest::DoorTable& doors,
                                                                const kest::MachineLimits& limits);

    /// The rule's answer for these bytes.
    result::Result<std::int64_t> ask(std::span<const std::byte> session, std::span<const std::byte> ticket);

    std::unique_ptr<kest::Machine> machine_;
    kest::Entry entry_;
    std::vector<kest::Value> frame_;
    /// Copies the program may write through; a lend is never of the hello.
    std::vector<std::uint8_t> session_;
    std::vector<std::uint8_t> ticket_;
    std::uint64_t fuelPerCall_ = 0;
    /// When the steps taken so far are paid for, at so many a second.
    execution::MonotonicInstant paid_;
    /// The same for each network that asked lately, at a quarter as many.
    std::map<std::uint64_t, execution::MonotonicInstant> paidFrom_;
    std::uint64_t failures_ = 0;
    std::string report_;
};

} // namespace rawframe::world_kest
