#include "rawframe/stand/stand.h"

#include "levels.h"
#include "rawframe/base/number_text.h"
#include "rawframe/stand/errors.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <span>
#include <utility>

namespace rawframe::stand {

namespace {

std::unexpected<result::Error> refused(std::size_t line, std::string_view why) {
    return result::fail(result::ErrorClass::InvalidArgument,
                        kStandDomain,
                        code(StandError::BadSource),
                        "stand line " + std::to_string(line) + ": " + std::string{why});
}

/// The line's words, split on spaces and tabs, with a comment left out.
void wordsOf(std::string_view line, std::vector<std::string_view>& words) {
    line = line.substr(0, line.find('#'));
    constexpr std::string_view kBetween = " \t\r";
    words.clear();
    std::size_t at = line.find_first_not_of(kBetween);
    while (at != std::string_view::npos) {
        const std::size_t kEnd = std::min(line.find_first_of(kBetween, at), line.size());
        words.push_back(line.substr(at, kEnd - at));
        at = line.find_first_not_of(kBetween, kEnd);
    }
}

template <class Number> std::optional<Number> wholeOf(std::string_view word) {
    Number value{};
    const auto [kEnd, kError] = std::from_chars(word.data(), word.data() + word.size(), value);
    return kError == std::errc{} && kEnd == word.data() + word.size() ? std::optional{value} : std::nullopt;
}

/// A number from `least` to `most`; one that is not finite is in no range.
std::optional<double> within(std::string_view word, double least, double most) {
    double value = 0;
    const auto [kEnd, kError] = std::from_chars(word.data(), word.data() + word.size(), value);
    if (kError != std::errc{} || kEnd != word.data() + word.size() || !(value >= least && value <= most)) {
        return std::nullopt;
    }
    // One spelling of nought.
    return value == 0 ? 0 : value;
}

/// `digits` lowercase hexadecimal digits.
std::optional<std::uint64_t> hexOf(std::string_view word, std::size_t digits) {
    if (word.size() != digits || !std::ranges::all_of(word, [](char each) {
            return (each >= '0' && each <= '9') || (each >= 'a' && each <= 'f');
        })) {
        return std::nullopt;
    }
    std::uint64_t value = 0;
    std::from_chars(word.data(), word.data() + word.size(), value, 16);
    return value;
}

std::optional<std::uint64_t> identityOf(std::string_view word) {
    const std::optional<std::uint64_t> kValue = hexOf(word, 16);
    // Nought is no one's identity.
    return kValue.value_or(0) != 0 ? kValue : std::nullopt;
}

std::string hexText(std::uint64_t value, int digits) {
    char text[17];
    std::snprintf(text, sizeof text, "%0*llx", digits, static_cast<unsigned long long>(value));
    return text;
}

/// A stand as its lines are read, one after another.
struct Reader {
    const StandLimits& limits;
    Stand made;
    std::size_t line = 0;
    /// The levels of all kinds so far.
    std::size_t levels = 0;

    using Words = std::span<const std::string_view>;

    result::Status head(Words words) {
        if (words.size() != 2 || words[0] != "stand" || words[1] != "1") {
            return refused(line, "a stand begins `stand 1`");
        }
        return {};
    }

    /// The kind read so far is whole.
    [[nodiscard]] result::Status finished() const {
        if (!made.kinds.empty() && made.kinds.back().levels.empty()) {
            return refused(line, "kind " + made.kinds.back().name + " needs a level to be drawn with");
        }
        return {};
    }

    result::Status kind(Words words) {
        RAWFRAME_TRY(finished());
        const auto kHeight = words.size() == 4 ? within(words[2], 0.01, limits.mostSize) : std::nullopt;
        const auto kReach = words.size() == 4 ? within(words[3], 0.01, limits.mostSize) : std::nullopt;
        if (!kHeight.has_value() || !kReach.has_value() || words[1].size() > limits.mostNameBytes ||
            std::ranges::contains(made.kinds, words[1], &Kind::name) || !made.plants.empty()) {
            return refused(line,
                           "a kind is a name of its own, then its mesh's height and how far it reaches from its foot, "
                           "to " +
                               base::numberText(limits.mostSize) + " meters, before the plants");
        }
        if (made.kinds.size() == limits.mostKinds) {
            return refused(line, "a stand has at most " + std::to_string(limits.mostKinds) + " kinds");
        }
        made.kinds.push_back(Kind{.name = std::string{words[1]},
                                  .height = *kHeight,
                                  .reach = *kReach,
                                  .levels = {},
                                  .shadows = {},
                                  .solid = {}});
        return {};
    }

