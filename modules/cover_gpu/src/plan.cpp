#include "rawframe/cover_gpu/plan.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <optional>
#include <string_view>

namespace rawframe::cover_gpu {

namespace {

/// The words of a range, a kind, a growth, a block, a square of noise and a
/// cleared piece, as the shader steps over them.
constexpr std::uint32_t kRangeWords = 4;
constexpr std::uint32_t kKindWords = 12;
constexpr std::uint32_t kBlockWords = 12;
constexpr std::uint32_t kNone = 0xFFFFFFFFU;
constexpr std::uint32_t kBare = 1;
constexpr std::uint32_t kDrifts = 2;
constexpr std::uint32_t kWide = 4;
constexpr std::uint32_t kCells = static_cast<std::uint32_t>(cover::kBlock * cover::kBlock);

std::uint32_t wordOf(float value) noexcept {
    return std::bit_cast<std::uint32_t>(value);
}

std::uint32_t wordOf(double value) noexcept {
    return wordOf(static_cast<float>(value));
}

/// The whole number at or below `value`, held as `cover`'s placement holds
/// a cell's.
std::int32_t wholeBelow(double value) noexcept {
    constexpr double kMost = 1 << 30;
    return static_cast<std::int32_t>(std::floor(std::clamp(value, -kMost, kMost)));
}

/// Whether a place is somewhere: three numbers with an end.
bool whole(const std::array<double, 3>& place) noexcept {
    return std::ranges::all_of(place, [](double each) {
        return std::isfinite(each);
    });
}

/// The place among a ground's layers of the one named, or none.
std::uint32_t channelOf(const terrain::Terrain& terrain, std::string_view layer) {
    const auto kFound = std::ranges::find(terrain.layers, layer, &terrain::Layer::name);
    return kFound == terrain.layers.end() ? kNone : static_cast<std::uint32_t>(kFound - terrain.layers.begin());
}

std::optional<Samples> samplesUnder(const GroundAt& ground, const std::array<double, 2>& corner, double side) {
    const terrain::Terrain& terrain = *ground.terrain;
    const auto kAlong = [&](std::size_t axis,
                            std::size_t place,
                            std::uint32_t count) -> std::optional<std::pair<std::uint32_t, std::uint32_t>> {
        const double kFrom = (corner[axis] - ground.position[place]) / terrain.cell;
        const double kTo = (corner[axis] + side - ground.position[place]) / terrain.cell;
        if (kTo <= 0 || kFrom >= count - 1) {
            return std::nullopt;
        }
        return std::pair{static_cast<std::uint32_t>(std::floor(std::max(kFrom, 0.0))),
                         static_cast<std::uint32_t>(std::ceil(std::min(kTo, double(count - 1))))};
    };
    const auto kAcross = kAlong(0, 0, terrain.columns);
    const auto kDown = kAlong(1, 2, terrain.rows);
    if (!kAcross.has_value() || !kDown.has_value()) {
        return std::nullopt;
    }
    return Samples{.left = kAcross->first, .right = kAcross->second, .top = kDown->first, .bottom = kDown->second};
}

/// The holes of the cells the samples lie round: the first cell, how many
/// each way, and a bit a cell.
std::uint32_t writeHoles(const terrain::Terrain& terrain, const Samples& under, std::vector<std::uint32_t>& words) {
    const std::uint32_t kColumns = under.right - under.left;
    const std::uint32_t kRows = under.bottom - under.top;
    std::vector<std::uint32_t> bits(((kColumns * kRows) + 31) / 32, 0);
    for (std::uint32_t at = 0; at < kColumns * kRows; ++at) {
        if (terrain::holeAt(terrain, under.left + (at % kColumns), under.top + (at / kColumns))) {
            bits[at / 32] |= 1U << (at % 32);
        }
    }
    const auto kAt = static_cast<std::uint32_t>(words.size());
    words.insert(words.end(), {under.left, under.top, kColumns, kRows});
    words.insert(words.end(), bits.begin(), bits.end());
    return kAt;
}

/// The pieces of the cleared lines that reach into the block, from its
/// corner, each with the square of how far it clears; how many.
std::uint32_t
writePieces(const Shown& shown, const std::array<double, 2>& corner, double side, std::vector<std::uint32_t>& words) {
    std::uint32_t count = 0;
    for (const cover::Cleared& cleared : shown.lines) {
        const double kReach = cleared.meters;
        const std::vector<std::array<double, 2>>& kPoints = cleared.points;
        for (std::size_t each = 0; each < kPoints.size(); ++each) {
            if (each > 0 && each + 1 == kPoints.size()) {
                break;
            }
            const std::array<double, 2>& from = kPoints[each];
            const std::array<double, 2>& to = kPoints[std::min(each + 1, kPoints.size() - 1)];
            const auto kPast = [&](std::size_t axis) {
                return std::max(from[axis], to[axis]) < corner[axis] - kReach ||
                       std::min(from[axis], to[axis]) > corner[axis] + side + kReach;
            };
            if (kPast(0) || kPast(1)) {
                continue;
            }
            const auto kMeters = static_cast<float>(kReach);
            words.insert(words.end(),
                         {wordOf(from[0] - corner[0]),
                          wordOf(from[1] - corner[1]),
                          wordOf(to[0] - corner[0]),
                          wordOf(to[1] - corner[1]),
                          wordOf(kMeters * kMeters)});
            ++count;
        }
    }
    return count;
}

/// Whether a box between two corners, both from the eye, is further than
/// `margin` past one of the view's planes.
bool hidden(const View& view, const std::array<double, 3>& least, const std::array<double, 3>& most, double margin) {
    for (std::uint32_t plane = 0; plane < view.planeCount; ++plane) {
        const std::array<float, 4>& kPlane = view.planes[plane];
        double furthest = kPlane[3] + margin;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            furthest += kPlane[axis] * (kPlane[axis] > 0 ? most[axis] : least[axis]);
        }
        if (furthest < 0) {
            return true;
        }
    }
    return false;
}

/// A kind as one ring on one ground grows it: its ranges, where the first
/// is, and each growth's channel.
struct Here {
    std::uint32_t firstRange = 0;
    std::uint32_t ranges = 0;
    std::vector<std::uint32_t> channels;
};

/// The room a block's clumps of a kind may take where it fills `share` of
/// the cells: past what chance makes of it but for one time in thousands.
std::uint32_t roomFor(float share) noexcept {
    const double kShare = std::clamp(static_cast<double>(share), 0.0, 1.0);
    const double kMost = (kCells * kShare) + (4 * std::sqrt(kCells * kShare * (1 - kShare))) + 8;
    return std::min(kCells, static_cast<std::uint32_t>(std::ceil(kMost)));
}

/// A block that grows something: how near it is, squared, the room it asks
/// for, and the words that say it.
struct Found {
    double nearest = 0;
    std::uint32_t room = 0;
    std::uint32_t words = 0;
};

struct Planner {
    std::span<const Shown> covers;
    std::span<const GroundAt> grounds;
    const View& view;
    const MaterialPlace& materials;
    BlockGrounds& kept;
    Plan plan;
    /// How near, squared, a block has to be to be taken.
    double cut = std::numeric_limits<double>::infinity();
    std::uint64_t blockWords = 0;
    /// The room each range asks for, and every block's.
    std::vector<std::uint32_t> asked;
    std::vector<Found> found;

