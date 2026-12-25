#include "rawframe/stand/packed.h"

#include "levels.h"
#include "rawframe/stand/errors.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>

namespace rawframe::stand {

namespace {

constexpr std::uint32_t kMagic = 0x54534652; // RFST
constexpr std::uint32_t kGeneration = 3;
constexpr float kTimes = 4096;
constexpr double kSteps = 65535;
constexpr double kWholeTurn = 65536;

std::unexpected<result::Error> refused(std::string_view why) {
    return result::fail(result::ErrorClass::InvalidArgument, kStandDomain, code(StandError::BadPacked), why);
}

/// Orders `plants`, by their places in the stand, so that each run of
/// `kChunkPlants` of them stands together: the ground they fill is halved
/// across its longer side, again and again, in whole chunks.
void gather(std::span<std::uint32_t> plants, std::span<const Plant> all) {
    if (plants.size() <= kChunkPlants) {
        std::ranges::sort(plants);
        return;
    }
    const auto kWidth = [&](std::size_t axis) {
        const auto [kLeast, kMost] = std::ranges::minmax(plants, {}, [&](std::uint32_t each) {
            return all[each].at.at(axis);
        });
        return all[kMost].at.at(axis) - all[kLeast].at.at(axis);
    };
    const std::size_t kAxis = kWidth(0) >= kWidth(2) ? 0 : 2;
    const std::size_t kChunks = (plants.size() + kChunkPlants - 1) / kChunkPlants;
    const std::size_t kFirst = (kChunks / 2) * kChunkPlants;
    // Those at one place are told apart by which was written first, so the
    // halves are the same whatever finds them.
    std::ranges::nth_element(plants, plants.begin() + static_cast<std::ptrdiff_t>(kFirst), {}, [&](std::uint32_t each) {
        return std::pair{all[each].at.at(kAxis), each};
    });
    gather(plants.first(kFirst), all);
    gather(plants.subspan(kFirst), all);
}

std::uint32_t half(double value, double most) noexcept {
    return static_cast<std::uint32_t>(std::clamp(std::round(value), 0.0, most));
}

/// What `chunk`'s plants fill, and how many of each kind they are.
void bound(Chunk& chunk, std::span<const PackedPlant> plants, std::span<const PackedKind> kinds) {
    chunk.least.fill(std::numeric_limits<float>::max());
    chunk.most.fill(std::numeric_limits<float>::lowest());
    std::map<std::uint32_t, std::uint32_t> counts;
    for (const PackedPlant& plant : plants) {
        const Standing kStanding = standingOf(chunk, plant);
        const PackedKind& kKind = kinds[kStanding.kind];
        const float kWide = kKind.reach * kStanding.wide;
        const std::array<float, 3> kBelow = {kWide, 0, kWide};
        const std::array<float, 3> kAbove = {kWide, kKind.height * kStanding.high, kWide};
        for (std::size_t axis = 0; axis < 3; ++axis) {
            chunk.least.at(axis) = std::min(chunk.least.at(axis), kStanding.at.at(axis) - kBelow.at(axis));
            chunk.most.at(axis) = std::max(chunk.most.at(axis), kStanding.at.at(axis) + kAbove.at(axis));
        }
        ++counts[kStanding.kind];
    }
    chunk.kinds.assign(counts.begin(), counts.end());
}

struct Writer {
    std::vector<std::byte> bytes;

    void put(std::uint32_t value) {
        for (std::uint32_t each = 0; each < 4; ++each) {
            bytes.push_back(static_cast<std::byte>(value >> (each * 8U)));
        }
    }
    void put(std::uint64_t value) {
        put(static_cast<std::uint32_t>(value));
        put(static_cast<std::uint32_t>(value >> 32U));
    }
    void put(float value) {
        put(std::bit_cast<std::uint32_t>(value));
    }
};

struct Reader {
    std::span<const std::byte> bytes;
    bool whole = true;

