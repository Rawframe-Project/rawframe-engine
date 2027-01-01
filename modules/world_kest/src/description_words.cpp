#include "description_words.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <string>
#include <system_error>
#include <utility>

namespace rawframe::world_kest {

namespace {

/// The words a description's lines start with (`parseGame`, `readModLine`).
constexpr std::array<std::string_view, 68> kLineWords = {
    "acoustics",   "actions",   "admission", "analysis",     "animator",      "approve",  "area",
    "aspect",      "collision", "command",   "component",    "cover",         "effect",   "entity",
    "extension",   "field",     "font",      "frame",        "groundtexture", "input",    "interest",
    "interpolate", "label",     "layout",    "loading",      "locale",        "mapped",   "material",
    "mesh",        "message",   "mixer",     "modapi",       "mods",          "music",    "navigation",
    "nearby",      "notices",   "own",       "physics2d",    "physics3d",     "player",   "predict",
    "prefab",      "prefer",    "present",   "presentation", "program",       "queue",    "rendertexture",
    "replicate",   "sample",    "save",      "scatter",      "scene",         "sequence", "setting",
    "sound",       "spawn",     "stand",     "styles",       "system",        "text",     "texture",
    "tilemap",     "ui",        "vfx",       "volume",       "waypoints"};

/// The longest word that is compared: names are a person's, and text that is
/// not may be of any length.
constexpr std::size_t kLongestCompared = 64;

/// How many letters are to be put in, left out or changed to make `left` of
/// `right` (Levenshtein).
std::size_t stepsBetween(std::string_view left, std::string_view right) {
    std::array<std::size_t, kLongestCompared + 1> row{};
    for (std::size_t at = 0; at <= right.size(); ++at) {
        row[at] = at;
    }
    for (std::size_t from = 1; from <= left.size(); ++from) {
        std::size_t diagonal = std::exchange(row[0], from);
        for (std::size_t at = 1; at <= right.size(); ++at) {
            const std::size_t kChanged = diagonal + (left[from - 1] == right[at - 1] ? 0 : 1);
            diagonal = std::exchange(row[at], std::min({kChanged, row[at] + 1, row[at - 1] + 1}));
        }
    }
    return row[right.size()];
}

} // namespace

std::vector<std::string_view> words(std::string_view line) {
    std::vector<std::string_view> found;
    std::size_t at = 0;
    while (at < line.size()) {
        while (at < line.size() && (line[at] == ' ' || line[at] == '\t')) {
            ++at;
        }
        const std::size_t kStart = at;
        while (at < line.size() && line[at] != ' ' && line[at] != '\t') {
            ++at;
        }
        if (at > kStart) {
            found.push_back(line.substr(kStart, at - kStart));
        }
    }
    return found;
}

std::optional<double> parseReal(std::string_view word, double lowest, double highest) noexcept {
    double value = 0;
    const auto kRead = std::from_chars(word.data(), word.data() + word.size(), value);
    if (kRead.ec != std::errc{} || kRead.ptr != word.data() + word.size() || !std::isfinite(value) || value < lowest ||
        value > highest) {
        return std::nullopt;
    }
    return value;
}

bool lowerSnake(std::string_view word) noexcept {
    return !word.empty() && std::ranges::all_of(word, [](char each) {
        return (each >= 'a' && each <= 'z') || (each >= '0' && each <= '9') || each == '_';
    });
}

std::unexpected<result::Error> badLine(std::size_t line, WorldKestError error, std::string_view why) {
    return std::unexpected<result::Error>{
        result::fail(result::ErrorClass::InvalidArgument, kWorldKestDomain, code(error), why)
            .error()
            .withContext("line", std::to_string(line))};
}

std::unexpected<result::Error> badLine(std::size_t line, std::string_view why) {
    return badLine(line, WorldKestError::BadGameLine, why);
}

Nearest::Nearest(std::string_view word)
    : word_(word), steps_(word.size() > kLongestCompared ? 0 : std::max<std::size_t>(word.size() / 3, 1) + 1) {
}

void Nearest::show(std::string_view name) {
    if (steps_ == 0 || name.size() > kLongestCompared) {
        return;
    }
    if (const std::size_t kSteps = stepsBetween(word_, name); kSteps < steps_) {
        steps_ = kSteps;
        nearest_ = name;
    }
}

std::unexpected<result::Error> Nearest::refuse(std::size_t line, WorldKestError error, std::string_view why) const {
    result::Error refused = badLine(line, error, why).error().withContext("read", word_.substr(0, kLongestCompared));
    return std::unexpected<result::Error>{nearest_.empty() ? std::move(refused)
                                                           : std::move(refused).withContext("nearest", nearest_)};
}

void Faults::take(result::Error fault) {
    if (empty()) {
        first_ = std::move(fault);
    } else if (!full()) {
        more_->push_back(std::move(fault));
    }
}

std::unexpected<result::Error> unknownLine(std::size_t line, std::string_view word) {
    return nearestOf(word, kLineWords, std::identity{})
        .refuse(line, WorldKestError::BadGameLine, "no line of a description starts with this word");
}

} // namespace rawframe::world_kest
