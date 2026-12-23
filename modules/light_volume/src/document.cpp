#include "rawframe/light_volume/document.h"

#include "rawframe/base/number_text.h"
#include "rawframe/light_volume/errors.h"
#include "rawframe/light_volume/volume.h"

#include <algorithm>
#include <charconv>
#include <optional>
#include <span>
#include <utility>

namespace rawframe::light_volume {

namespace {

std::unexpected<result::Error> refused(std::size_t line, std::string_view why) {
    return result::fail(result::ErrorClass::InvalidArgument,
                        kLightVolumeDomain,
                        code(LightVolumeError::BadSource),
                        "light volume line " + std::to_string(line) + ": " + std::string{why});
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

/// A number from `least` to `most`; one that is not finite is in no range.
std::optional<double> within(std::string_view word, double least, double most) {
    double value = 0;
    const auto [kEnd, kError] = std::from_chars(word.data(), word.data() + word.size(), value);
    if (kError != std::errc{} || kEnd != word.data() + word.size() || !(value >= least && value <= most)) {
        return std::nullopt;
    }
    return value;
}

/// A volume as its lines are read, one after another.
struct Reader {
    const Limits& limits;
    Document made;
    std::size_t line = 0;

    using Words = std::span<const std::string_view>;

    result::Status box(Words words) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const auto kHalf = words.size() == 4 ? within(words[1 + axis], 0.1, limits.mostMeters) : std::nullopt;
            if (!kHalf.has_value() || made.half.at(axis) != 0) {
                return refused(line,
                               "a volume has one box, half its sides each from 0.1 to " +
                                   base::numberText(limits.mostMeters) + " meters");
            }
            made.half.at(axis) = *kHalf;
        }
        return {};
    }

    result::Status apart(Words words) {
        const auto kApart = words.size() == 2 ? within(words[1], 0.05, limits.mostMeters) : std::nullopt;
        if (!kApart.has_value() || made.apart != 0) {
            return refused(line, "a volume says once how far apart its places are, from 0.05 meters");
        }
        made.apart = *kApart;
        return {};
    }

    result::Status mesh(Words words) {
        if (made.meshes.size() == limits.mostMeshes) {
            return refused(line, "a volume has at most " + std::to_string(limits.mostMeshes) + " meshes and sheets");
        }
        if ((words.size() != 2 && words.size() != 5 && words.size() != 6) || words[1].size() > limits.mostNameBytes) {
            return refused(line, "a mesh or a sheet is a glTF's path, then three meters, then its turn");
        }
        Standing standing{.mesh = std::string{words[1]}};
        for (std::size_t axis = 0; axis < 3 && words.size() > 2; ++axis) {
            const auto kAt = within(words[2 + axis], -limits.mostMeters, limits.mostMeters);
            if (!kAt.has_value()) {
                return refused(line,
                               "a mesh stands within " + base::numberText(limits.mostMeters) + " meters of the box");
            }
            standing.at.at(axis) = *kAt;
        }
        const auto kTurn = words.size() == 6 ? within(words[5], -360, 360) : std::optional<double>{0};
        if (!kTurn.has_value()) {
            return refused(line, "a mesh's turn is from -360 to 360 degrees");
        }
        standing.turn = *kTurn;
        standing.sheet = words[0] == "sheet";
        made.meshes.push_back(std::move(standing));
        return {};
    }

    result::Status clear(Words words) {
        const auto kShare = words.size() == 3 ? within(words[2], 0, 1) : std::nullopt;
        if (!kShare.has_value() || words[1].size() > limits.mostNameBytes || made.clear.size() == limits.mostClear ||
            std::ranges::contains(made.clear, words[1], &Clear::material)) {
            return refused(line,
                           "a clear material is one's name, named once, and how much light it lets through, to 1; at "
                           "most " +
                               std::to_string(limits.mostClear));
        }
        made.clear.push_back({.material = std::string{words[1]}, .share = *kShare});
        return {};
    }

    result::Status read(Words words) {
        const std::string_view kWord = words[0];
        return kWord == "box"                        ? box(words)
               : kWord == "apart"                    ? apart(words)
               : kWord == "mesh" || kWord == "sheet" ? mesh(words)
               : kWord == "clear"                    ? clear(words)
                                  : refused(line, "a volume's lines are box, apart, mesh, sheet and clear");
    }
};

} // namespace

result::Result<Document> parseDocument(std::string_view text, const Limits& limits) {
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
        if (!headed) {
            if (words.size() != 2 || words[0] != "volume" || words[1] != "1") {
                return refused(reader.line, "a light volume begins `volume 1`");
            }
            headed = true;
            continue;
        }
        RAWFRAME_TRY(reader.read(words));
    }
    const Document& kMade = reader.made;
    if (kMade.half[0] == 0 || kMade.apart == 0 || kMade.meshes.empty()) {
        return refused(reader.line, "a volume has a box, how far apart its places are, and a mesh at least");
    }
    double places = 1;
    for (const std::uint32_t kCount : countsOf(
             {static_cast<float>(kMade.half[0]), static_cast<float>(kMade.half[1]), static_cast<float>(kMade.half[2])},
             static_cast<float>(kMade.apart))) {
        places *= kCount;
    }
    if (places > static_cast<double>(limits.mostPlaces)) {
        return refused(reader.line,
                       "a volume has at most " + std::to_string(limits.mostPlaces) + " places: a smaller box, or " +
                           "places farther apart");
    }
    return std::move(reader.made);
}

} // namespace rawframe::light_volume