    std::uint32_t word() {
        if (bytes.size() < 4) {
            whole = false;
            return 0;
        }
        std::uint32_t value = 0;
        for (std::uint32_t each = 0; each < 4; ++each) {
            value |= std::to_integer<std::uint32_t>(bytes[each]) << (each * 8U);
        }
        bytes = bytes.subspan(4);
        return value;
    }
    std::uint64_t identity() {
        const std::uint64_t kLow = word();
        return kLow | (std::uint64_t{word()} << 32U);
    }
    /// A finite number from `least` to `most`, or the bytes are not whole.
    float number(double least, double most) {
        const auto kValue = std::bit_cast<float>(word());
        if (!(static_cast<double>(kValue) >= least && static_cast<double>(kValue) <= most)) {
            whole = false;
            return 0;
        }
        return kValue;
    }
};

} // namespace

Standing standingOf(const Chunk& chunk, const PackedPlant& plant) noexcept {
    const auto& kWords = plant.words;
    const auto kAt = [&chunk](std::size_t axis, std::uint32_t steps) {
        return chunk.origin.at(axis) + (static_cast<float>(steps) * chunk.step);
    };
    return Standing{.kind = kWords[3] >> 24U,
                    .at = {kAt(0, kWords[0] & 0xFFFFU), kAt(1, kWords[0] >> 16U), kAt(2, kWords[1] & 0xFFFFU)},
                    .turn = static_cast<float>(kWords[1] >> 16U) * (6.28318530717958647692F / 65536),
                    .high = static_cast<float>(kWords[2] & 0xFFFFU) / kTimes,
                    .wide = static_cast<float>(kWords[2] >> 16U) / kTimes,
                    .color = kWords[3] & 0xFFFFFFU};
}

std::optional<Shown> shownAt(const PackedKind& kind, float meters) noexcept {
    for (std::uint32_t each = 0; each < kind.levels.size(); ++each) {
        const PackedLevel& kLevel = kind.levels[each];
        if (meters < kLevel.to) {
            const float kLeft = kLevel.to - meters;
            return Shown{.level = each, .share = kLeft < kLevel.margin ? kLeft / kLevel.margin : 1};
        }
    }
    return std::nullopt;
}

const PackedShadow* castAt(const PackedKind& kind, float meters) noexcept {
    for (const PackedShadow& each : kind.shadows) {
        if (meters <= each.to) {
            return &each;
        }
    }
    return kind.shadows.empty() ? nullptr : &kind.shadows.back();
}

std::vector<std::pair<std::uint64_t, std::uint64_t>> drawnBy(const PackedKind& kind) {
    std::vector<std::pair<std::uint64_t, std::uint64_t>> drawn;
    for (const PackedLevel& level : kind.levels) {
        drawn.emplace_back(level.mesh, level.material);
    }
    for (const PackedShadow& shadow : kind.shadows) {
        drawn.emplace_back(shadow.mesh, shadow.material);
    }
    return drawn;
}

Packed packed(const Stand& stand) {
    Packed made;
    for (const Kind& kind : stand.kinds) {
        PackedKind& into = made.kinds.emplace_back();
        into.height = static_cast<float>(kind.height);
        into.reach = static_cast<float>(kind.reach);
        for (const Level& level : kind.levels) {
            into.levels.push_back({.to = static_cast<float>(level.to),
                                   .margin = static_cast<float>(level.margin),
                                   .mesh = level.mesh,
                                   .material = level.material});
        }
        for (const Shadow& shadow : kind.shadows) {
            into.shadows.push_back({.to = static_cast<float>(shadow.to),
                                    .mesh = shadow.mesh,
                                    .material = shadow.material,
                                    .outline = shadow.outline});
        }
        if (kind.solid.has_value()) {
            into.solidRadius = static_cast<float>(kind.solid->radius);
            into.solidHeight = static_cast<float>(kind.solid->height);
        }
    }
    std::vector<std::uint32_t> order(stand.plants.size());
    std::iota(order.begin(), order.end(), 0U);
    gather(order, stand.plants);
    made.plants.resize(order.size());
    for (std::size_t from = 0; from < order.size(); from += kChunkPlants) {
        const std::size_t kEnd = std::min(from + kChunkPlants, order.size());
        std::array<double, 3> least{};
        least.fill(std::numeric_limits<double>::max());
        double widest = 0;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            double most = std::numeric_limits<double>::lowest();
            for (std::size_t each = from; each < kEnd; ++each) {
                const double kAt = stand.plants[order[each]].at.at(axis);
                least.at(axis) = std::min(least.at(axis), kAt);
                most = std::max(most, kAt);
            }
            widest = std::max(widest, most - least.at(axis));
        }
        Chunk& chunk = made.chunks.emplace_back();
        for (std::size_t axis = 0; axis < 3; ++axis) {
            chunk.origin.at(axis) = static_cast<float>(least.at(axis));
        }
        // Never nought, so a chunk of one plant divides by something.
        chunk.step = static_cast<float>(std::max(widest / kSteps, 1.0 / 65536));
        for (std::size_t each = from; each < kEnd; ++each) {
            const Plant& kPlant = stand.plants[order[each]];
            const auto kStepsOf = [&](std::size_t axis) {
                return half((kPlant.at.at(axis) - static_cast<double>(chunk.origin.at(axis))) /
                                static_cast<double>(chunk.step),
                            kSteps);
            };
            const auto kTimesOf = [](double times) {
                return std::max(half(times * static_cast<double>(kTimes), kSteps), 1U);
            };
            const std::uint32_t kTurn = half(kPlant.turn / 360 * kWholeTurn, kWholeTurn) & 0xFFFFU;
            made.plants[each].words = {kStepsOf(0) | (kStepsOf(1) << 16U),
                                       kStepsOf(2) | (kTurn << 16U),
                                       kTimesOf(kPlant.high) | (kTimesOf(kPlant.wide) << 16U),
                                       (kPlant.color & 0xFFFFFFU) | (kPlant.kind << 24U)};
        }
        bound(chunk, std::span{made.plants}.subspan(from, kEnd - from), made.kinds);
    }
    return made;
}