    /// Every range of every cover, the nearest rings first, their words
    /// before all others.
    std::vector<std::vector<std::vector<Here>>> ranges() {
        std::vector<std::vector<std::vector<Here>>> all(covers.size());
        std::size_t mostRings = 0;
        for (std::size_t at = 0; at < covers.size(); ++at) {
            all[at].resize(covers[at].cover->rings.size());
            mostRings = std::max(mostRings, all[at].size());
        }
        for (std::uint32_t ring = 0; ring < mostRings; ++ring) {
            for (std::size_t at = 0; at < covers.size(); ++at) {
                if (ring >= all[at].size()) {
                    continue;
                }
                for (const cover::Kind& kind : covers[at].cover->kinds) {
                    Here& here = all[at][ring].emplace_back();
                    here.firstRange = static_cast<std::uint32_t>(plan.ranges.size());
                    for (const cover::Draw& draw : kind.draws) {
                        if (draw.ring == ring) {
                            plan.ranges.push_back({.mesh = draw.mesh, .material = draw.material});
                            ++here.ranges;
                        }
                    }
                }
            }
        }
        plan.words.resize(plan.ranges.size() * kRangeWords);
        asked.resize(plan.ranges.size());
        return all;
    }

    /// The kinds' words of a ring on a ground, and what each grows on.
    std::uint32_t writeKinds(const cover::Cover& cover, std::span<const Here> here) {
        const auto kAt = static_cast<std::uint32_t>(plan.words.size());
        plan.words.resize(kAt + (cover.kinds.size() * kKindWords));
        for (std::size_t each = 0; each < cover.kinds.size(); ++each) {
            const cover::Kind& kind = cover.kinds[each];
            const auto kGrowths = static_cast<std::uint32_t>(plan.words.size());
            for (std::size_t growth = 0; growth < kind.on.size(); ++growth) {
                plan.words.insert(plan.words.end(),
                                  {here[each].channels[growth],
                                   wordOf(kind.on[growth].share),
                                   wordOf(kind.on[growth].least),
                                   wordOf(kind.on[growth].most)});
            }
            const cover::Range kSteep = kind.bare.value_or(cover::Range{});
            const cover::Drift kDrift = kind.drift.value_or(cover::Drift{});
            const cover::Range kWidths = kind.wide.value_or(cover::Range{});
            const std::array<std::uint32_t, 12> kWords = {kGrowths,
                                                          static_cast<std::uint32_t>(kind.on.size()),
                                                          (kind.bare.has_value() ? kBare : 0) |
                                                              (kind.drift.has_value() ? kDrifts : 0) |
                                                              (kind.wide.has_value() ? kWide : 0),
                                                          wordOf(kSteep.from),
                                                          wordOf(kSteep.to),
                                                          wordOf(kDrift.range.from),
                                                          wordOf(kDrift.range.to),
                                                          wordOf(1 / kDrift.meters),
                                                          here[each].firstRange * kRangeWords,
                                                          here[each].ranges,
                                                          wordOf(kWidths.from),
                                                          wordOf(kWidths.to)};
            std::ranges::copy(kWords, plan.words.begin() + kAt + static_cast<std::ptrdiff_t>(each * kKindWords));
        }
        return kAt;
    }

