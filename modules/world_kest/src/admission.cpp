#include "admission.h"

#include "rawframe/world_kest/errors.h"

#include <algorithm>
#include <utility>

namespace rawframe::world_kest {

namespace {

// rawframe.admission's answers.
constexpr std::int64_t kAdmitted = 0;

/// Some 50 ms of a second, as a spinning loop takes them here.
constexpr std::uint64_t kStepsASecond = 7'000'000;
/// What the shortest rule counts for, with what is done around it: 700 a second.
constexpr std::uint64_t kLeastSteps = 10'000;
/// So much may be asked at once, as where a server's players all come back: some
/// 10 ms, 140 of the shortest.
constexpr auto kAtOnce = execution::MonotonicDuration::fromMilliseconds(200);

std::optional<network::RejectReason> reasonFor(std::int64_t answer) noexcept {
    switch (answer) {
    case static_cast<std::int64_t>(network::RejectReason::TicketInvalid):
        return network::RejectReason::TicketInvalid;
    case static_cast<std::int64_t>(network::RejectReason::Capacity):
        return network::RejectReason::Capacity;
    case static_cast<std::int64_t>(network::RejectReason::Unavailable):
        return network::RejectReason::Unavailable;
    default:
        return std::nullopt;
    }
}

/// What a door does for a rule, whose call comes from outside a tick.
void refuseDoor(kest::DoorCall& call, void*) noexcept {
    call.fail("an admission rule asks the engine for nothing: it has the session and the ticket alone");
}

} // namespace

KestAdmission::KestAdmission(std::unique_ptr<kest::Machine> machine, kest::Entry entry) noexcept
    : machine_(std::move(machine)), entry_(entry), frame_(entry.frameSlots) {
}

result::Result<std::unique_ptr<KestAdmission>> KestAdmission::begin(std::shared_ptr<const kest::Program> program,
                                                                    std::string_view entry,
                                                                    const kest::DoorTable& doors,
                                                                    const kest::MachineLimits& limits) {
    kest::DoorTable closed;
    for (kest::Door door : doors.doors()) {
        door.function = &refuseDoor;
        door.context = nullptr;
        RAWFRAME_TRY(closed.add(door));
    }
    RAWFRAME_TRY_ASSIGN(std::unique_ptr<kest::Machine> machine,
                        kest::Machine::start(std::move(program), closed, kest::Trust::Trusted, limits));
    RAWFRAME_TRY_ASSIGN(const kest::Entry kEntry, machine->entry(entry));
    const kest::Argument kTakes[] = {{.slot = kest::Slot::U32, .lent = true}, {.slot = kest::Slot::U32, .lent = true}};
    if (!machine->checkArguments(kEntry, kTakes).has_value() ||
        !machine->checkAnswer(kEntry, kest::Slot::U32).has_value()) {
        return std::unexpected<result::Error>{
            result::fail(result::ErrorClass::InvalidArgument,
                         kWorldKestDomain,
                         code(WorldKestError::EntryMismatch),
                         "an admission rule takes a session and a ticket, each [u8], and answers a u32")
                .error()
                .withContext("function", entry)};
    }
    std::unique_ptr<KestAdmission> made{new KestAdmission(std::move(machine), kEntry)};
    made->fuelPerCall_ = limits.fuelPerCall;
    return made;
}

result::Status KestAdmission::check(std::shared_ptr<const kest::Program> program,
                                    std::string_view entry,
                                    const kest::DoorTable& doors,
                                    const kest::MachineLimits& limits) {
    return begin(std::move(program), entry, doors, limits).transform([](const std::unique_ptr<KestAdmission>&) {});
}

result::Result<std::unique_ptr<KestAdmission>> KestAdmission::create(std::shared_ptr<const kest::Program> program,
                                                                     std::string_view entry,
                                                                     const kest::DoorTable& doors,
                                                                     const kest::MachineLimits& limits) {
    RAWFRAME_TRY_ASSIGN(std::unique_ptr<KestAdmission> made, begin(std::move(program), entry, doors, limits));
    if (const auto kAsked = made->ask({}, {}); !kAsked.has_value()) {
        return result::fail(result::ErrorClass::InvalidArgument,
                            kWorldKestDomain,
                            code(WorldKestError::EntryMismatch),
                            kAsked.error().description());
    }
    return made;
}

result::Result<std::int64_t> KestAdmission::ask(std::span<const std::byte> session, std::span<const std::byte> ticket) {
    // A lend needs somewhere to point even when there is nothing to lend.
    session_.assign(1, 0);
    ticket_.assign(1, 0);
    session_.resize(std::max<std::size_t>(1, session.size()));
    ticket_.resize(std::max<std::size_t>(1, ticket.size()));
    std::ranges::transform(session, session_.begin(), [](std::byte value) {
        return std::to_integer<std::uint8_t>(value);
    });
    std::ranges::transform(ticket, ticket_.begin(), [](std::byte value) {
        return std::to_integer<std::uint8_t>(value);
    });
    RAWFRAME_TRY_ASSIGN(
        const kest::Value kLentSession,
        machine_->lend(session_.data(), static_cast<std::uint32_t>(session.size()), "u8", sizeof(std::uint8_t)));
    auto lentTicket =
        machine_->lend(ticket_.data(), static_cast<std::uint32_t>(ticket.size()), "u8", sizeof(std::uint8_t));
    if (!lentTicket.has_value()) {
        machine_->endLend(kLentSession);
        return std::unexpected{std::move(lentTicket).error()};
    }
    std::ranges::fill(frame_, kest::Value{});
    frame_[0] = kLentSession;
    frame_[1] = *lentTicket;
    auto outcome = machine_->call(entry_, frame_);
    machine_->endLend(*lentTicket);
    machine_->endLend(kLentSession);
    if (outcome.isError()) {
        return std::unexpected{std::move(outcome).takeError()};
    }
    if (outcome.isCancelled()) {
        return result::fail(result::ErrorClass::FailedPrecondition,
                            kWorldKestDomain,
                            code(WorldKestError::Cancelled),
                            "the admission rule was stopped");
    }
    return frame_[0].integer;
}

std::optional<network::Reject>
KestAdmission::admit(const network::Hello& hello, std::uint64_t from, execution::MonotonicInstant now) noexcept {
    std::erase_if(paidFrom_, [now](const auto& paid) {
        return paid.second <= now;
    });
    paid_ = std::max(paid_, now);
    // Where they come from is not always known.
    const auto kFrom = from == 0 ? paidFrom_.end() : paidFrom_.try_emplace(from, now).first;
    if (paid_ - now >= kAtOnce || (kFrom != paidFrom_.end() && kFrom->second - now >= kAtOnce)) {
        return network::Reject{.reason = network::RejectReason::Unavailable,
                               .message = "too many ask to join at once; ask again in a moment"};
    }
    const auto kAnswer = ask(hello.requestedSession, hello.ticket);
    const std::uint64_t kSteps = std::max(kLeastSteps, fuelPerCall_ - std::min(fuelPerCall_, machine_->fuelLeft()));
    const auto kNanoseconds =
        static_cast<std::int64_t>(static_cast<double>(kSteps) * 1e9 / static_cast<double>(kStepsASecond));
    paid_ = paid_ + execution::MonotonicDuration{kNanoseconds};
    if (kFrom != paidFrom_.end()) {
        kFrom->second = kFrom->second + execution::MonotonicDuration{4 * kNanoseconds};
    }
    if (kAnswer.has_value() && *kAnswer == kAdmitted) {
        return std::nullopt;
    }
    if (kAnswer.has_value()) {
        if (const auto kReason = reasonFor(*kAnswer)) {
            return network::Reject{.reason = *kReason, .message = {}};
        }
    }
    ++failures_;
    report_ = kAnswer.has_value() ? std::string_view{"the rule answered what rawframe.admission does not name"}
                                  : kAnswer.error().description();
    return network::Reject{.reason = network::RejectReason::Unavailable, .message = {}};
}

} // namespace rawframe::world_kest