std::vector<std::byte> bytesOf(const Packed& packed) {
    Writer into;
    into.put(kMagic);
    into.put(kGeneration);
    into.put(static_cast<std::uint32_t>(packed.kinds.size()));
    into.put(static_cast<std::uint32_t>(packed.plants.size()));
    for (const PackedKind& kind : packed.kinds) {
        into.put(kind.height);
        into.put(kind.reach);
        into.put(kind.solidRadius);
        into.put(kind.solidHeight);
        into.put(static_cast<std::uint32_t>(kind.levels.size()));
        for (const PackedLevel& level : kind.levels) {
            into.put(level.to);
            into.put(level.margin);
            into.put(level.mesh);
            into.put(level.material);
        }
        into.put(static_cast<std::uint32_t>(kind.shadows.size()));
        for (const PackedShadow& shadow : kind.shadows) {
            into.put(shadow.to);
            into.put(shadow.mesh);
            into.put(shadow.material);
            into.put(shadow.outline ? 1U : 0U);
        }
    }
    for (const Chunk& chunk : packed.chunks) {
        for (const float kEach : chunk.origin) {
            into.put(kEach);
        }
        into.put(chunk.step);
    }
    for (const PackedPlant& plant : packed.plants) {
        for (const std::uint32_t kWord : plant.words) {
            into.put(kWord);
        }
    }
    return std::move(into.bytes);
}

