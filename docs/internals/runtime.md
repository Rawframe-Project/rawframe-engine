# Runtime

The foundation every program stands on: how failures are reported, how work runs, how a program is composed and how it starts and stops. The modules are `base`, `result`, `diagnostics`, `execution`, `composition` and `host`, in that order of dependency.

## Contents

- [Failures](#failures)
- [Assertions and the fatal path](#assertions-and-the-fatal-path)
- [Diagnostics](#diagnostics)
- [Work and time](#work-and-time)
- [Composition](#composition)
- [The Host](#the-host)

## Failures

The engine is built without exceptions and without RTTI. A function that can fail returns `result::Result<T>`, an alias of `std::expected<T, Error>`, or `result::Status` when it has no value. Every such function is `[[nodiscard]]`, and engine code never calls `.value()` on one: it throws on failure, so `tools/check_repo.py` refuses it. For the same reason it refuses a call of `std::filesystem` in a module that takes no error code. Code tests `has_value()` and dereferences, or propagates with `RAWFRAME_TRY` and `RAWFRAME_TRY_ASSIGN`, and builds a failure with `return fail(...)`.

An `Error` carries:

- a **class** from a closed vocabulary (`invalid_argument`, `failed_precondition`, `out_of_range`, `not_found`, `already_exists`, `conflict`, `unauthenticated`, `permission_denied`, `unsupported`, `resource_exhausted`, `unavailable`, `data_loss`, `internal`), which says how a caller should react;
- a **domain**, a stable 128-bit value its owning module declares once, and a **code** within it, which together say exactly what failed;
- bounded context fields and a cause chain.

Every bound truncates and says so rather than failing. Cancellation is not an error: it is a task's outcome. Nothing durable is keyed by an error's text, and an error never holds a secret, a full local path or personal data.

## Assertions and the fatal path

`rawframe/base/assert.h` has three macros. `RAWFRAME_ASSERT` states an internal invariant and is compiled in the debug and development configurations only, so its condition must have no effect the program needs. `RAWFRAME_CHECK` and `RAWFRAME_PANIC` are contract checks that stay in every build. The assertion level is a build input set from the configuration; a translation unit built outside the build system fails rather than guess it.

Input from outside the process (files, network data, scripts, arguments) is never handled by an assertion: it is validated and refused with an error in every build. A broken assertion or check takes the fatal path, which writes a bounded crash record to standard error and ends the process as it would have ended; it never allocates on the way.

## Diagnostics

An owner reports through an `Emitter` handed to it at construction; a default-constructed one is disabled, and there is no global emitter to fall back to. A record is a log record, a span or a metric, each with an identity of a domain and a code built only from constants, so text from untrusted input can never become an identity. Fields carry a clearance; a `Secret` field is removed before any sink writes.

The NDJSON sink serializes, truncates and redacts on the emitting thread into a buffer allocated once, and never performs I/O there; `drain` hands finished bytes to a writer. A full buffer drops the newest record and counts it. A rate limiter passes each identity's log records at most a set number of times per window and carries the count of what it held back; spans and metrics are never limited, since gaps in them would mislead.

## Work and time

`execution` owns threads. A Host has at most one executor of each kind: CPU work, sized from the processors the process may actually use (its affinity and, on Linux, its cgroup quota, never the machine's count alone), and blocking I/O. Work is submitted by an admitted owner under a quota; there is no default quota, and `critical` priority is for trusted owners only. Priority never decides gameplay order.

- A **job scope** runs work that finishes before the scope does, so jobs may borrow anything that outlives it. Submission cannot fail: when the queue or quota is full, the submitting thread runs the job itself. Waiting helps run queued work rather than blocking a worker.
- **Cancellation** is a tree that follows ownership: a scope is created from its parent, cancelled when it is, and destroyed before it. Cancellation is cooperative and flows parent to child only.
- **Time** is monotonic, in nanoseconds, and never converted from wall time. The Host owns the clock; tests own a `ManualClock` that moves only when told to. A loop that waits between iterations waits on an `execution::Sleeper`, which on Windows is a high-resolution timer: a plain sleep there ends on the system's 15.6 ms tick, which would hold a 120 Hz loop to 64 iterations a second.

The Host watches its executors: work that waits or runs while no task finishes is a stall, and a stall of `host.stall_ms` ends the run. A task whose length something outside the engine decides, such as a graphics driver's compiler, is left out of that where its owner's quota says so (`Quota::mayOutlast`), and that owner leaves workers for the others.

On the web, which has no threads, executors are drained by the Host, locks are empty, and every wait runs the work it waits on; a wait still unsatisfied after that is a deadlock and takes the fatal path.

Every capacity and limit of this layer lives in `rawframe/execution/bounds.h`, and no other source spells one as a literal; the check enforces it.

## Composition

A program is a composition of **participants**. Each declares:

- the capabilities it provides and requires, and those it may lend;
- the roles (`DedicatedServer`, `Client`, `Tool`, `Test`) and platforms it is eligible for;
- its lifetime scope (`Host`, `Runtime` or `World`; a participant depends only on ones that live at least as long);
- the executors it needs and its quota on each;
- its stop budget, which must be positive, and nested inside its parent's;
- the Host phases it runs in.

Modules register their participants through a registrar that the host program calls explicitly; nothing registers itself through a static object. The plan is built before anything is constructed: it picks one provider per capability, refuses a missing or doubled one, checks every budget's nesting, and reports every problem at once. A participant runs only in the phases it declared, and only through what its context hands it.

## The Host

The Host owns the process's authorities (the clock, the executors, the root cancellation scope, the configuration and the files it may read) and lends them to the composition. Its lifecycle moves one way: `starting`, `preparing`, `ready`, `active`, `draining`, `stopping`, `stopped`, with `failed` from any state before draining. Admission of new connections is open only while `active`. Health (`healthy`, `degraded`, `unhealthy`) is separate: a healthy Host may be draining, and an unhealthy one is drained and stopped.

Those that put something on the screen (the device, its frames, a headset's session and the loading's screen) declare that they start **ahead**: they come first in the plan, and may depend only on others that do. Where one of them has something to show meanwhile (`Participant::showsLoading`), the Host has all others constructed on a thread of their own while it starts those ahead and runs their phases, with `HostFrame::loading` set, until that is done. The others are started on the Host's thread, between two of its iterations. So a factory may run beside another participant's start or a frame: it touches only what it owns and the capabilities it was given. A stop that comes meanwhile cancels the root scope, which ends the reading early, and takes down what there is. A program that shows nothing, a server or a tool, starts in one row as before.

A Host can be **stepped** (`host.step_rate`): the clock it lends its participants, and `HostFrame::now`, go on by one step an iteration, however long the iteration took, and stand while a participant asks for it (`ParticipantContext::holdTime`). That is how a film is made (`render.film`): its picture is waited for, and the time stands while one still lacks something. Everything that goes by the lent clock steps along, ticks, the smoothing between them and a loopback's latency among it. The Host's own watch, its drain and the executors go by the machine's clock, and so does whatever tells how long something took: phases, ticks, systems, Kest and checkpoints (`ParticipantContext::machineClock`). QUIC and the browser's transport refuse to start in a stepped Host, as what is at their other end does not wait.

A stop request (SIGINT, SIGTERM, or the console's control events on Windows) starts a drain: the Host waits for the connections participants still serve, up to `host.drain_ms`, then quiesces and stops participants in reverse start order, dependents before their dependencies, each within its budget.

Each iteration runs the phases in order. A World that falls behind catches up at most `world.maximum_ticks_per_iteration` ticks an iteration; behind by `world.degraded_ms` it is degraded and closes admission, and behind by `world.debt_limit_ms`, or degraded for `world.overload_ms`, it is overloaded. A World paused, or held at a debugger's breakpoint, owes no ticks for the time it stood still.

That is for a server of many, which a supervisor starts anew elsewhere. A World that a person plays here (`Simulation::playedHere`) is never overloaded. Where the machine cannot keep the rate it goes slower: time it is behind by more than 250 ms is let go, so it neither ends the game nor hurries after what it lost, and it owes nothing for what the other participants took to start: its time counts from the Host's first iteration. Only wall time is let go. The ticks run whole and in order, so a run gives the same results at any speed. Replication says so for the server that was started along with its own player's client (`RAWFRAME_OWN_PLAYER`), and for the client that plays from its own devices (`bots.player`); no setting repeats it. `plays_slower` in the log says how much time was lost, once a minute at the most.

**A picture is made beside the World.** With `host.drawing_beside`, `present` runs on a thread of the Host's own (`execution::Companion`) while the Host goes on with the rest of this iteration and the next one's input and ticks. The two meet in one place, before `presentation_extract`:

- What `present` reads was written before it began and is written again only after it ended, so nothing is kept twice. A participant that gives something to its own `present` writes it in `presentation_extract` alone; what another phase needs of it (a player's view, which a game's input reads) is worked out there too, never in `present`.
- What `present` works out of the World is worked out from a copy. A figure is posed there, once it is known to be seen, from what `world_animation::Figures` took over of its graph in `presentation_extract`; the World's own `AnimationQueries` belong to its steps.
- What `present` reports (its health, its memory, an undone piece of work) and how long it took count from the meeting on, in the plan's order.
- The Host waits 50 ms there at the most, three ticks of 60 a second. Past that the iteration goes on without a new picture, so a picture that takes long to make holds no tick back; the World then runs its ticks as they come due. Sounds and haptics are taken from the World in `presentation_extract` too: in such an iteration they wait for the next one, which takes up all that came since, and none is lost.
- A stop waits for the picture under way before anything is quiesced.

**A frame is handed to the device beside the next one's beginning.** With `render.submitting_beside`, `mrhiDevice_SubmitFrame` runs on a thread of the device's own (`render::Device::beside`) once a frame is recorded, and `present` ends without waiting for it. One thread uses the device at a time, so every call of `Device` that reaches the graphics library waits until the submission is through. What gains is what needs no device: the next `presentation_extract`, and the choosing of what the scene shows. For that the frame is planned not as `present` begins but when something first asks for its size (`Frames::planned`), and whoever uses the frames comes in the plan after all of its scope that does not: the frames' owner declares so (`usersLast`), so it holds for every participant that ever draws, whatever its name. A frame the device refused is known only then, when the scene has taken it for shown and chosen the next one after it. That one is not made either (`Frames::lost` says two), and every scene goes on as after a cut: no motion, no history and no exposure from a picture nobody saw.

A participant asks for the one row with `ParticipantContext::keepInRow`, for as long as it needs it: from a window's change until its surface is as the window asks (it is made on the thread the window's messages come to), until the device is open, for a run that keeps its pictures (`render.capture`), for a headset, for a light bake, and while an editor or a tool looks. A phone always runs in one row, since it takes a window's surface away within a call; so does the web, which has no threads.

`host::hostMain` is every program's entry: it reads `--config`, whose relative paths are under the file's own directory, bridges the stop signals, writes diagnostics to standard output, and returns the Host's exit code.
