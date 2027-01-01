#pragma once

#include "rawframe/execution/outcome.h"
#include "rawframe/kest/doors.h"
#include "rawframe/kest/program.h"
#include "rawframe/result/result.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::kest {

/// Who wrote the code a machine runs. Untrusted code is offered
/// only doors marked safe for it and runs under Kest's untrusted profile:
/// only what the verifier proved, with its heap and fuel ceilings.
enum class Trust : std::uint8_t {
    Trusted,
    Untrusted
};

/// Every machine has finite limits: heap and fuel are required.
/// Stack slots and call depth default to the least the program provably needs
/// for one call in, or refuse the start when Kest cannot prove one.
struct MachineLimits {
    std::uint32_t stackSlots = 0;
    std::uint32_t callDepth = 0;
    std::size_t heapBytes = 0;
    /// Steps one call may take, refilled before every call.
    std::uint64_t fuelPerCall = 0;
};

/// Whether a call starts with a full budget or spends what the last one left.
/// A system called once per archetype spends one budget across its calls.
enum class Fuel : std::uint8_t {
    Refill,
    Continue
};

/// A function of the program, found once by name.
struct Entry {
    std::int32_t index = -1;
    /// How many slots its frame needs: the wider of arguments and answer.
    std::uint32_t frameSlots = 0;
};

/// One argument the engine calls an entry with: a number or truth of a
/// door's slot, or an array the engine lends, whose element Kest checks at
/// each call.
struct Argument {
    Slot slot = Slot::I32;
    bool lent = false;
};

/// A line of a program's source: its file, matched against the path
/// the build read it by, either being the other's end after a `/`, and its
/// line, counted from one.
struct SourceLine {
    std::string file;
    std::uint32_t line = 0;
    friend bool operator==(const SourceLine&, const SourceLine&) = default;
};

/// How a stopped machine steps: to the next line wherever it is
/// (`Into`), the next in this body or one it returns to (`Over`), or the
/// line it returns to (`Out`).
enum class Step : std::uint8_t {
    Over,
    Into,
    Out
};

/// Where `breakAt` broke: how many of the functions named are the
/// program's, and for each line asked, in order, whether a body has an
/// instruction from it.
struct Breaks {
    std::size_t functions = 0;
    std::vector<bool> lines;
};

/// One frame of a stopped machine: the function it is in, as it was
/// written; where it stands, its file as the build read it and the
/// line, none where Kest cannot say; and every local its body named, each
/// as text: `(not written yet)` where the body has not written it on
/// every path to here, text quoted where it is proved one piece of text,
/// numbers and truths by value, and nothing read as an address.
struct StoppedFrame {
    std::string function;
    std::optional<SourceLine> at;
    std::vector<std::pair<std::string, std::string>> locals;
};

/// One running program with its own stack and heap. Thread-affine: one thread
/// calls it at a time, and only `cancel` may come from another.
class Machine {
public:
    struct State;

    [[nodiscard]] static result::Result<std::unique_ptr<Machine>>
    start(std::shared_ptr<const Program> program, const DoorTable& doors, Trust trust, const MachineLimits& limits);

    explicit Machine(std::unique_ptr<State> state) noexcept;
    Machine(const Machine&) = delete;
    Machine& operator=(const Machine&) = delete;
    ~Machine();

    [[nodiscard]] result::Result<Entry> entry(std::string_view name);
    /// Refuses (`EntryShapeMismatch`) an entry that does not take exactly
    /// `takes`. The frame's width alone does not say this: a lent array's
    /// handle in a number's slot is a number, and whether it fits the slot
    /// depends on the target's pointers.
    [[nodiscard]] result::Status checkArguments(Entry entry, std::span<const Argument> takes);
    /// Refuses (`EntryShapeMismatch`) an entry that does not answer `gives`,
    /// or answers something when `gives` is absent.
    [[nodiscard]] result::Status checkAnswer(Entry entry, std::optional<Slot> gives);

    /// Calls a function with `frame` holding its arguments and, afterwards,
    /// its answer. A cancellation already asked for answers `cancelled`
    /// without running. A refusal carries the machine's report as its
    /// description.
    /// Refuses (`AlreadyRunning`) a call from within one, as from a door of this
    /// machine: what it made would go with a `scratch` block of the outer call,
    /// wherever it was put.
    /// A refill gives at most `most` steps, for calls that share a budget the
    /// machine's own limit does not know of; at least one.
    [[nodiscard]] execution::TaskOutcome<void> call(Entry entry,
                                                    std::span<Value> frame,
                                                    Fuel fuel = Fuel::Refill,
                                                    std::uint64_t most = std::numeric_limits<std::uint64_t>::max());

    /// Lends the program `length` elements of engine memory as an array of
    /// the program's type `element`, without copying. `elementSize` is what
    /// the engine believes one is and is checked against the program. The
    /// memory must outlive the lend; the program may write through it. Kest
    /// checks at each call that a lent array is of the type the parameter
    /// names.
    [[nodiscard]] result::Result<Value>
    lend(void* data, std::uint32_t length, std::string_view element, std::size_t elementSize);
    /// Ends a lend. Any use of the handle afterwards refuses in the program
    /// rather than reading memory the engine has moved on from.
    void endLend(Value lent) noexcept;

    /// Asks the machine to stop at its next instruction; the call running, or
    /// the next one, answers `cancelled`. Safe from any thread.
    void cancel(execution::CancelReason reason) noexcept;

    /// Debugging. Breaks at the start of
    /// each function named as written, with its module (`game.tick`) or
    /// without it, and at the first instruction from each line given in
    /// every body that has one, and at no other: the program's
    /// breakpoints before are taken out. Between calls, or while stopped
    /// (from the handler). Answers nothing broken while another machine
    /// stands on the program, which would run into them on whatever thread
    /// it runs.
    ///
    /// A breakpoint is written into the program. One the machine stops at
    /// is stepped past: taken out, a breakpoint of the machine's own
    /// written at the instruction after it, and the first written again
    /// once the machine stops there, unseen; where the instruction jumps
    /// instead, at its next stop, or as the call ends. The breakpoints go
    /// with the machine that wrote them.
    [[nodiscard]] Breaks breakAt(std::span<const std::string> functions, std::span<const SourceLine> lines = {});
    /// What runs, on the calling thread, each time a call stops at a
    /// breakpoint; the call carries on once it returns. While it runs the
    /// machine is stopped in the middle of the call: `stack` reads it, and
    /// nothing else may be asked of it.
    void whenStopped(std::function<void()> handler);
    /// From the handler: once it returns, the call carries on only
    /// to the next line as `how` says, and stops there, the handler told
    /// again. A breakpoint asked for met on the way stops it there instead;
    /// a call that ends on the way ends the step. Nothing while not stopped.
    void step(Step how);
    /// The frames of a stopped machine, the innermost first; none for one
    /// not stopped.
    [[nodiscard]] std::vector<StoppedFrame> stack() const;
    /// How many times a call stopped.
    [[nodiscard]] std::uint64_t stops() const noexcept;

    [[nodiscard]] std::uint64_t fuelLeft() const noexcept;
    /// The steps of every call so far; a call refused before it began took
    /// none.
    [[nodiscard]] std::uint64_t fuelSpent() const noexcept;
    [[nodiscard]] std::size_t heapUsed() const noexcept;

private:
    std::unique_ptr<State> state_;
};

} // namespace rawframe::kest
