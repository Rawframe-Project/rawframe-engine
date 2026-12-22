#include "rawframe/terrain/terrain.h"

#include "rawframe/base/number_text.h"
#include "rawframe/mesh/errors.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <utility>

namespace rawframe::terrain {

namespace {

std::unexpected<result::Error> refused(std::size_t line, std::string_view why) {
    return result::fail(result::ErrorClass::InvalidArgument,
                        mesh::kMeshDomain,
                        mesh::code(mesh::MeshError::BadSource),
                        "terrain line " + std::to_string(line) + ": " + std::string{why});
}

/// The line's words, split on spaces and tabs, with a comment left out.
std::vector<std::string_view> wordsOf(std::string_view line) {
    if (const std::size_t kComment = line.find('#'); kComment != std::string_view::npos) {
        line = line.substr(0, kComment);
    }
    std::vector<std::string_view> words;
    std::size_t at = 0;
    while (at < line.size()) {
        while (at < line.size() && (line[at] == ' ' || line[at] == '\t' || line[at] == '\r')) {
            ++at;
        }
        const std::size_t kStart = at;
        while (at < line.size() && line[at] != ' ' && line[at] != '\t' && line[at] != '\r') {
            ++at;
        }
        if (at > kStart) {
            words.push_back(line.substr(kStart, at - kStart));
        }
    }
    return words;
}

std::optional<double> numberOf(std::string_view word) {
    double value = 0;
    const auto [kEnd, kError] = std::from_chars(word.data(), word.data() + word.size(), value);
    if (kError != std::errc{} || kEnd != word.data() + word.size() || !std::isfinite(value)) {
        return std::nullopt;
    }
    return value;
}

std::optional<std::uint32_t> countOf(std::string_view word) {
    std::uint32_t value = 0;
    const auto [kEnd, kError] = std::from_chars(word.data(), word.data() + word.size(), value);
    if (kError != std::errc{} || kEnd != word.data() + word.size()) {
        return std::nullopt;
    }
    return value;
}

std::optional<std::uint8_t> digitOf(char each) {
    if (each >= '0' && each <= '9') {
        return static_cast<std::uint8_t>(each - '0');
    }
    if (each >= 'a' && each <= 'f') {
        return static_cast<std::uint8_t>(each - 'a' + 10);
    }
    return std::nullopt;
}

/// A height in meters as written: whole where it is whole, else to the
/// millimeter with no trailing noughts.
std::string metersOf(std::int32_t millimeters) {
    char made[32];
    std::snprintf(made, sizeof made, "%.3f", static_cast<double>(millimeters) / 1000);
    std::string text = made;
    while (text.back() == '0') {
        text.pop_back();
    }
    if (text.back() == '.') {
        text.pop_back();
    }
    return text == "-0" ? "0" : text;
}

/// How far apart two points are that lie `x` and `z` apart: the square root
/// IEEE 754 rounds exactly, not a C library's hypot, whose last bit differs
/// between platforms and would reach the heights.
double across(double x, double z) {
    return std::sqrt((x * x) + (z * z));
}

/// How much of a brush's effect reaches `distance` from its middle: one
/// there, falling smoothly to nought at its edge.
double falloff(double distance, double radius) {
    if (distance >= radius) {
        return 0;
    }
    const double kNear = 1 - ((distance / radius) * (distance / radius));
    return kNear * kNear;
}

enum class Part : std::uint8_t {
    Header,
    Settings,
    Heights,
    /// Between parts, once the heights are whole.
    After,
    Weights,
    Holes
};

constexpr std::array<std::string_view, kSides> kSideNames = {"west", "east", "north", "south"};

/// A sample's or a cell's place in its array.
std::size_t sampleOf(const Terrain& terrain, std::size_t column, std::size_t row) noexcept {
    return (row * terrain.columns) + column;
}

std::size_t cellOf(const Terrain& terrain, std::size_t column, std::size_t row) noexcept {
    return (row * (terrain.columns - 1)) + column;
}

constexpr std::string_view kDigits = "0123456789abcdef";

} // namespace

result::Result<Terrain> parseTerrain(std::string_view text, const TerrainLimits& limits) {
    Terrain made;
    Part part = Part::Header;
    std::size_t line = 0;
    std::size_t row = 0;
    bool celled = false;
    // The layer whose weights are being read; the first never is.
    std::size_t weighted = 0;
    while (!text.empty()) {
        const std::size_t kEnd = text.find('\n');
        const std::string_view kLine = text.substr(0, kEnd);
        text = kEnd == std::string_view::npos ? std::string_view{} : text.substr(kEnd + 1);
        ++line;
        const std::vector<std::string_view> kWords = wordsOf(kLine);
        if (kWords.empty()) {
            continue;
        }
        switch (part) {
        case Part::Header:
            if (kWords.size() != 2 || kWords[0] != "terrain" || kWords[1] != "2") {
                return refused(line, "a terrain begins terrain 2");
            }
            part = Part::Settings;
            break;
        case Part::Settings:
            if (kWords[0] == "grid" && kWords.size() == 3 && made.columns == 0) {
                const auto kColumns = countOf(kWords[1]);
                const auto kRows = countOf(kWords[2]);
                if (!kColumns.has_value() || !kRows.has_value() || *kColumns < 2 || *kRows < 2 ||
                    *kColumns > limits.mostSamples || *kRows > limits.mostSamples) {
                    return refused(line, "a grid is 2 to " + std::to_string(limits.mostSamples) + " samples each way");
                }
                made.columns = *kColumns;
                made.rows = *kRows;
            } else if (kWords[0] == "cell" && kWords.size() == 2 && !celled) {
                const auto kCell = numberOf(kWords[1]);
                if (!kCell.has_value() || *kCell < limits.leastCell || *kCell > limits.mostCell) {
                    return refused(line,
                                   "a cell is " + base::numberText(limits.leastCell) + " to " +
                                       base::numberText(limits.mostCell) + " m");
                }
                made.cell = *kCell;
                celled = true;
            } else if (kWords[0] == "beside" && kWords.size() == 3) {
                const auto kSide = std::ranges::find(kSideNames, kWords[1]);
                if (kSide == kSideNames.end()) {
                    return refused(line, "a side is west, east, north, or south");
                }
                std::string& beside = made.beside[static_cast<std::size_t>(kSide - kSideNames.begin())];
                if (!beside.empty()) {
                    return refused(line, "a side has one terrain beside it");
                }
                beside = std::string{kWords[2]};
            } else if (kWords[0] == "layer" && kWords.size() == 3) {
                if (kWords[1].size() > limits.mostNameBytes) {
                    return refused(line,
                                   "a layer's name is at most " + std::to_string(limits.mostNameBytes) + " bytes");
                }
                if (made.layers.size() == limits.mostLayers) {
                    return refused(line, "a terrain names at most " + std::to_string(limits.mostLayers) + " layers");
                }
                if (std::ranges::contains(made.layers, kWords[1], &Layer::name)) {
                    return refused(line, "two layers are named " + std::string{kWords[1]});
                }
                std::uint64_t material = 0;
                const auto [kDigitsEnd, kDigitsError] =
                    std::from_chars(kWords[2].data(), kWords[2].data() + kWords[2].size(), material, 16);
                if (kWords[2].size() != 16 || kDigitsError != std::errc{} ||
                    kDigitsEnd != kWords[2].data() + kWords[2].size()) {
                    return refused(line, "a layer names its material by sixteen hexadecimal digits");
                }
                made.layers.push_back(Layer{.name = std::string{kWords[1]}, .material = material});
            } else if (kWords[0] == "heights" && kWords.size() == 1 && made.columns != 0) {
                part = Part::Heights;
                made.heights.reserve(static_cast<std::size_t>(made.columns) * made.rows);
            } else {
                return refused(line, "a terrain's settings are grid, cell, beside, and layer lines, then its heights");
            }
            break;
        case Part::Heights:
            if (kWords.size() != made.columns) {
                return refused(line, "a row of heights holds " + std::to_string(made.columns) + " numbers");
            }
            for (const std::string_view kWord : kWords) {
                const auto kMeters = numberOf(kWord);
                const double kMillimeters = kMeters.has_value() ? std::round(*kMeters * 1000) : 0;
                if (!kMeters.has_value() || std::abs(kMillimeters) > limits.mostMillimeters) {
                    return refused(line, "a height is a number of meters within the limits");
                }
                made.heights.push_back(static_cast<std::int32_t>(kMillimeters));
            }
            if (++row == made.rows) {
                part = Part::After;
                row = 0;
                // All of it the first layer's, until another's weights say.
                made.weights.assign(made.heights.size() * made.layers.size(), 0);
                for (std::size_t at = 0; at < made.weights.size(); at += made.layers.size()) {
                    made.weights[at] = 255;
                }
            }
            break;
        case Part::After:
            if (kWords[0] == "weights" && kWords.size() == 2 && made.holes.empty()) {
                const auto kLayer = std::ranges::find(made.layers, kWords[1], &Layer::name);
                const auto kPlace = static_cast<std::size_t>(kLayer - made.layers.begin());
                if (kLayer == made.layers.end() || kPlace <= weighted) {
                    return refused(line, "weights are of a layer after the first, each once and in the layers' order");
                }
                weighted = kPlace;
                part = Part::Weights;
            } else if (kWords[0] == "holes" && kWords.size() == 1 && made.holes.empty()) {
                made.holes.reserve(static_cast<std::size_t>(made.columns - 1) * (made.rows - 1));
                part = Part::Holes;
            } else {
                return refused(line, "after its heights a terrain holds weights, a layer each, then its holes");
            }
            break;
        case Part::Weights:
            if (kWords.size() != 1 || kWords[0].size() != std::size_t{made.columns} * 2) {
                return refused(line,
                               "a row of weights is two hexadecimal digits for each of " +
                                   std::to_string(made.columns) + " samples");
            }
            for (std::size_t column = 0; column < made.columns; ++column) {
                const auto kHigh = digitOf(kWords[0][column * 2]);
                const auto kLow = digitOf(kWords[0][(column * 2) + 1]);
                if (!kHigh.has_value() || !kLow.has_value()) {
                    return refused(line, "a weight is two hexadecimal digits");
                }
                const auto kWeight = static_cast<std::uint8_t>((*kHigh << 4U) | *kLow);
                std::uint8_t* const kSample = &made.weights[sampleOf(made, column, row) * made.layers.size()];
                if (kWeight > kSample[0]) {
                    return refused(line, "a sample's weights are at most ff together");
                }
                kSample[0] = static_cast<std::uint8_t>(kSample[0] - kWeight);
                kSample[weighted] = kWeight;
            }
            if (++row == made.rows) {
                part = Part::After;
                row = 0;
            }
            break;
        case Part::Holes:
            if (kWords.size() != 1 || kWords[0].size() != made.columns - 1) {
                return refused(line,
                               "a row of holes is " + std::to_string(made.columns - 1) +
                                   " digits, 1 for a hole and 0 for ground");
            }
            for (const char kEach : kWords[0]) {
                if (kEach != '0' && kEach != '1') {
                    return refused(line, "a cell is 1 for a hole or 0 for ground");
                }
                made.holes.push_back(kEach == '1' ? 1 : 0);
            }
            if (++row + 1 == made.rows) {
                if (!std::ranges::contains(made.holes, std::uint8_t{0})) {
                    return refused(line, "a terrain's holes leave some ground");
                }
                part = Part::After;
                row = 0;
            }
            break;
        }
    }
    if (part == Part::Header) {
        return refused(line, "a terrain begins terrain 2");
    }
    if (part == Part::Settings || part == Part::Heights) {
        return refused(line, "a terrain holds a grid and every row of its heights");
    }
    if (part != Part::After) {
        return refused(line, "a terrain holds every row of a part it begins");
    }
    // Holes that are none are left out, as they are written.
    if (!std::ranges::contains(made.holes, std::uint8_t{1})) {
        made.holes.clear();
    }
    return made;
}

std::string writeTerrain(const Terrain& terrain) {
    std::string made = "terrain 2\ngrid " + std::to_string(terrain.columns) + " " + std::to_string(terrain.rows) +
                       "\ncell " + base::numberText(terrain.cell) + "\n";
    for (std::size_t side = 0; side < kSides; ++side) {
        if (!terrain.beside[side].empty()) {
            made += "beside " + std::string{kSideNames[side]} + " " + terrain.beside[side] + "\n";
        }
    }
    for (const Layer& kLayer : terrain.layers) {
        char material[17];
        std::snprintf(material, sizeof material, "%016llx", static_cast<unsigned long long>(kLayer.material));
        made += "layer " + kLayer.name + " " + material + "\n";
    }
    made += "heights\n";
    for (std::uint32_t row = 0; row < terrain.rows; ++row) {
        for (std::uint32_t column = 0; column < terrain.columns; ++column) {
            made += (column == 0 ? "" : " ") + metersOf(terrain.heights[(row * terrain.columns) + column]);
        }
        made += "\n";
    }
    // A layer that is nowhere has no part, as its reader takes it.
    const std::size_t kLayers = terrain.layers.size();
    for (std::size_t layer = 1; layer < kLayers; ++layer) {
        std::string rows;
        bool any = false;
        for (std::size_t sample = 0; sample < terrain.heights.size(); ++sample) {
            const std::uint8_t kWeight = terrain.weights[(sample * kLayers) + layer];
            any = any || kWeight != 0;
            rows += kDigits[kWeight >> 4U];
            rows += kDigits[kWeight & 0xFU];
            if ((sample + 1) % terrain.columns == 0) {
                rows += "\n";
            }
        }
        if (any) {
            made += "weights " + terrain.layers[layer].name + "\n" + rows;
        }
    }
    if (!terrain.holes.empty()) {
        made += "holes\n";
        for (std::size_t cell = 0; cell < terrain.holes.size(); ++cell) {
            made += terrain.holes[cell] != 0 ? "1" : "0";
            if ((cell + 1) % (terrain.columns - 1) == 0) {
                made += "\n";
            }
        }
    }
    return made;
}

std::uint8_t strongestLayer(const Terrain& terrain, std::uint32_t column, std::uint32_t row) noexcept {
    const std::size_t kLayers = terrain.layers.size();
    std::size_t strongest = 0;
    unsigned most = 0;
    for (std::size_t layer = 0; layer < kLayers; ++layer) {
        unsigned sum = 0;
        for (const auto& [kDx, kDz] : {std::pair{0U, 0U}, std::pair{1U, 0U}, std::pair{0U, 1U}, std::pair{1U, 1U}}) {
            sum += terrain.weights[(sampleOf(terrain, column + kDx, row + kDz) * kLayers) + layer];
        }
        if (sum > most) {
            most = sum;
            strongest = layer;
        }
    }
    return static_cast<std::uint8_t>(strongest);
}

bool holeAt(const Terrain& terrain, std::uint32_t column, std::uint32_t row) noexcept {
    return !terrain.holes.empty() && terrain.holes[cellOf(terrain, column, row)] != 0;
}

std::size_t raise(Terrain& terrain, const Brush& brush, double meters, const TerrainLimits& limits) {
    std::size_t changed = 0;
    for (std::uint32_t row = 0; row < terrain.rows; ++row) {
        for (std::uint32_t column = 0; column < terrain.columns; ++column) {
            const double kReach =
                falloff(across((column * terrain.cell) - brush.x, (row * terrain.cell) - brush.z), brush.radius);
            std::int32_t& height = terrain.heights[(row * terrain.columns) + column];
            const auto kAfter = static_cast<std::int32_t>(std::clamp<double>(
                height + std::round(meters * 1000 * kReach), -limits.mostMillimeters, limits.mostMillimeters));
            changed += kAfter != height ? 1 : 0;
            height = kAfter;
        }
    }
    return changed;
}

std::size_t smooth(Terrain& terrain, const Brush& brush, double strength) {
    const std::vector<std::int32_t> kBefore = terrain.heights;
    const auto kAt = [&](std::int64_t column, std::int64_t row) {
        return static_cast<double>(
            kBefore[(static_cast<std::size_t>(row) * terrain.columns) + static_cast<std::size_t>(column)]);
    };
    std::size_t changed = 0;
    strength = std::clamp(strength, 0.0, 1.0);
    for (std::uint32_t row = 0; row < terrain.rows; ++row) {
        for (std::uint32_t column = 0; column < terrain.columns; ++column) {
            const double kReach =
                falloff(across((column * terrain.cell) - brush.x, (row * terrain.cell) - brush.z), brush.radius);
            if (kReach == 0) {
                continue;
            }
            double sum = 0;
            double count = 0;
            for (const auto& [kDx, kDz] : {std::pair{-1, 0}, std::pair{1, 0}, std::pair{0, -1}, std::pair{0, 1}}) {
                const std::int64_t kColumn = static_cast<std::int64_t>(column) + kDx;
                const std::int64_t kRow = static_cast<std::int64_t>(row) + kDz;
                if (kColumn >= 0 && kRow >= 0 && kColumn < terrain.columns && kRow < terrain.rows) {
                    sum += kAt(kColumn, kRow);
                    ++count;
                }
            }
            std::int32_t& height = terrain.heights[(row * terrain.columns) + column];
            const auto kAfter =
                static_cast<std::int32_t>(std::round(height + (((sum / count) - height) * strength * kReach)));
            changed += kAfter != height ? 1 : 0;
            height = kAfter;
        }
    }
    return changed;
}

std::size_t paint(Terrain& terrain, const Brush& brush, std::uint8_t layer) {
    const std::size_t kLayers = terrain.layers.size();
    if (layer >= kLayers) {
        return 0;
    }
    std::size_t changed = 0;
    for (std::uint32_t row = 0; row < terrain.rows; ++row) {
        for (std::uint32_t column = 0; column < terrain.columns; ++column) {
            const double kReach =
                falloff(across((column * terrain.cell) - brush.x, (row * terrain.cell) - brush.z), brush.radius);
            const auto kCover = static_cast<unsigned>(std::round(255 * kReach));
            std::uint8_t* const kSample = &terrain.weights[sampleOf(terrain, column, row) * kLayers];
            if (kCover == 0 || kSample[layer] == 255) {
                continue;
            }
            // Each other layer keeps its share of what is not covered,
            // rounded down, and the layer takes the rest: the sum holds.
            unsigned others = 0;
            for (std::size_t each = 0; each < kLayers; ++each) {
                if (each != layer) {
                    kSample[each] = static_cast<std::uint8_t>(kSample[each] * (255 - kCover) / 255);
                    others += kSample[each];
                }
            }
            changed += kSample[layer] != 255 - others ? 1 : 0;
            kSample[layer] = static_cast<std::uint8_t>(255 - others);
        }
    }
    return changed;
}

namespace {

/// The cell `x` `z` lies in and where in it, each from nought to one; none
/// off the grid. The far edges belong to the last cells.
struct InCell {
    std::uint32_t column = 0;
    std::uint32_t row = 0;
    double across = 0;
    double along = 0;
};

std::optional<InCell> cellAround(const Terrain& terrain, double x, double z) noexcept {
    const double kColumns = static_cast<double>(terrain.columns - 1);
    const double kRows = static_cast<double>(terrain.rows - 1);
    const double kU = x / terrain.cell;
    const double kV = z / terrain.cell;
    if (!(kU >= 0 && kU <= kColumns && kV >= 0 && kV <= kRows) || terrain.columns < 2 || terrain.rows < 2) {
        return std::nullopt;
    }
    const auto kColumn = static_cast<std::uint32_t>(std::min(std::floor(kU), kColumns - 1));
    const auto kRow = static_cast<std::uint32_t>(std::min(std::floor(kV), kRows - 1));
    return InCell{.column = kColumn, .row = kRow, .across = kU - kColumn, .along = kV - kRow};
}

} // namespace

std::optional<double> heightAt(const Terrain& terrain, double x, double z) noexcept {
    const std::optional<InCell> kIn = cellAround(terrain, x, z);
    if (!kIn.has_value() || holeAt(terrain, kIn->column, kIn->row)) {
        return std::nullopt;
    }
    const auto kHeight = [&terrain](std::uint32_t column, std::uint32_t row) {
        return terrain.heights[(static_cast<std::size_t>(row) * terrain.columns) + column] / 1000.0;
    };
    // Its samples as they lie: A B along X, C D past them along Z.
    const double kA = kHeight(kIn->column, kIn->row);
    const double kB = kHeight(kIn->column + 1, kIn->row);
    const double kC = kHeight(kIn->column, kIn->row + 1);
    const double kD = kHeight(kIn->column + 1, kIn->row + 1);
    const double kU = kIn->across;
    const double kV = kIn->along;
    if (splitsAcross(kIn->column, kIn->row)) {
        // A D B nearer X, A C D nearer Z.
        return kU >= kV ? kA + (kU * (kB - kA)) + (kV * (kD - kB)) : kA + (kV * (kC - kA)) + (kU * (kD - kC));
    }
    // B A C below the line from B to C, B C D above it.
    if (kU + kV <= 1) {
        return kA + (kU * (kB - kA)) + (kV * (kC - kA));
    }
    return kD + ((1 - kU) * (kC - kD)) + ((1 - kV) * (kB - kD));
}

std::optional<std::uint8_t> layerAt(const Terrain& terrain, double x, double z) noexcept {
    const std::optional<InCell> kIn = cellAround(terrain, x, z);
    if (!kIn.has_value() || holeAt(terrain, kIn->column, kIn->row)) {
        return std::nullopt;
    }
    // Its four samples' shares of the point.
    const double kU = kIn->across;
    const double kV = kIn->along;
    const std::array<double, 4> kShares = {(1 - kU) * (1 - kV), kU * (1 - kV), (1 - kU) * kV, kU * kV};
    const std::size_t kLayers = terrain.layers.size();
    std::size_t strongest = 0;
    double most = 0;
    for (std::size_t layer = 0; layer < kLayers; ++layer) {
        double sum = 0;
        for (std::size_t corner = 0; corner < 4; ++corner) {
            const std::size_t kSample = sampleOf(terrain, kIn->column + (corner % 2), kIn->row + (corner / 2));
            sum += kShares[corner] * terrain.weights[(kSample * kLayers) + layer];
        }
        if (sum > most) {
            most = sum;
            strongest = layer;
        }
    }
    return static_cast<std::uint8_t>(strongest);
}

} // namespace rawframe::terrain
