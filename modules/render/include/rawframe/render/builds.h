#pragma once

// What the driver compiles beside the frames. One pipeline can take a second,
// so none is compiled on the thread that draws: a frame asks for it and goes
// on without it until the device answers.

#include "rawframe/base/threads.h"
#include "rawframe/execution/executor.h"
#include "rawframe/execution/time.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::render {

/// When a build begins beside the others that wait: what a frame that is shown
/// draws with, what a view to come will, and what is made for later.
enum class Turn : std::uint8_t {
    Now,
    Soon,
    Later
};

/// Builds run on an executor's workers, so many at a time, by their turn and in
/// the order they were added; what is not seen yet leaves one place of several free.
/// Of those that share a shader the first runs alone: a driver
/// keeps what it compiled of a shader, and two at once would compile it twice.
class Builds {
public:
    /// On `executor`, which admitted `owner` for `atOnce` tasks and outlives
    /// this; one for calls that block, as a step may not wait for a compiler.
    Builds(execution::Executor& executor, execution::OwnerId owner, std::size_t atOnce) noexcept;
    Builds(const Builds&) = delete;
    Builds& operator=(const Builds&) = delete;
    /// What has not begun never does; what runs is waited for.
    ~Builds();

    /// `build` is run on a worker; `entry` tells what it shares, `shader` whose
    /// turn it takes, and `name` who it is for.
    void add(std::uint64_t entry, std::uint64_t shader, std::string_view name, std::function<void()> build);
    /// What is not begun of `shader`, and is added of it from now on, takes `turn`:
    /// `Now` where this was never said.
    void take(std::uint64_t shader, Turn turn);
    /// Begins what an executor without room refused before.
    void pump() noexcept;
    /// From now on `atOnce` at a time, no more than the executor admitted for.
    /// What runs already ends as it would have.
    void allow(std::size_t atOnce) noexcept;
    /// The names of what has run for `longest` and is not done at `now`, each
    /// told once; a build counts from the first time this sees it run.
    [[nodiscard]] std::vector<std::string> overdue(execution::MonotonicInstant now,
                                                   execution::MonotonicDuration longest);

private:
    struct Build {
        std::uint64_t entry = 0;
        std::uint64_t shader = 0;
        Turn turn = Turn::Now;
        std::string name;
        std::function<void()> run;
        std::optional<execution::MonotonicInstant> seen = std::nullopt;
        bool told = false;
    };

    /// Begins as many as may run. Requires mutex_.
    void beginLocked() noexcept;
    void run(std::list<Build>::iterator build) noexcept;

    execution::Executor& executor_;
    execution::OwnerId owner_;
    std::size_t atOnce_;

    base::Mutex mutex_;
    base::Condition ended_;
    std::list<Build> waiting_;
    std::list<Build> running_;
    /// The entries of what began, and whether a first build of each ended.
    std::map<std::uint64_t, bool> built_;
    /// The turns told, but for `Now`.
    std::map<std::uint64_t, Turn> turns_;
};

} // namespace rawframe::render