    /// The blocks of a ring of a cover on a ground, as a batch, if any grows
    /// anything in view.
    void ringOn(const Shown& shown, std::uint32_t ring, std::uint32_t groundAt, std::vector<Here>& here) {
        const cover::Cover& cover = *shown.cover;
        const GroundAt& ground = grounds[groundAt];
        // What is nowhere has no block to grow in, and a share that is no
        // number none to grow.
        if (!whole(ground.position) || !(shown.density > 0) || !std::isfinite(shown.density)) {
            return;
        }
        const cover::Ring& kRing = cover.rings[ring];
        bool any = false;
        for (std::size_t kind = 0; kind < cover.kinds.size(); ++kind) {
            here[kind].channels.clear();
            for (const cover::Growth& growth : cover.kinds[kind].on) {
                here[kind].channels.push_back(channelOf(*ground.terrain, growth.layer));
                any = any || (here[kind].ranges > 0 && here[kind].channels.back() != kNone);
            }
        }
        if (!any) {
            return;
        }
        const double kSide = kRing.cell * cover::kBlock;
        const auto kReach = static_cast<std::int32_t>(std::ceil(kRing.to / kRing.cell)) + 1;
        const std::int32_t kColumn = wholeBelow(view.eye[0] / kRing.cell);
        const std::int32_t kRow = wholeBelow(view.eye[2] / kRing.cell);
        double tallest = 0;
        double widest = 1;
        for (const cover::Kind& kind : cover.kinds) {
            widest = std::max(widest, kind.wide.value_or(cover::Range{}).to);
            for (const cover::Growth& growth : kind.on) {
                tallest = std::max(tallest, growth.most);
            }
        }
        std::vector<std::uint32_t> blocks;
        std::vector<float> shares(cover.kinds.size());
        for (std::int32_t top = cover::cornerOf(kRow - kReach); top <= kRow + kReach; top += cover::kBlock) {
            for (std::int32_t left = cover::cornerOf(kColumn - kReach); left <= kColumn + kReach;
                 left += cover::kBlock) {
                const cover::Block kBlock = cover::blockOf(cover, ring, left, top, {});
                const auto kUnder = samplesUnder(ground, kBlock.corner, kSide);
                if (!kUnder.has_value()) {
                    continue;
                }
                // The block from the eye: its nearest is out of the ring's
                // reach, or its furthest still all the ring's before it.
                const BlockGrounds::Block kLies = kept.under(ground, kRing.cell, {left, top}, *kUnder);
                const double kLow = ground.position[1] + (kLies.least / 1000.0);
                const double kHigh = ground.position[1] + (kLies.most / 1000.0);
                const std::array<double, 3> kLeast = {
                    kBlock.corner[0] - view.eye[0], kLow - view.eye[1], kBlock.corner[1] - view.eye[2]};
                const std::array<double, 3> kMost = {
                    kLeast[0] + kSide, kHigh + tallest - view.eye[1], kLeast[2] + kSide};
                double nearest = 0;
                double furthest = 0;
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    const double kOff = std::max({kLeast[axis], -kMost[axis], 0.0});
                    const double kFar = std::max(std::abs(kLeast[axis]), std::abs(kMost[axis]));
                    nearest += kOff * kOff;
                    furthest += kFar * kFar;
                }
                if (nearest > kRing.to * kRing.to ||
                    (ring > 0 && furthest < cover.rings[ring - 1].from * cover.rings[ring - 1].from) ||
                    // The shader keeps a clump as far outside, for leaves
                    // that reach further than its foot.
                    hidden(view, kLeast, kMost, tallest + (widest * kRing.cell))) {
                    continue;
                }
                bool grows = false;
                for (std::size_t kind = 0; kind < cover.kinds.size(); ++kind) {
                    shares[kind] = 0;
                    if (here[kind].ranges == 0) {
                        continue;
                    }
                    for (std::size_t growth = 0; growth < here[kind].channels.size(); ++growth) {
                        const std::uint32_t kLayer = here[kind].channels[growth];
                        const float kMostOf =
                            kLayer < kLies.layers.size() ? static_cast<float>(kLies.layers[kLayer]) / 255 : 0;
                        shares[kind] +=
                            kMostOf * static_cast<float>(cover.kinds[kind].on[growth].share) * shown.density;
                    }
                    grows = grows || shares[kind] > 0;
                }
                if (!grows) {
                    continue;
                }
                std::uint32_t room = 0;
                for (std::size_t kind = 0; kind < cover.kinds.size(); ++kind) {
                    room += shares[kind] > 0 ? roomFor(shares[kind]) * here[kind].ranges : 0;
                }
                const std::size_t kBefore = plan.words.size();
                found.push_back({.nearest = nearest, .room = room});
                if (nearest >= cut) {
                    plan.leftOut += room;
                    continue;
                }
                for (std::size_t kind = 0; kind < cover.kinds.size(); ++kind) {
                    for (std::uint32_t range = 0; shares[kind] > 0 && range < here[kind].ranges; ++range) {
                        asked[here[kind].firstRange + range] += roomFor(shares[kind]);
                    }
                }
                const auto kSquares = static_cast<std::uint32_t>(plan.words.size());
                for (const cover::Square& square : kBlock.squares) {
                    plan.words.insert(plan.words.end(),
                                      {static_cast<std::uint32_t>(square.whole[0]),
                                       static_cast<std::uint32_t>(square.whole[1]),
                                       wordOf(square.inside[0]),
                                       wordOf(square.inside[1])});
                }
                const auto kPieces = static_cast<std::uint32_t>(plan.words.size());
                const std::uint32_t kCleared = writePieces(shown, kBlock.corner, kSide, plan.words);
                const std::uint32_t kHoles = kLies.holed ? writeHoles(*ground.terrain, *kUnder, plan.words) : 0;
                found.back().words = static_cast<std::uint32_t>(plan.words.size() - kBefore) + kBlockWords;
                blockWords += found.back().words;
                if (blockWords > kMostBlockWords) {
                    // Too many: this plan is only counted, for the cut.
                    plan.words.resize(kBefore);
                    continue;
                }
                blocks.insert(blocks.end(),
                              {static_cast<std::uint32_t>(left),
                               static_cast<std::uint32_t>(top),
                               wordOf(view.eye[0] - kBlock.corner[0]),
                               wordOf(view.eye[2] - kBlock.corner[1]),
                               wordOf(kBlock.corner[0] - ground.position[0]),
                               wordOf(kBlock.corner[1] - ground.position[2]),
                               kPieces,
                               kCleared,
                               kHoles,
                               kSquares,
                               0,
                               0});
            }
        }
        if (blocks.empty()) {
            return;
        }
        const std::uint32_t kKinds = writeKinds(cover, here);
        const auto kFirst = static_cast<std::uint32_t>(plan.words.size());
        plan.words.insert(plan.words.end(), blocks.begin(), blocks.end());
        const cover::Ring kBefore = ring > 0 ? cover.rings[ring - 1] : cover::Ring{};
        plan.batches.push_back(
            {.growing = {.what = {cover.seed, ring, static_cast<std::uint32_t>(cover.kinds.size()), kFirst},
                         .where = {kKinds, ground.terrain->columns, ground.terrain->rows, view.planeCount},
                         .ring = {static_cast<float>(kRing.cell),
                                  static_cast<float>(kRing.from),
                                  static_cast<float>(kRing.to),
                                  shown.density},
                         .before = {static_cast<float>(kBefore.from),
                                    static_cast<float>(kBefore.to),
                                    ring > 0 ? 1.0F : 0.0F,
                                    cover::kFade},
                         .ground = {static_cast<float>(ground.terrain->cell),
                                    static_cast<float>(ground.position[1] - view.eye[1]),
                                    0,
                                    0},
                         .planes = view.planes,
                         .eye = view.place(),
                         .blowing = {}},
             .ground = groundAt,
             .blocks = static_cast<std::uint32_t>(blocks.size() / kBlockWords)});
    }

