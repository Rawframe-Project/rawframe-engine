#pragma once

// Reading a description's lines (game.cpp, mod.cpp): a line's words, the
// words' forms, and a line refused by its number.

#include "rawframe/result/result.h"
#include "rawframe/world_kest/errors.h"
#include "rawframe/world_kest/game.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::world_kest {

/// A line's words, split at spaces and tabs.
[[nodiscard]] std::vector<std::string_view> words(std::string_view line);

/// A finite number within a range, as a word.
[[nodiscard]] std::optional<double> parseReal(std::string_view word, double lowest, double highest) noexcept;

/// Lower-case letters, digits, and underscores, at least one.
[[nodiscard]] bool lowerSnake(std::string_view word) noexcept;

/// The identities and the files a kind of line has named, each once: looked
/// up rather than searched for, since a game may name thousands.
class Taken {
public:
    /// Takes both, and says whether neither was taken before.
    [[nodiscard]] bool take(std::uint64_t identity, std::string_view file) {
        const bool kIdentity = takeIdentity(identity);
        return takeFile(file) && kIdentity;
    }
    [[nodiscard]] bool takeIdentity(std::uint64_t identity) {
        return identities_.insert(identity).second;
    }
    [[nodiscard]] bool takeFile(std::string_view file) {
        return files_.emplace(file).second;
    }

    [[nodiscard]] bool hasFile(std::string_view file) const {
        return files_.contains(file);
    }

private:
    std::set<std::uint64_t> identities_;
    std::set<std::string, std::less<>> files_;
};

/// Line `line` refused as `error`, `bad_game_line` unless said.
[[nodiscard]] std::unexpected<result::Error> badLine(std::size_t line, WorldKestError error, std::string_view why);
[[nodiscard]] std::unexpected<result::Error> badLine(std::size_t line, std::string_view why);

/// Keeps the one of the names it is shown that is spelled most like a word
/// that names nothing, for who wrote the word. One that shares too little with
/// it is none.
class Nearest {
public:
    explicit Nearest(std::string_view word);

    void show(std::string_view name);

    /// Line `line` refused for the word: what it read, and the nearest name.
    [[nodiscard]] std::unexpected<result::Error>
    refuse(std::size_t line, WorldKestError error, std::string_view why) const;

private:
    std::string word_;
    std::string nearest_;
    std::size_t steps_;
};

/// `names`, each by `name`, asked for the one nearest to `word`.
template <typename Names, typename Name>
[[nodiscard]] Nearest nearestOf(std::string_view word, const Names& names, Name name) {
    Nearest nearest{word};
    for (const auto& each : names) {
        nearest.show(std::invoke(name, each));
    }
    return nearest;
}

/// What is wrong with a description: the first fault, by which it is refused,
/// and up to `kMaximumGameFaults` in all for who asked for the others.
class Faults {
public:
    /// The others go to `more`; without it the first is all there is.
    explicit Faults(std::vector<result::Error>* more) : more_(more) {
    }

    void take(result::Error fault);

    [[nodiscard]] bool empty() const noexcept {
        return !first_.has_value();
    }
    /// Whether nothing more is to be looked for.
    [[nodiscard]] bool full() const noexcept {
        return !empty() && (more_ == nullptr || more_->size() + 1 >= kMaximumGameFaults);
    }
    /// The first, of some.
    [[nodiscard]] std::unexpected<result::Error> first() {
        return std::unexpected{std::move(*first_)};
    }

private:
    std::vector<result::Error>* more_;
    std::optional<result::Error> first_;
};

/// Line `line`, which starts with no word a description has.
[[nodiscard]] std::unexpected<result::Error> unknownLine(std::size_t line, std::string_view word);

} // namespace rawframe::world_kest
