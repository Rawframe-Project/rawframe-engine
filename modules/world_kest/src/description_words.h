#pragma once

// Reading a description's lines (game.cpp, mod.cpp): a line's words, the
// words' forms, and a line refused by its number.

#include "rawframe/result/result.h"
#include "rawframe/world_kest/errors.h"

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

} // namespace rawframe::world_kest