    /// Every ring of every cover on every ground, and each range its room.
    void run() {
        std::vector<std::vector<std::vector<Here>>> all = ranges();
        for (std::size_t at = 0; at < covers.size(); ++at) {
            for (std::uint32_t ring = 0; ring < all[at].size(); ++ring) {
                for (std::uint32_t ground = 0; ground < grounds.size(); ++ground) {
                    ringOn(covers[at], ring, ground, all[at][ring]);
                }
            }
        }
        for (std::size_t at = 0; at < plan.ranges.size(); ++at) {
            Range& range = plan.ranges[at];
            range.first = plan.instances;
            range.room = asked[at];
            plan.instances += range.room;
            const std::array<std::uint32_t, kRangeWords> kWords = {
                range.first,
                range.room,
                static_cast<std::uint32_t>(at),
                wordOf(static_cast<float>(materials ? materials(range.material) : 0))};
            std::ranges::copy(kWords, plan.words.begin() + static_cast<std::ptrdiff_t>(at * kRangeWords));
        }
    }
};

/// How near, squared, a block has to be for all that are to fit in `most`.
double cutFor(std::vector<Found> found, std::uint32_t most) {
    std::ranges::sort(found, {}, &Found::nearest);
    std::uint64_t room = 0;
    std::uint64_t words = 0;
    for (const Found& each : found) {
        room += each.room;
        words += each.words;
        if (room > most || words > kMostBlockWords) {
            return each.nearest;
        }
    }
    return std::numeric_limits<double>::infinity();
}

} // namespace

