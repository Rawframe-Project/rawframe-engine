#pragma once

// Reading the source tree from a test, the same way natively and in the web
// build, where the engine has no file system (RAWFRAME_FILE_SYSTEM) but the
// test runner lends Node's: for tests that compare what the engine embeds or
// compiles with the files in the repository.

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::test {

/// A file's bytes as text; empty when it does not read.
[[nodiscard]] std::string readFile(const std::string& path);

/// Ends the run, saying on standard error that `what` is missing.
[[noreturn]] void endWithout(std::string_view what) noexcept;

/// The same of a file that a test stands on: one that does not read ends the run with
/// its path, where the test would go on with nothing.
[[nodiscard]] std::string neededFile(const std::string& path);

/// The value of a result or an optional that a test stands on, `what` it is for one
/// that has none, which ends the run.
template <typename Made> [[nodiscard]] auto needed(Made made, std::string_view what) {
    if (!made.has_value()) {
        endWithout(what);
    }
    return *std::move(made);
}

/// Every regular file under `directory` whose name ends in `suffix`, by its
/// path relative to `directory` with `/` between parts, in path order.
[[nodiscard]] std::vector<std::string> filesUnder(const std::string& directory, std::string_view suffix);

} // namespace rawframe::test