result::Result<Packed> packedFrom(std::span<const std::byte> bytes, const StandLimits& limits) {
    Reader from{.bytes = bytes};
    const std::uint32_t kFound = from.word();
    if (const std::uint32_t kForm = from.word(); kFound != kMagic || kForm != kGeneration) {
        return refused("the bytes are not a cooked stand of this generation");
    }
    const std::uint32_t kKinds = from.word();
    const std::uint32_t kPlants = from.word();
    if (!from.whole || kKinds == 0 || kKinds > limits.mostKinds || kPlants > limits.mostPlants) {
        return refused("a cooked stand has more kinds or plants than a stand may, or no kind");
    }
    Packed made;
    std::size_t levels = 0;
    for (std::uint32_t each = 0; each < kKinds; ++each) {
        PackedKind kind;
        kind.height = from.number(0, limits.mostSize);
        kind.reach = from.number(0, limits.mostSize);
        kind.solidRadius = from.number(0, limits.mostSolidRadius);
        kind.solidHeight = from.number(0, limits.mostSize);
        const std::uint32_t kLevels = from.word();
        if (!from.whole || kLevels == 0 || kLevels > limits.mostLevels ||
            (kind.solidRadius == 0) != (kind.solidHeight == 0)) {
            return refused("a cooked stand's kind is not one a stand can have");
        }
        for (std::uint32_t at = 0; at < kLevels; ++at) {
            PackedLevel level;
            level.to = from.number(0, limits.mostMeters);
            level.margin = from.number(0, limits.mostMeters);
            level.mesh = from.identity();
            level.material = from.identity();
            const auto kBefore = kind.levels.empty() ? std::nullopt : std::optional{kind.levels.back().to};
            if (!from.whole || level.mesh == 0 || level.material == 0 ||
                refusedLevel(level.to, level.margin, kBefore, kind.levels.size() + 1, ++levels, limits).has_value()) {
                return refused("a cooked stand's level is not one a stand can have");
            }
            kind.levels.push_back(level);
        }
        const std::uint32_t kShadows = from.word();
        for (std::uint32_t at = 0; at < kShadows; ++at) {
            PackedShadow shadow;
            shadow.to = from.number(0, limits.mostMeters);
            shadow.mesh = from.identity();
            shadow.material = from.identity();
            const std::uint32_t kOutline = from.word();
            shadow.outline = kOutline == 1;
            if (!from.whole || kShadows > limits.mostShadows || shadow.mesh == 0 || shadow.material == 0 ||
                kOutline > 1 || !(shadow.to > (kind.shadows.empty() ? 0 : kind.shadows.back().to))) {
                return refused("a cooked stand's shadow is not one a stand can have");
            }
            kind.shadows.push_back(shadow);
        }
        made.kinds.push_back(std::move(kind));
    }
    const std::size_t kChunks = (std::size_t{kPlants} + kChunkPlants - 1) / kChunkPlants;
    if (from.bytes.size() != (kChunks * 16) + (std::size_t{kPlants} * 16)) {
        return refused("a cooked stand is not as long as its plants make it");
    }
    made.chunks.resize(kChunks);
    for (Chunk& chunk : made.chunks) {
        for (float& each : chunk.origin) {
            each = from.number(-limits.mostMeters, limits.mostMeters);
        }
        chunk.step = from.number(1.0 / 65536, limits.mostMeters);
    }
    made.plants.resize(kPlants);
    for (PackedPlant& plant : made.plants) {
        for (std::uint32_t& word : plant.words) {
            word = from.word();
        }
        if ((plant.words[3] >> 24U) >= kKinds || (plant.words[2] & 0xFFFFU) == 0 || (plant.words[2] >> 16U) == 0) {
            return refused("a cooked stand's plant is of no kind, or of no size");
        }
    }
    if (!from.whole) {
        return refused("a cooked stand's chunk is not where one can be");
    }
    for (std::size_t each = 0; each < kChunks; ++each) {
        const std::size_t kFrom = each * kChunkPlants;
        bound(made.chunks[each],
              std::span{made.plants}.subspan(kFrom, std::min<std::size_t>(kChunkPlants, kPlants - kFrom)),
              made.kinds);
    }
    return made;
}

} // namespace rawframe::stand