    result::Status level(Words words, Kind& kind) {
        const bool kWhole = words.size() == 5;
        const auto kTo = kWhole ? within(words[1], 0, limits.mostMeters) : std::nullopt;
        const auto kMargin = kWhole && kTo.has_value() ? within(words[2], 0, *kTo) : std::nullopt;
        const auto kMesh = kWhole ? identityOf(words[3]) : std::nullopt;
        const auto kMaterial = kWhole ? identityOf(words[4]) : std::nullopt;
        if (!kMargin.has_value() || *kTo == 0 || !kMesh.has_value() || !kMaterial.has_value()) {
            return refused(
                line,
                "a level is the distance it ends at, past nought, the length before it over which it changes, then a "
                "mesh and a material by sixteen hexadecimal digits each, not all nought");
        }
        const auto kBefore =
            kind.levels.empty() ? std::nullopt : std::optional{static_cast<float>(kind.levels.back().to)};
        if (const auto kWhy = refusedLevel(static_cast<float>(*kTo),
                                           static_cast<float>(*kMargin),
                                           kBefore,
                                           kind.levels.size() + 1,
                                           ++levels,
                                           limits);
            kWhy.has_value()) {
            return refused(line, *kWhy);
        }
        kind.levels.push_back(Level{.to = *kTo, .margin = *kMargin, .mesh = *kMesh, .material = *kMaterial});
        return {};
    }

    result::Status shadow(Words words, Kind& kind) {
        const bool kWhole = words.size() == 4 && kind.shadows.size() < limits.mostShadows;
        const auto kTo = kWhole ? within(words[1], 0, limits.mostMeters) : std::nullopt;
        const auto kMesh = kWhole ? identityOf(words[2]) : std::nullopt;
        const auto kMaterial = kWhole ? identityOf(words[3]) : std::nullopt;
        const double kBefore = kind.shadows.empty() ? 0 : kind.shadows.back().to;
        if (!kTo.has_value() || static_cast<float>(*kTo) <= static_cast<float>(kBefore) || !kMesh.has_value() ||
            !kMaterial.has_value()) {
            return refused(line,
                           "a shadow is how far from the camera it falls at the most, past the one before it, then a "
                           "mesh and a material by sixteen hexadecimal digits each, not all nought; a kind has at "
                           "most " +
                               std::to_string(limits.mostShadows));
        }
        kind.shadows.push_back(
            Shadow{.to = *kTo, .mesh = *kMesh, .material = *kMaterial, .outline = words[0] == "outline"});
        return {};
    }

    result::Status solid(Words words, Kind& kind) {
        const auto kRadius = words.size() == 3 ? within(words[1], 0.01, limits.mostSolidRadius) : std::nullopt;
        const auto kHeight = words.size() == 3 ? within(words[2], 0.01, limits.mostSize) : std::nullopt;
        if (!kRadius.has_value() || !kHeight.has_value() || kind.solid.has_value()) {
            return refused(line,
                           "what is solid of a kind is said once, its radius to " +
                               base::numberText(limits.mostSolidRadius) + " and its height to " +
                               base::numberText(limits.mostSize) + " meters, a centimeter at least");
        }
        kind.solid = Solid{.radius = *kRadius, .height = *kHeight};
        return {};
    }

    result::Status plant(Words words) {
        if (words.size() < 5 || words.size() > 9) {
            return refused(line, "a plant is a kind and three meters, then its turn, height, width and color");
        }
        const auto kKind = std::ranges::find(made.kinds, words[1], &Kind::name);
        if (kKind == made.kinds.end()) {
            return refused(line, "a plant's kind is one of the stand's");
        }
        if (made.plants.size() == limits.mostPlants) {
            return refused(line, "a stand has at most " + std::to_string(limits.mostPlants) + " plants");
        }
        Plant plant{.kind = static_cast<std::uint32_t>(kKind - made.kinds.begin())};
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const auto kAt = within(words[2 + axis], -limits.mostMeters, limits.mostMeters);
            if (!kAt.has_value()) {
                return refused(
                    line, "a plant stands within " + base::numberText(limits.mostMeters) + " meters of its entity");
            }
            plant.at.at(axis) = *kAt;
        }
        const auto kTurn = words.size() > 5 ? within(words[5], 0, 360) : std::optional<double>{0};
        const auto kHigh =
            words.size() > 6 ? within(words[6], limits.leastTimes, limits.mostTimes) : std::optional<double>{1};
        const auto kWide =
            words.size() > 7 ? within(words[7], limits.leastTimes, limits.mostTimes) : std::optional<double>{1};
        const auto kColor = words.size() > 8 ? hexOf(words[8], 6) : std::optional<std::uint64_t>{0xFFFFFF};
        if (!kTurn.has_value() || *kTurn == 360 || !kHigh.has_value() || !kWide.has_value() || !kColor.has_value()) {
            return refused(line,
                           "a plant's turn is from 0 to below 360 degrees, its height and width from " +
                               base::numberText(limits.leastTimes) + " to " + base::numberText(limits.mostTimes) +
                               " times its mesh's, and its color six hexadecimal digits");
        }
        plant.turn = *kTurn;
        plant.high = *kHigh;
        plant.wide = *kWide;
        plant.color = static_cast<std::uint32_t>(*kColor);
        made.plants.push_back(plant);
        return {};
    }

