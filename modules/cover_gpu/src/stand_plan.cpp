#include "rawframe/cover_gpu/stand_plan.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <optional>

namespace rawframe::cover_gpu {

namespace {

/// The words of a range, as the shader steps over them.
constexpr std::uint32_t kRangeWords = 3;
/// In the word of how many levels a kind has: its shadow is an outline.
constexpr std::uint32_t kOutline = 0x80000000;

/// How far the device's distance of a plant may be from the one here, in
/// meters: each is worked out in floats, some kilometers from the eye.
constexpr double kSlack = 0.01;

std::uint32_t wordOf(float value) noexcept {
    return std::bit_cast<std::uint32_t>(value);
}

std::uint32_t wordOf(double value) noexcept {
    return wordOf(static_cast<float>(value));
}

/// A level of a kind as a view draws it: between which distances a plant is
/// drawn as nothing else, and, on either side, where it shares it with the
/// level before or the next; and its places among the ranges, the plants it
/// has whole and, after them, those it shares.
struct Drawn {
    double from = 0;
    double whole = 0;
    double until = 0;
    double to = 0;
    std::uint32_t range = 0;
};

/// A chunk as an eye has it, whichever way it looks: how near and how far its
/// plants may be, and the box they fill, relative to the eye.
struct Near {
    std::uint32_t stand = 0;
    std::uint32_t chunk = 0;
    double from = 0;
    double to = 0;
    std::array<double, 3> middle{};
    std::array<double, 3> half{};
};

/// How many times as large `view` shows a thing: one that says nothing it
/// could be is as any other.
float largerOf(const StandView& view) noexcept {
    return view.larger > 0 && std::isfinite(view.larger) ? view.larger : 1;
}

/// How many times further the lines of `view` take a level of `kind` but the last:
/// never so far that the last one has no room left to go in.
float finerOf(const stand::PackedKind& kind, const StandView& view) noexcept {
    const std::size_t kCount = kind.levels.size();
    if (kCount < 2 || !(view.finer > 0) || !std::isfinite(view.finer)) {
        return 1;
    }
    const stand::PackedLevel& last = kind.levels[kCount - 1];
    return std::min(view.finer, std::max((last.to - last.margin) / kind.levels[kCount - 2].to, 1.0F));
}

/// Whether any of a chunk may be in `view`.
bool sees(const View& view, const Near& near) noexcept {
    return std::ranges::all_of(std::span{view.planes}.first(view.planeCount), [&](const std::array<float, 4>& plane) {
        double inside = static_cast<double>(plane[3]) + kSlack;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const auto kAlong = static_cast<double>(plane[axis]);
            inside += (kAlong * near.middle[axis]) + (std::abs(kAlong) * near.half[axis]);
        }
        return inside >= 0;
    });
}

struct Planner {
    std::span<const StandAt> stands;
    StandPlan plan;
    /// By range, the plants that may be written in it.
    std::vector<std::uint32_t> asked;
    /// By stand and kind, the levels of the view at hand, and the kinds'
    /// place among the words.
    std::vector<std::vector<std::vector<Drawn>>> drawn;
    std::vector<std::uint32_t> kinds;
    /// As far as the view at hand draws any plant, and any view does.
    double reach = 0;
    double farthest = 0;
    /// The chunks any view may draw a plant of from `eye`, as the stands have
    /// them: a view and its shadows have one eye, and a World any number of
    /// chunks.
    std::optional<std::array<double, 3>> eye;
    std::vector<Near> about;
    /// Those of them in the view at hand, nearest first.
    std::vector<const Near*> seen;

    std::uint32_t rangeFor(std::uint32_t view, const stand::PackedLevel& level, bool shared) {
        plan.ranges.push_back({.view = view, .mesh = level.mesh, .material = level.material, .shared = shared});
        asked.push_back(0);
        return static_cast<std::uint32_t>(plan.ranges.size() - 1);
    }