void BlockGrounds::keep(std::span<const GroundAt> grounds) {
    std::erase_if(sheets_, [grounds](const Sheet& sheet) {
        return std::ranges::none_of(grounds, [&sheet](const GroundAt& each) {
            return each.terrain == sheet.terrain && each.position == sheet.position;
        });
    });
}

BlockGrounds::Block BlockGrounds::under(const GroundAt& ground,
                                        double cell,
                                        const std::array<std::int32_t, 2>& first,
                                        const Samples& samples) {
    // Blocks a side, a power of two: a kilometer of a meter's cells. Where a
    // ring reaches farther, two share a place and each is looked at anew.
    constexpr std::uint32_t kSide = 32;
    const terrain::Terrain& terrain = *ground.terrain;
    const std::size_t kLayers = terrain.weights.empty() ? 0 : terrain.layers.size();
    auto sheet = std::ranges::find_if(sheets_, [&](const Sheet& each) {
        return each.terrain == &terrain && each.cell == cell && each.position == ground.position;
    });
    if (sheet == sheets_.end()) {
        sheets_.push_back({.terrain = &terrain,
                           .position = ground.position,
                           .cell = cell,
                           .places = std::vector<Place>(std::size_t{kSide} * kSide),
                           .layers = std::vector<std::uint8_t>(std::size_t{kSide} * kSide * kLayers)});
        sheet = sheets_.end() - 1;
    }
    const auto kAlong = [](std::int32_t cellAt) {
        return static_cast<std::uint32_t>(cellAt / cover::kBlock) % kSide;
    };
    const std::size_t kAt = (std::size_t{kAlong(first[1])} * kSide) + kAlong(first[0]);
    Place& place = sheet->places[kAt];
    const std::span<std::uint8_t> kMost = std::span{sheet->layers}.subspan(kAt * kLayers, kLayers);
    if (!place.known || place.first != first) {
        place = {.first = first,
                 .known = true,
                 .least = std::numeric_limits<std::int32_t>::max(),
                 .most = std::numeric_limits<std::int32_t>::min()};
        std::ranges::fill(kMost, std::uint8_t{0});
        for (std::uint32_t row = samples.top; row <= samples.bottom; ++row) {
            for (std::uint32_t column = samples.left; column <= samples.right; ++column) {
                const std::size_t kSample = (std::size_t{row} * terrain.columns) + column;
                place.least = std::min(place.least, terrain.heights[kSample]);
                place.most = std::max(place.most, terrain.heights[kSample]);
                for (std::size_t layer = 0; layer < kLayers; ++layer) {
                    kMost[layer] = std::max(kMost[layer], terrain.weights[(kSample * kLayers) + layer]);
                }
                place.holed = place.holed ||
                              (row < samples.bottom && column < samples.right && terrain::holeAt(terrain, column, row));
            }
        }
    }
    return {.least = place.least, .most = place.most, .holed = place.holed, .layers = kMost};
}

Plan planned(std::span<const Shown> covers,
             std::span<const GroundAt> grounds,
             const View& view,
             const MaterialPlace& materials,
             std::uint32_t mostInstances,
             BlockGrounds& kept) {
    if (!whole(view.eye)) {
        return {};
    }
    Planner planner{.covers = covers,
                    .grounds = grounds,
                    .view = view,
                    .materials = materials,
                    .kept = kept,
                    .plan = {},
                    .asked = {},
                    .found = {}};
    planner.run();
    // Where not all fits, the furthest blocks go without, whole: the same
    // ones for as long as the camera stands, and never a clump here and
    // there by which cell was done first.
    if (const double kCut = cutFor(planner.found, mostInstances); kCut < std::numeric_limits<double>::infinity()) {
        Planner nearer{.covers = covers,
                       .grounds = grounds,
                       .view = view,
                       .materials = materials,
                       .kept = kept,
                       .plan = {},
                       .cut = kCut,
                       .asked = {},
                       .found = {}};
        nearer.run();
        return std::move(nearer.plan);
    }
    return std::move(planner.plan);
}

} // namespace rawframe::cover_gpu