    result::Status read(Words words) {
        const std::string_view kWord = words[0];
        if (kWord == "kind") {
            return kind(words);
        }
        if (kWord == "plant") {
            if (made.plants.empty()) {
                RAWFRAME_TRY(finished());
            }
            return plant(words);
        }
        if (!made.kinds.empty() && made.plants.empty()) {
            if (kWord == "level") {
                return level(words, made.kinds.back());
            }
            if (kWord == "shadow" || kWord == "outline") {
                return shadow(words, made.kinds.back());
            }
            if (kWord == "solid") {
                return solid(words, made.kinds.back());
            }
        }
        return refused(line, "a stand's lines are kind, with its level, shadow, outline and solid, and then plant");
    }
};

} // namespace

result::Result<Stand> parseStand(std::string_view text, const StandLimits& limits) {
    Reader reader{.limits = limits, .made = {}};
    bool headed = false;
    std::size_t at = 0;
    std::vector<std::string_view> words;
    while (at <= text.size()) {
        const std::size_t kEnd = std::min(text.find('\n', at), text.size());
        wordsOf(text.substr(at, kEnd - at), words);
        at = kEnd + 1;
        ++reader.line;
        if (words.empty()) {
            continue;
        }
        RAWFRAME_TRY(headed ? reader.read(words) : reader.head(words));
        headed = true;
    }
    RAWFRAME_TRY(reader.finished());
    if (reader.made.kinds.empty()) {
        return refused(reader.line, "a stand has a kind at least");
    }
    return std::move(reader.made);
}

std::string writeStand(const Stand& stand) {
    const auto kPut = [](std::string& into, double value) {
        into += ' ';
        into += base::numberText(value);
    };
    std::string made = "stand 1\n";
    for (const Kind& kind : stand.kinds) {
        made += "kind " + kind.name;
        kPut(made, kind.height);
        kPut(made, kind.reach);
        made += '\n';
        for (const Level& level : kind.levels) {
            made += "level";
            kPut(made, level.to);
            kPut(made, level.margin);
            made += " " + hexText(level.mesh, 16) + " " + hexText(level.material, 16) + "\n";
        }
        for (const Shadow& shadow : kind.shadows) {
            made += shadow.outline ? "outline" : "shadow";
            kPut(made, shadow.to);
            made += " " + hexText(shadow.mesh, 16) + " " + hexText(shadow.material, 16) + "\n";
        }
        if (kind.solid.has_value()) {
            made += "solid";
            kPut(made, kind.solid->radius);
            kPut(made, kind.solid->height);
            made += '\n';
        }
    }
    const Plant kPlain;
    for (const Plant& plant : stand.plants) {
        made += "plant " + stand.kinds.at(plant.kind).name;
        for (const double kAt : plant.at) {
            kPut(made, kAt);
        }
        // What is as it would be left out, from the last one on, is.
        const std::size_t kGiven = plant.color != kPlain.color ? 4
                                   : plant.wide != kPlain.wide ? 3
                                   : plant.high != kPlain.high ? 2
                                   : plant.turn != kPlain.turn ? 1
                                                               : 0;
        const std::array<double, 3> kNumbers = {plant.turn, plant.high, plant.wide};
        for (std::size_t each = 0; each < std::min<std::size_t>(kGiven, 3); ++each) {
            kPut(made, kNumbers.at(each));
        }
        if (kGiven == 4) {
            made += " " + hexText(plant.color, 6);
        }
        made += '\n';
    }
    return made;
}

} // namespace rawframe::stand
