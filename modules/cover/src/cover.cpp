#include "rawframe/cover/cover.h"

#include "rawframe/base/number_text.h"
#include "rawframe/cover/errors.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <limits>
#include <utility>

namespace rawframe::cover {

namespace {

std::unexpected<result::Error> refused(std::size_t line, std::string_view why) {
    return result::fail(result::ErrorClass::InvalidArgument,
                        kCoverDomain,
                        code(CoverError::BadSource),
                        "cover line " + std::to_string(line) + ": " + std::string{why});
}

/// The line's words, split on spaces and tabs, with a comment left out.
std::vector<std::string_view> wordsOf(std::string_view line) {
    line = line.substr(0, line.find('#'));
    constexpr std::string_view kBetween = " \t\r";
    std::vector<std::string_view> words;
    std::size_t at = line.find_first_not_of(kBetween);
    while (at != std::string_view::npos) {
        const std::size_t kEnd = std::min(line.find_first_of(kBetween, at), line.size());
        words.push_back(line.substr(at, kEnd - at));
        at = line.find_first_not_of(kBetween, kEnd);
    }
    return words;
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

/// Two numbers of a range, the second past the first.
std::optional<Range> rangeOf(std::string_view from, std::string_view to, double most) {
    const auto kFrom = within(from, 0, most);
    const auto kTo = within(to, 0, most);
    // What thins out is divided by how far apart they are, in floats.
    if (!kFrom.has_value() || !kTo.has_value() ||
        !(static_cast<float>(*kTo) - static_cast<float>(*kFrom) >= std::numeric_limits<float>::min())) {
        return std::nullopt;
    }
    return Range{.from = *kFrom, .to = *kTo};
}

std::optional<std::uint64_t> identityOf(std::string_view word) {
    constexpr std::size_t kDigits = 16;
    if (word.size() != kDigits || !std::ranges::all_of(word, [](char each) {
            return (each >= '0' && each <= '9') || (each >= 'a' && each <= 'f');
        })) {
        return std::nullopt;
    }
    std::uint64_t value = 0;
    std::from_chars(word.data(), word.data() + word.size(), value, 16);
    // Nought is no one's identity.
    return value != 0 ? std::optional{value} : std::nullopt;
}

std::string identityText(std::uint64_t value) {
    char text[17];
    std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(value));
    return text;
}

/// A cover as its lines are read, one after another.
struct Reader {
    const CoverLimits& limits;
    Cover made;
    std::size_t line = 0;
    bool seeded = false;
    /// Of every kind so far.
    std::size_t growths = 0;
    std::size_t draws = 0;

    using Words = std::span<const std::string_view>;

    [[nodiscard]] bool named(std::string_view name) const {
        return name.size() <= limits.mostNameBytes;
    }

    result::Status head(Words words) {
        if (words.size() != 2 || words[0] != "cover" || words[1] != "1") {
            return refused(line, "a cover begins `cover 1`");
        }
        return {};
    }

    result::Status ring(Words words) {
        if (made.rings.size() == limits.mostRings || !made.kinds.empty()) {
            return refused(line,
                           "a cover has at most " + std::to_string(limits.mostRings) + " rings, before its kinds");
        }
        const auto kCell = words.size() == 4 ? within(words[1], limits.leastCell, limits.mostMeters) : std::nullopt;
        const auto kRange = words.size() == 4 ? rangeOf(words[2], words[3], limits.mostMeters) : std::nullopt;
        if (!kCell.has_value() || !kRange.has_value()) {
            return refused(line,
                           "a ring is the side of its cells, from " + base::numberText(limits.leastCell) +
                               " meters, then the two distances it thins out between");
        }
        if (kRange->to > *kCell * limits.mostReach) {
            return refused(line, "a ring reaches at most " + base::numberText(limits.mostReach) + " of its cells");
        }
        if (!made.rings.empty() && kRange->from < made.rings.back().to) {
            return refused(line, "a ring thins out past where the one before it is gone");
        }
        made.rings.push_back(Ring{.cell = *kCell, .from = kRange->from, .to = kRange->to});
        return {};
    }

    result::Status clear(Words words) {
        const auto kMeters = words.size() == 3 ? within(words[2], 0, limits.mostMeters) : std::nullopt;
        if (!kMeters.has_value() || *kMeters == 0 || !named(words[1]) || !made.kinds.empty() ||
            std::ranges::contains(made.clears, words[1], &Clear::spline)) {
            return refused(line, "a clear is a spline's name, each once, and meters past nought, before the kinds");
        }
        if (made.clears.size() == limits.mostClears) {
            return refused(line, "a cover clears at most " + std::to_string(limits.mostClears) + " splines");
        }
        made.clears.push_back(Clear{.spline = std::string{words[1]}, .meters = *kMeters});
        return {};
    }