    /// The kinds of every stand as `view` draws them, among the words: each
    /// its height, its reach and its levels, then where each kind is.
    void writeKinds(std::uint32_t view, const StandView& given) {
        drawn.assign(stands.size(), {});
        kinds.assign(stands.size(), 0);
        reach = 0;
        for (std::size_t at = 0; at < stands.size(); ++at) {
            std::vector<std::uint32_t> places;
            for (const stand::PackedKind& kind : stands[at].stand->kinds) {
                std::vector<Drawn>& levels = drawn[at].emplace_back();
                places.push_back(static_cast<std::uint32_t>(plan.words.size()));
                plan.words.insert(plan.words.end(), {wordOf(kind.height), wordOf(kind.reach), 0});
                const std::size_t kCount = plan.words.size() - 1;
                bool outline = false;
                const auto kAdd = [&](const stand::PackedLevel& level, float to, float margin) {
                    reach = std::max(reach, static_cast<double>(to));
                    const Drawn kBefore = levels.empty() ? Drawn{} : levels.back();
                    levels.push_back({.from = kBefore.until,
                                      .whole = kBefore.to,
                                      .until = static_cast<double>(to - margin),
                                      .to = static_cast<double>(to),
                                      .range = rangeFor(view, level, false)});
                    plan.words.insert(plan.words.end(), {wordOf(to), wordOf(margin), levels.back().range});
                };
                if (given.shadow) {
                    // A plant far off may shade what is near, so the map says
                    // which shape, and the last one how far a plant casts.
                    if (const stand::PackedShadow* const kCast = stand::castAt(kind, given.falls); kCast != nullptr) {
                        kAdd({.mesh = kCast->mesh, .material = kCast->material}, kind.shadows.back().to, 0);
                        // Under a light straight above no way is square to it.
                        outline = kCast->outline && std::hypot(given.toLight[0], given.toLight[2]) > 1e-4F;
                    }
                } else {
                    for (const stand::PackedLevel& level : kindIn(kind, given).levels) {
                        kAdd(level, level.to, level.margin);
                        rangeFor(view, level, true);
                    }
                }
                plan.words[kCount] = static_cast<std::uint32_t>(levels.size()) | (outline ? kOutline : 0);
            }
            kinds[at] = static_cast<std::uint32_t>(plan.words.size());
            plan.words.insert(plan.words.end(), places.begin(), places.end());
        }
    }

    void measureFrom(const std::array<double, 3>& from) {
        if (eye == from) {
            return;
        }
        eye = from;
        about.clear();
        for (std::uint32_t at = 0; at < stands.size(); ++at) {
            const StandAt& stand = stands[at];
            for (std::uint32_t each = 0; each < stand.stand->chunks.size(); ++each) {
                const stand::Chunk& chunk = stand.stand->chunks[each];
                Near near{.stand = at, .chunk = each};
                double least = 0;
                double most = 0;
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    const double kApart = stand.position[axis] - from[axis];
                    const double kLeast = static_cast<double>(chunk.least[axis]) + kApart;
                    const double kMost = static_cast<double>(chunk.most[axis]) + kApart;
                    const double kNear = std::max({kLeast, -kMost, 0.0});
                    const double kFar = std::max(std::abs(kLeast), std::abs(kMost));
                    least += kNear * kNear;
                    most += kFar * kFar;
                    near.middle[axis] = (kLeast + kMost) / 2;
                    near.half[axis] = (kMost - kLeast) / 2;
                }
                near.from = std::sqrt(least) - kSlack;
                near.to = std::sqrt(most) + kSlack;
                if (near.from < farthest) {
                    about.push_back(near);
                }
            }
        }
    }