    /// The kind read so far is whole.
    [[nodiscard]] result::Status finished() const {
        if (!made.kinds.empty() && (made.kinds.back().on.empty() || made.kinds.back().draws.empty())) {
            return refused(line, "kind " + made.kinds.back().name + " needs a layer to grow on and a mesh to draw");
        }
        return {};
    }

    result::Status kind(Words words) {
        RAWFRAME_TRY(finished());
        if (words.size() != 2 || !named(words[1]) || std::ranges::contains(made.kinds, words[1], &Kind::name)) {
            return refused(line, "a kind has a name of its own");
        }
        if (made.rings.empty()) {
            return refused(line, "a cover's rings come before its kinds");
        }
        if (made.kinds.size() == limits.mostKinds) {
            return refused(line, "a cover has at most " + std::to_string(limits.mostKinds) + " kinds");
        }
        made.kinds.push_back(
            Kind{.name = std::string{words[1]}, .on = {}, .bare = {}, .drift = {}, .wide = {}, .draws = {}});
        return {};
    }

    result::Status on(Words words, Kind& kind) {
        const bool kWhole = words.size() == 5;
        const auto kShare = kWhole ? within(words[2], 0, 1) : std::nullopt;
        const auto kLeast = kWhole ? within(words[3], limits.leastHeight, limits.mostHeight) : std::nullopt;
        const auto kMost = kWhole ? within(words[4], limits.leastHeight, limits.mostHeight) : std::nullopt;
        if (!kShare.has_value() || *kShare == 0 || !kLeast.has_value() || !kMost.has_value() || *kMost < *kLeast ||
            !named(words[1]) || std::ranges::contains(kind.on, words[1], &Growth::layer)) {
            return refused(
                line,
                "what a kind grows on is a layer, each once, a share past 0 and up to 1, and its least and most "
                "height, from " +
                    base::numberText(limits.leastHeight) + " meters");
        }
        if (kind.on.size() == limits.mostGrowths) {
            return refused(line, "a kind grows on at most " + std::to_string(limits.mostGrowths) + " layers");
        }
        if (++growths > limits.mostGrowthsInAll) {
            return refused(line,
                           "a cover's kinds grow on at most " + std::to_string(limits.mostGrowthsInAll) +
                               " layers, counted for each");
        }
        kind.on.push_back(Growth{.layer = std::string{words[1]}, .share = *kShare, .least = *kLeast, .most = *kMost});
        return {};
    }

    result::Status draw(Words words, Kind& kind) {
        const auto kRing = words.size() == 4 ? wholeOf<std::uint32_t>(words[1]) : std::nullopt;
        const auto kMesh = words.size() == 4 ? identityOf(words[2]) : std::nullopt;
        const auto kMaterial = words.size() == 4 ? identityOf(words[3]) : std::nullopt;
        if (!kRing.has_value() || *kRing >= made.rings.size() || !kMesh.has_value() || !kMaterial.has_value()) {
            return refused(line,
                           "a draw is one of the cover's rings, from 0, then a mesh and a material by sixteen "
                           "hexadecimal digits each, not all nought");
        }
        if (static_cast<std::size_t>(std::ranges::count(kind.draws, *kRing, &Draw::ring)) == limits.mostDraws) {
            return refused(line, "a kind draws at most " + std::to_string(limits.mostDraws) + " meshes in a ring");
        }
        if (++draws > limits.mostDrawsInAll) {
            return refused(line,
                           "a cover's kinds draw at most " + std::to_string(limits.mostDrawsInAll) + " meshes in all");
        }
        kind.draws.push_back(Draw{.ring = *kRing, .mesh = *kMesh, .material = *kMaterial});
        return {};
    }

    result::Status read(Words words) {
        const std::string_view kWord = words[0];
        if (kWord == "seed") {
            const auto kSeed = words.size() == 2 ? wholeOf<std::uint32_t>(words[1]) : std::nullopt;
            if (!kSeed.has_value() || seeded || !made.kinds.empty()) {
                return refused(line, "a cover has one seed, a whole number of 32 bits, before the kinds");
            }
            seeded = true;
            made.seed = *kSeed;
            return {};
        }
        if (kWord == "ring") {
            return ring(words);
        }
        if (kWord == "clear") {
            return clear(words);
        }
        if (kWord == "kind") {
            return kind(words);
        }
        if (!made.kinds.empty()) {
            Kind& last = made.kinds.back();
            if (kWord == "on") {
                return on(words, last);
            }
            if (kWord == "draw") {
                return draw(words, last);
            }
            if (kWord == "bare" && !last.bare.has_value()) {
                last.bare = words.size() == 3 ? rangeOf(words[1], words[2], limits.mostMeters) : std::nullopt;
                return last.bare.has_value()
                           ? result::Status{}
                           : refused(line, "bare is two steepnesses, rise over run, the second the steeper");
            }
            if (kWord == "drift" && !last.drift.has_value()) {
                const auto kMeters =
                    words.size() == 4 ? within(words[1], limits.leastCell, limits.mostMeters) : std::nullopt;
                const auto kRange = words.size() == 4 ? rangeOf(words[2], words[3], 1) : std::nullopt;
                if (!kMeters.has_value() || !kRange.has_value()) {
                    return refused(line, "a drift is its meters, then two numbers from 0 to 1, the second the larger");
                }
                last.drift = Drift{.meters = *kMeters, .range = *kRange};
                return {};
            }
            if (kWord == "wide" && !last.wide.has_value()) {
                const auto kLeast =
                    words.size() == 3 ? within(words[1], limits.leastWidth, limits.mostWidth) : std::nullopt;
                const auto kMost =
                    words.size() == 3 ? within(words[2], limits.leastWidth, limits.mostWidth) : std::nullopt;
                if (!kLeast.has_value() || !kMost.has_value() || *kMost < *kLeast) {
                    return refused(line,
                                   "wide is the least and the most times as wide as modelled, from " +
                                       base::numberText(limits.leastWidth) + " to " +
                                       base::numberText(limits.mostWidth));
                }
                last.wide = Range{.from = *kLeast, .to = *kMost};
                return {};
            }
        }
        return refused(line,
                       "a cover's lines are seed, ring, clear and kind, and a kind's on, bare, drift, wide and draw");
    }
};

} // namespace

result::Result<Cover> parseCover(std::string_view text, const CoverLimits& limits) {
    Reader reader{.limits = limits, .made = {}};
    bool headed = false;
    std::size_t at = 0;
    while (at <= text.size()) {
        const std::size_t kEnd = std::min(text.find('\n', at), text.size());
        const std::vector<std::string_view> kWords = wordsOf(text.substr(at, kEnd - at));
        at = kEnd + 1;
        ++reader.line;
        if (kWords.empty()) {
            continue;
        }
        RAWFRAME_TRY(headed ? reader.read(kWords) : reader.head(kWords));
        headed = true;
    }
    RAWFRAME_TRY(reader.finished());
    if (reader.made.kinds.empty()) {
        return refused(reader.line, "a cover has a ring and a kind at least");
    }
    for (std::uint32_t ring = 0; ring < reader.made.rings.size(); ++ring) {
        if (std::ranges::none_of(reader.made.kinds, [ring](const Kind& kind) {
                return std::ranges::contains(kind.draws, ring, &Draw::ring);
            })) {
            return refused(reader.line, "no kind is drawn in ring " + std::to_string(ring));
        }
    }
    return std::move(reader.made);
}

std::string writeCover(const Cover& cover) {
    const auto kPut = [](std::string& into, double value) {
        into += ' ';
        into += base::numberText(value);
    };
    std::string made = "cover 1\nseed " + std::to_string(cover.seed) + "\n";
    for (const Ring& ring : cover.rings) {
        made += "ring";
        kPut(made, ring.cell);
        kPut(made, ring.from);
        kPut(made, ring.to);
        made += '\n';
    }
    for (const Clear& clear : cover.clears) {
        made += "clear " + clear.spline;
        kPut(made, clear.meters);
        made += '\n';
    }
    for (const Kind& kind : cover.kinds) {
        made += "kind " + kind.name + "\n";
        for (const Growth& growth : kind.on) {
            made += "on " + growth.layer;
            kPut(made, growth.share);
            kPut(made, growth.least);
            kPut(made, growth.most);
            made += '\n';
        }
        if (kind.bare.has_value()) {
            made += "bare";
            kPut(made, kind.bare->from);
            kPut(made, kind.bare->to);
            made += '\n';
        }
        if (kind.drift.has_value()) {
            made += "drift";
            kPut(made, kind.drift->meters);
            kPut(made, kind.drift->range.from);
            kPut(made, kind.drift->range.to);
            made += '\n';
        }
        if (kind.wide.has_value()) {
            made += "wide";
            kPut(made, kind.wide->from);
            kPut(made, kind.wide->to);
            made += '\n';
        }
        for (const Draw& draw : kind.draws) {
            made += "draw " + std::to_string(draw.ring) + " " + identityText(draw.mesh) + " " +
                    identityText(draw.material) + "\n";
        }
    }
    return made;
}

} // namespace rawframe::cover