    void view(std::uint32_t at, const StandView& given, std::uint32_t mostInstances) {
        writeKinds(at, given);
        // Where an outline's flat side looks: about the vertical, from +Z to +X.
        const float kTurn = std::atan2(given.toLight[0], given.toLight[2]);
        measureFrom(given.view.eye);
        std::vector<std::vector<std::uint32_t>> listed(stands.size());
        bool full = false;
        seen.clear();
        for (const Near& near : about) {
            if (near.from < reach && sees(given.view, near)) {
                seen.push_back(&near);
            }
        }
        // Sorted once the most are out: one in ten of those in reach is seen.
        std::ranges::stable_sort(seen, {}, [](const Near* near) {
            return near->from;
        });
        for (const Near* const kSeen : seen) {
            const Near& near = *kSeen;
            const stand::Packed& packed = *stands[near.stand].stand;
            const stand::Chunk& chunk = packed.chunks[near.chunk];
            const auto kLevels = [&](auto&& each) {
                for (const auto& [kKind, kCount] : chunk.kinds) {
                    for (const Drawn& level : drawn[near.stand][kKind]) {
                        if (near.from < level.until && near.to >= level.whole) {
                            each(level.range, kCount);
                        }
                        const auto kWithin = [&near](double from, double to) {
                            return from < to && near.from < to && near.to >= from;
                        };
                        if (kWithin(level.from, level.whole) || kWithin(level.until, level.to)) {
                            each(level.range + 1, kCount);
                        }
                    }
                }
            };
            std::uint32_t room = 0;
            kLevels([&room](std::uint32_t, std::uint32_t count) {
                room += count;
            });
            if (room == 0) {
                continue;
            }
            // Past the first chunk that finds no room none is taken, so
            // what is missing is the farthest and not here and there.
            full = full || room > mostInstances - plan.instances;
            const std::uint32_t kFirst = near.chunk * stand::kChunkPlants;
            const auto kPlants =
                static_cast<std::uint32_t>(std::min<std::size_t>(stand::kChunkPlants, packed.plants.size() - kFirst));
            if (full) {
                plan.leftOut += std::min(kPlants, std::numeric_limits<std::uint32_t>::max() - plan.leftOut);
                continue;
            }
            plan.instances += room;
            kLevels([this](std::uint32_t range, std::uint32_t count) {
                asked[range] += count;
            });
            const auto kFromEye = [&](std::size_t axis) {
                return static_cast<double>(chunk.origin[axis]) +
                       (stands[near.stand].position[axis] - given.view.eye[axis]);
            };
            listed[near.stand].insert(
                listed[near.stand].end(),
                {wordOf(kFromEye(0)), wordOf(kFromEye(1)), wordOf(kFromEye(2)), wordOf(chunk.step), kFirst, kPlants});
        }
        constexpr std::uint32_t kChunkWords = 6;
        for (std::uint32_t stand = 0; stand < stands.size(); ++stand) {
            if (listed[stand].empty()) {
                continue;
            }
            const auto kFirst = static_cast<std::uint32_t>(plan.words.size());
            plan.words.insert(plan.words.end(), listed[stand].begin(), listed[stand].end());
            plan.batches.push_back({.choosing = {.what = {kFirst, kinds[stand], given.view.planeCount, 0},
                                                 .where = {0, 0, 0, wordOf(kTurn)},
                                                 .planes = given.view.planes,
                                                 .eye = given.view.place(),
                                                 .blowing = {},
                                                 .toMap = {}},
                                    .view = at,
                                    .stand = stand,
                                    .chunks = static_cast<std::uint32_t>(listed[stand].size() / kChunkWords)});
        }
    }
};

} // namespace

stand::PackedKind kindIn(const stand::PackedKind& kind, const StandView& view) {
    stand::PackedKind seen = kind;
    const float kLarger = largerOf(view);
    const float kFiner = finerOf(kind, view);
    for (std::size_t each = 0; each < seen.levels.size(); ++each) {
        const float kTimes = each + 1 < seen.levels.size() ? kLarger * kFiner : kLarger;
        seen.levels[each].to *= kTimes;
        seen.levels[each].margin *= kTimes;
    }
    return seen;
}

StandPlan standsPlanned(std::span<const StandAt> stands,
                        std::span<const StandView> views,
                        const MaterialPlace& materials,
                        std::uint32_t mostInstances) {
    Planner planner{
        .stands = stands, .plan = {}, .asked = {}, .drawn = {}, .kinds = {}, .eye = {}, .about = {}, .seen = {}};
    for (const StandAt& stand : stands) {
        for (const stand::PackedKind& kind : stand.stand->kinds) {
            for (const StandView& view : views) {
                for (const stand::PackedLevel& level : kind.levels) {
                    planner.farthest = std::max(planner.farthest, static_cast<double>(level.to * largerOf(view)));
                }
            }
            if (!kind.shadows.empty()) {
                planner.farthest = std::max(planner.farthest, static_cast<double>(kind.shadows.back().to));
            }
        }
    }
    for (std::uint32_t at = 0; at < views.size(); ++at) {
        planner.view(at, views[at], mostInstances);
    }
    StandPlan& plan = planner.plan;
    const auto kRanges = static_cast<std::uint32_t>(plan.words.size());
    std::uint32_t first = 0;
    for (std::size_t at = 0; at < plan.ranges.size(); ++at) {
        StandRange& range = plan.ranges[at];
        range.first = first;
        range.room = planner.asked[at];
        first += range.room;
        const std::array<std::uint32_t, kRangeWords> kWords = {
            range.first, range.room, wordOf(static_cast<float>(materials ? materials(range.material) : 0))};
        plan.words.insert(plan.words.end(), kWords.begin(), kWords.end());
    }
    for (StandBatch& batch : plan.batches) {
        batch.choosing.where[0] = kRanges;
    }
    return std::move(plan);
}

} // namespace rawframe::cover_gpu
