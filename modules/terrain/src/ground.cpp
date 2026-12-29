#include "rawframe/terrain/ground.h"

#include "rawframe/mesh/errors.h"
#include "samples.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <optional>
#include <string>
#include <utility>

namespace rawframe::terrain {

namespace {

constexpr std::uint8_t kHoles = 16;
constexpr std::uint8_t kKnown = 31;
constexpr std::size_t kHeaderBytes = 4 + 1 + 1 + (3 * 4) + 8;
/// A layer's bytes beside its name.
constexpr std::size_t kLayerBytes = 8 + 1 + 1;
/// A Facing's one.
constexpr int kFacingOne = 32767;
constexpr std::array<std::string_view, kSides> kSideNames = {"west", "east", "north", "south"};

std::unexpected<result::Error> bad(std::string_view why) {
    return result::fail(result::ErrorClass::InvalidArgument, mesh::kMeshDomain, code(mesh::MeshError::BadMesh), why);
}

/// Whether the side runs along Z, so its samples are the grid's rows.
bool alongZ(std::size_t side) noexcept {
    return side == static_cast<std::size_t>(Side::West) || side == static_cast<std::size_t>(Side::East);
}

/// Whether the side is at the grid's far end.
bool far(std::size_t side) noexcept {
    return side % 2 == 1;
}

std::size_t edgeSamples(const Terrain& terrain, std::size_t side) noexcept {
    return alongZ(side) ? terrain.rows : terrain.columns;
}

/// A height, in millimeters, `x` `z` meters from the terrain's first sample,
/// held to the grid: on the straight lines between the samples there.
double heightOf(const Terrain& terrain, double x, double z) {
    const auto kSpan = [&terrain](double at, std::uint32_t samples) {
        const double kIn = std::clamp(at / terrain.cell, 0.0, static_cast<double>(samples - 1));
        const double kFirst = std::min(std::floor(kIn), static_cast<double>(samples - 2));
        return std::pair{static_cast<std::size_t>(kFirst), kIn - kFirst};
    };
    const auto [kColumn, kU] = kSpan(x, terrain.columns);
    const auto [kRow, kV] = kSpan(z, terrain.rows);
    const auto kAt = [&terrain](std::size_t column, std::size_t row) {
        return static_cast<double>(terrain.heights[(row * terrain.columns) + column]);
    };
    const double kNear = kAt(kColumn, kRow) + (kU * (kAt(kColumn + 1, kRow) - kAt(kColumn, kRow)));
    const double kNext = kAt(kColumn, kRow + 1) + (kU * (kAt(kColumn + 1, kRow + 1) - kAt(kColumn, kRow + 1)));
    return kNear + (kV * (kNext - kNear));
}

/// The meters from the terrain's first sample to its last, along X or Z.
double widthOf(const Terrain& terrain) noexcept {
    return (terrain.columns - 1) * terrain.cell;
}
double depthOf(const Terrain& terrain) noexcept {
    return (terrain.rows - 1) * terrain.cell;
}

/// The same `along` a side and `in` from it, in meters.
double heightFrom(const Terrain& terrain, std::size_t side, double along, double in) {
    const double kAcross = far(side) ? (alongZ(side) ? widthOf(terrain) : depthOf(terrain)) - in : in;
    return alongZ(side) ? heightOf(terrain, kAcross, along) : heightOf(terrain, along, kAcross);
}

/// A ground's unit normal.
using Normal = std::array<double, 3>;

/// The normal of ground rising `x` millimeters a meter along X and `z`
/// along Z.
Normal normalOf(double x, double z) {
    const double kX = x / 1000;
    const double kZ = z / 1000;
    const double kLength = std::sqrt((kX * kX) + 1 + (kZ * kZ));
    return {-kX / kLength, 1 / kLength, -kZ / kLength};
}

/// The terrains that meet round a point, a quarter each, clockwise from the
/// north-west; null where there is none.
using Round = std::array<const Terrain*, 4>;
/// Whether each quarter lies west and north of the point.
constexpr std::array<bool, 4> kWestern = {true, false, false, true};
constexpr std::array<bool, 4> kNorthern = {true, true, false, false};
/// The side each quarter's terrain meets the next one clockwise by, and
/// the next one the other way.
constexpr std::array<Side, 4> kOnward = {Side::East, Side::South, Side::West, Side::North};
constexpr std::array<Side, 4> kBack = {Side::South, Side::West, Side::North, Side::East};

/// The terrains round the point where `terrain` is the `quarter`, as many as
/// are reached from it by the sides that meet there, either way round.
result::Result<Round> roundOf(const Terrain& terrain, std::size_t quarter, const Beside& beside) {
    Round made{};
    made[quarter] = &terrain;
    for (const auto& [kSidesBy, kStep] : {std::pair{&kOnward, std::size_t{1}}, std::pair{&kBack, std::size_t{3}}}) {
        std::size_t at = quarter;
        for (std::size_t steps = 0; steps < 3; ++steps) {
            RAWFRAME_TRY_ASSIGN(const Terrain* const kNext, beside(*made[at], (*kSidesBy)[at]));
            at = (at + kStep) % 4;
            if (kNext == nullptr || made[at] != nullptr) {
                break;
            }
            made[at] = kNext;
        }
    }
    return made;
}

/// Which way the ground faces at a point where terrains meet corner to
/// corner. In the quarters' order throughout, so each of them finds the
/// very same.
Normal normalRound(const Round& round) {
    double reach = 0;
    for (const Terrain* const kEach : round) {
        reach = kEach != nullptr && (reach == 0 || kEach->cell < reach) ? kEach->cell : reach;
    }
    // The mean height `x` `z` from the point, of the quarters `lies` says
    // reach there; none where no terrain does.
    const auto kMean = [&round](double x, double z, const auto& lies) -> std::optional<double> {
        double sum = 0;
        int count = 0;
        for (std::size_t quarter = 0; quarter < round.size(); ++quarter) {
            if (round[quarter] != nullptr && lies(quarter)) {
                const Terrain& kEach = *round[quarter];
                sum += heightOf(
                    kEach, (kWestern[quarter] ? widthOf(kEach) : 0) + x, (kNorthern[quarter] ? depthOf(kEach) : 0) + z);
                ++count;
            }
        }
        return count != 0 ? std::optional{sum / count} : std::nullopt;
    };
    const double kHere = *kMean(0, 0, [](std::size_t) {
        return true;
    });
    const auto kSlope = [&](const std::optional<double>& before, const std::optional<double>& after) {
        const double kRise = after.value_or(kHere) - before.value_or(kHere);
        return kRise / (reach * (before.has_value() && after.has_value() ? 2 : 1));
    };
    const auto kWest = kMean(-reach, 0, [](std::size_t quarter) {
        return kWestern[quarter];
    });
    const auto kEast = kMean(reach, 0, [](std::size_t quarter) {
        return !kWestern[quarter];
    });
    const auto kNorth = kMean(0, -reach, [](std::size_t quarter) {
        return kNorthern[quarter];
    });
    const auto kSouth = kMean(0, reach, [](std::size_t quarter) {
        return !kNorthern[quarter];
    });
    return normalOf(kSlope(kWest, kEast), kSlope(kNorth, kSouth));
}

/// Which way the ground faces `along` the edge between two terrains, not at
/// its ends: `low` west or north of `high`.
Normal normalBetween(const Terrain& low, const Terrain& high, bool edgeAlongZ, double along) {
    const std::size_t kLowSide = static_cast<std::size_t>(edgeAlongZ ? Side::East : Side::South);
    const std::size_t kHighSide = kLowSide ^ 1U;
    const double kReach = std::min(low.cell, high.cell);
    const auto kEdge = [&](double at) {
        return (heightFrom(low, kLowSide, at, 0) + heightFrom(high, kHighSide, at, 0)) / 2;
    };
    const double kAcross =
        (heightFrom(high, kHighSide, along, kReach) - heightFrom(low, kLowSide, along, kReach)) / (2 * kReach);
    const double kAlong = (kEdge(along + kReach) - kEdge(along - kReach)) / (2 * kReach);
    return edgeAlongZ ? normalOf(kAcross, kAlong) : normalOf(kAlong, kAcross);
}

/// The way `side` of `terrain` faces at each of its samples, `other` beside
/// it.
result::Result<std::vector<Facing>>
seamOf(const Terrain& terrain, const Terrain& other, std::size_t side, const Beside& beside) {
    const std::size_t kSamples = edgeSamples(terrain, side);
    const bool kOwn = terrain.cell >= other.cell;
    const std::size_t kCoarse = kOwn ? kSamples : edgeSamples(other, side ^ 1U);
    const double kCell = kOwn ? terrain.cell : other.cell;
    // The quarter this terrain is round the edge's first end and its last.
    constexpr std::array<std::array<std::size_t, 2>, kSides> kQuarters = {{{2, 1}, {3, 0}, {2, 3}, {1, 0}}};
    RAWFRAME_TRY_ASSIGN(const Round kFirst, roundOf(terrain, kQuarters[side][0], beside));
    RAWFRAME_TRY_ASSIGN(const Round kLast, roundOf(terrain, kQuarters[side][1], beside));
    std::vector<Normal> normals;
    normals.reserve(kCoarse);
    normals.push_back(normalRound(kFirst));
    for (std::size_t sample = 1; sample + 1 < kCoarse; ++sample) {
        const double kAlong = static_cast<double>(sample) * kCell;
        normals.push_back(far(side) ? normalBetween(terrain, other, alongZ(side), kAlong)
                                    : normalBetween(other, terrain, alongZ(side), kAlong));
    }
    normals.push_back(normalRound(kLast));
    std::vector<Facing> made;
    made.reserve(kSamples);
    for (std::size_t sample = 0; sample < kSamples; ++sample) {
        const double kAt =
            std::min(static_cast<double>(sample) * terrain.cell / kCell, static_cast<double>(kCoarse - 1));
        // On a coarse sample but for rounding, that sample's own.
        const double kNearest = std::round(kAt);
        const double kHeld = std::abs(kAt - kNearest) < 1e-6 ? kNearest : kAt;
        const auto kBefore = static_cast<std::size_t>(std::min(std::floor(kHeld), static_cast<double>(kCoarse - 2)));
        const double kOn = kHeld - static_cast<double>(kBefore);
        Normal between{};
        double length = 0;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            between[axis] = ((1 - kOn) * normals[kBefore][axis]) + (kOn * normals[kBefore + 1][axis]);
            length += between[axis] * between[axis];
        }
        length = std::sqrt(length);
        // Toward nought, so the two never pass one together.
        made.push_back(Facing{.x = static_cast<std::int16_t>(between[0] / length * kFacingOne),
                              .z = static_cast<std::int16_t>(between[2] / length * kFacingOne)});
    }
    return made;
}

/// Which of the terrain's cells along `side` have a hole of `other`'s, which
/// is beside it, right past them.
std::vector<std::uint8_t> openPast(const Terrain& terrain, const Terrain& other, std::size_t side) {
    std::vector<std::uint8_t> open(edgeSamples(terrain, side) - 1);
    const std::size_t kFacing = side ^ 1U;
    const auto kLast = static_cast<std::uint32_t>(edgeSamples(other, kFacing) - 1);
    const std::uint32_t kAcross = far(kFacing) ? (alongZ(side) ? other.columns : other.rows) - 2 : 0;
    // Two cells that meet in a point alone, but for rounding, are not beside
    // each other.
    constexpr double kPoint = 1e-6;
    for (std::size_t cell = 0; cell < open.size(); ++cell) {
        const double kFrom = static_cast<double>(cell) * terrain.cell / other.cell;
        const double kTo = static_cast<double>(cell + 1) * terrain.cell / other.cell;
        for (auto at = static_cast<std::uint32_t>(kFrom + kPoint); at < kLast && at + kPoint < kTo; ++at) {
            const bool kHole = alongZ(side) ? holeAt(other, kAcross, at) : holeAt(other, at, kAcross);
            open[cell] = kHole ? 1 : open[cell];
        }
    }
    return open;
}

void putU32(std::vector<std::byte>& out, std::uint32_t value) {
    for (std::uint32_t shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<std::byte>((value >> shift) & 0xFFU));
    }
}

void putU16(std::vector<std::byte>& out, std::uint16_t value) {
    out.push_back(static_cast<std::byte>(value & 0xFFU));
    out.push_back(static_cast<std::byte>(value >> 8U));
}

void putU64(std::vector<std::byte>& out, std::uint64_t value) {
    putU32(out, static_cast<std::uint32_t>(value));
    putU32(out, static_cast<std::uint32_t>(value >> 32U));
}

/// Reads a cooked ground's bytes, a caller having seen that they are there.
struct Reader {
    std::span<const std::byte> bytes;
    std::size_t at = 0;

    [[nodiscard]] bool holds(std::size_t count) const noexcept {
        return bytes.size() - at >= count;
    }
    std::uint8_t u8() noexcept {
        return std::to_integer<std::uint8_t>(bytes[at++]);
    }
    std::uint16_t u16() noexcept {
        const std::uint32_t kLow = u8();
        return static_cast<std::uint16_t>(kLow | (std::uint32_t{u8()} << 8U));
    }
    std::uint32_t u32() noexcept {
        std::uint32_t value = 0;
        for (std::uint32_t shift = 0; shift < 32; shift += 8) {
            value |= std::uint32_t{u8()} << shift;
        }
        return value;
    }
    std::uint64_t u64() noexcept {
        const std::uint64_t kLow = u32();
        return kLow | (std::uint64_t{u32()} << 32U);
    }
    /// Heights within the limits, or none.
    std::optional<std::vector<std::int32_t>> heights(std::size_t count, const TerrainLimits& limits) {
        std::vector<std::int32_t> made(count);
        for (std::int32_t& height : made) {
            height = std::bit_cast<std::int32_t>(u32());
            if (height > limits.mostMillimeters || height < -limits.mostMillimeters) {
                return std::nullopt;
            }
        }
        return made;
    }
};

/// Whether `name` is a word a terrain document can write.
bool isName(std::string_view name) noexcept {
    return !name.empty() && std::ranges::none_of(name, [](char each) {
        return each == ' ' || each == '\t' || each == '\r' || each == '\n' || each == '#';
    });
}

} // namespace

result::Result<Ground> join(const Terrain& terrain, const Beside& beside) {
    Ground made{.terrain = terrain, .seams = {}};
    made.terrain.beside = {};
    for (std::size_t side = 0; side < kSides && beside; ++side) {
        RAWFRAME_TRY_ASSIGN(const Terrain* const kBeside, beside(terrain, static_cast<Side>(side)));
        if (kBeside == nullptr) {
            continue;
        }
        const Terrain& kOther = *kBeside;
        const std::size_t kFacing = side ^ 1U;
        const auto kRefused = [side](const std::string& why) {
            return result::fail(result::ErrorClass::InvalidArgument,
                                mesh::kMeshDomain,
                                code(mesh::MeshError::BadSource),
                                "a terrain's " + std::string{kSideNames[side]} +
                                    " side does not meet the terrain beside it: " + why);
        };
        RAWFRAME_TRY_ASSIGN(const Terrain* const kBackAgain, beside(kOther, static_cast<Side>(kFacing)));
        if (kBackAgain == nullptr || *kBackAgain != terrain) {
            return kRefused("that one does not have this one beside its " + std::string{kSideNames[kFacing]} +
                            " side; each names the other");
        }
        const std::size_t kSamples = edgeSamples(terrain, side);
        const std::size_t kOthers = edgeSamples(kOther, kFacing);
        const double kLength = static_cast<double>(kSamples - 1) * terrain.cell;
        const double kOtherLength = static_cast<double>(kOthers - 1) * kOther.cell;
        if (std::abs(kLength - kOtherLength) > 0.0005) {
            return kRefused("it is " + std::to_string(kLength) + " m long and the other " +
                            std::to_string(kOtherLength) + " m");
        }
        const auto kMeets = [&](double along) {
            return std::abs(heightFrom(terrain, side, along, 0) - heightFrom(kOther, kFacing, along, 0)) <= 1;
        };
        for (const auto& [kCount, kCell] : {std::pair{kSamples, terrain.cell}, std::pair{kOthers, kOther.cell}}) {
            for (std::size_t sample = 0; sample < kCount; ++sample) {
                const double kAlong = static_cast<double>(sample) * kCell;
                if (!kMeets(kAlong)) {
                    return kRefused(std::to_string(kAlong) + " m along it is " +
                                    std::to_string(heightFrom(terrain, side, kAlong, 0) / 1000) + " m high, and " +
                                    std::to_string(heightFrom(kOther, kFacing, kAlong, 0) / 1000) + " m there");
                }
            }
        }
        RAWFRAME_TRY_ASSIGN(std::vector<Facing> faces, seamOf(terrain, kOther, side, beside));
        made.seams[side] =
            Seam{.faces = std::move(faces), .open = openPast(terrain, kOther, side), .cell = kOther.cell};
    }
    return made;
}

void addSample(mesh::Shape& into, const Ground& ground, std::uint32_t column, std::uint32_t row) {
    const Terrain& kTerrain = ground.terrain;
    const auto kHeight = [&kTerrain](std::uint32_t at, std::uint32_t along) {
        return static_cast<double>(kTerrain.heights[(static_cast<std::size_t>(along) * kTerrain.columns) + at]) / 1000;
    };
    into.positions.push_back({static_cast<float>(column * kTerrain.cell),
                              static_cast<float>(kHeight(column, row)),
                              static_cast<float>(row * kTerrain.cell)});
    into.uvs.push_back({static_cast<float>(column) / static_cast<float>(kTerrain.columns - 1),
                        static_cast<float>(row) / static_cast<float>(kTerrain.rows - 1)});
    // On a seam it faces the way the seam does.
    const auto kSeam = [&ground](Side side, bool on, std::uint32_t along) -> const Facing* {
        const std::optional<Seam>& kSide = ground.seams[static_cast<std::size_t>(side)];
        return on && kSide.has_value() ? &kSide->faces[along] : nullptr;
    };
    for (const Facing* const kFaces : {kSeam(Side::West, column == 0, row),
                                       kSeam(Side::East, column + 1 == kTerrain.columns, row),
                                       kSeam(Side::North, row == 0, column),
                                       kSeam(Side::South, row + 1 == kTerrain.rows, column)}) {
        if (kFaces != nullptr) {
            const double kX = static_cast<double>(kFaces->x) / kFacingOne;
            const double kZ = static_cast<double>(kFaces->z) / kFacingOne;
            const double kY = std::sqrt(std::max(1 - (kX * kX) - (kZ * kZ), 0.0));
            into.normals.push_back({static_cast<float>(kX), static_cast<float>(kY), static_cast<float>(kZ)});
            return;
        }
    }
    // The slope along one axis, from the samples either side of it, or at an
    // edge the one.
    const auto kSlope = [&kTerrain](std::uint32_t at, std::uint32_t samples, const auto& height) {
        const std::uint32_t kBefore = at > 0 ? at - 1 : at;
        const std::uint32_t kAfter = at + 1 < samples ? at + 1 : at;
        return (height(kAfter) - height(kBefore)) / (kTerrain.cell * (kAfter - kBefore));
    };
    const double kAcross = kSlope(column, kTerrain.columns, [&](std::uint32_t at) {
        return kHeight(at, row);
    });
    const double kAlong = kSlope(row, kTerrain.rows, [&](std::uint32_t at) {
        return kHeight(column, at);
    });
    const double kLength = std::sqrt((kAcross * kAcross) + 1 + (kAlong * kAlong));
    into.normals.push_back({static_cast<float>(-kAcross / kLength),
                            static_cast<float>(1 / kLength),
                            static_cast<float>(-kAlong / kLength)});
}

result::Result<mesh::Mesh> meshOf(const Ground& ground) {
    const Terrain& kTerrain = ground.terrain;
    mesh::Shape made;
    for (std::uint32_t row = 0; row < kTerrain.rows; ++row) {
        for (std::uint32_t column = 0; column < kTerrain.columns; ++column) {
            addSample(made, ground, column, row);
        }
    }
    // Each layer's cells together, facing +Y: counter-clockwise from above.
    std::vector<std::vector<std::uint32_t>> cells(std::max<std::size_t>(kTerrain.layers.size(), 1));
    for (std::uint32_t row = 0; row + 1 < kTerrain.rows; ++row) {
        for (std::uint32_t column = 0; column + 1 < kTerrain.columns; ++column) {
            if (!holeAt(kTerrain, column, row)) {
                cells[strongestLayer(kTerrain, column, row)].push_back((row * kTerrain.columns) + column);
            }
        }
    }
    for (std::size_t layer = 0; layer < cells.size(); ++layer) {
        const auto kFirst = static_cast<std::uint32_t>(made.indices.size());
        for (const std::uint32_t kA : cells[layer]) {
            for (const std::uint32_t kCorner :
                 cellCorners(kA % kTerrain.columns, kA / kTerrain.columns, kTerrain.columns)) {
                made.indices.push_back(kA + kCorner);
            }
        }
        const auto kCount = static_cast<std::uint32_t>(made.indices.size()) - kFirst;
        if (kCount != 0) {
            made.parts.push_back(
                mesh::ShapePart{.firstIndex = kFirst,
                                .indexCount = kCount,
                                .material = layer < kTerrain.layers.size() ? kTerrain.layers[layer].material : 0});
        }
    }
    return mesh::cooked(made);
}

std::vector<std::byte> encode(const Ground& ground) {
    const Terrain& kTerrain = ground.terrain;
    const std::size_t kLayers = kTerrain.layers.size();
    std::uint8_t holds = kTerrain.holes.empty() ? 0 : kHoles;
    for (std::size_t side = 0; side < kSides; ++side) {
        holds |= static_cast<std::uint8_t>(ground.seams[side].has_value() ? 1U << side : 0U);
    }
    std::vector<std::byte> out;
    for (const char kCharacter : kGroundSignature) {
        out.push_back(static_cast<std::byte>(kCharacter));
    }
    out.push_back(std::byte{kGroundVersion});
    out.push_back(std::byte{holds});
    putU32(out, kTerrain.columns);
    putU32(out, kTerrain.rows);
    putU32(out, static_cast<std::uint32_t>(kLayers));
    putU64(out, std::bit_cast<std::uint64_t>(kTerrain.cell));
    std::vector<std::size_t> weighted;
    for (std::size_t layer = 0; layer < kLayers; ++layer) {
        const Layer& kLayer = kTerrain.layers[layer];
        bool any = false;
        for (std::size_t at = layer; layer != 0 && !any && at < kTerrain.weights.size(); at += kLayers) {
            any = kTerrain.weights[at] != 0;
        }
        if (any) {
            weighted.push_back(layer);
        }
        putU64(out, kLayer.material);
        out.push_back(static_cast<std::byte>(kLayer.name.size()));
        for (const char kCharacter : kLayer.name) {
            out.push_back(static_cast<std::byte>(kCharacter));
        }
        out.push_back(std::byte{any ? std::uint8_t{1} : std::uint8_t{0}});
    }
    for (const std::int32_t kEach : kTerrain.heights) {
        putU32(out, std::bit_cast<std::uint32_t>(kEach));
    }
    for (const std::size_t kLayer : weighted) {
        for (std::size_t at = kLayer; at < kTerrain.weights.size(); at += kLayers) {
            out.push_back(std::byte{kTerrain.weights[at]});
        }
    }
    for (const std::uint8_t kEach : kTerrain.holes) {
        out.push_back(std::byte{kEach});
    }
    for (const std::optional<Seam>& kSide : ground.seams) {
        if (!kSide.has_value()) {
            continue;
        }
        putU64(out, std::bit_cast<std::uint64_t>(kSide->cell));
        for (const Facing& kEach : kSide->faces) {
            putU16(out, static_cast<std::uint16_t>(kEach.x));
            putU16(out, static_cast<std::uint16_t>(kEach.z));
        }
        for (const std::uint8_t kEach : kSide->open) {
            out.push_back(std::byte{kEach});
        }
    }
    return out;
}

result::Result<Ground> decode(std::span<const std::byte> bytes, const TerrainLimits& limits) {
    if (bytes.size() < kHeaderBytes ||
        std::memcmp(bytes.data(), kGroundSignature.data(), kGroundSignature.size()) != 0) {
        return bad("not a cooked terrain");
    }
    Reader in{.bytes = bytes, .at = kGroundSignature.size()};
    if (in.u8() != kGroundVersion) {
        return bad("a cooked terrain of another version than this engine reads: cook its source again");
    }
    const std::uint8_t kHolds = in.u8();
    if ((kHolds & ~kKnown) != 0) {
        return bad("a cooked terrain holding what this engine does not know");
    }
    Ground made;
    Terrain& terrain = made.terrain;
    terrain.columns = in.u32();
    terrain.rows = in.u32();
    const std::size_t kLayers = in.u32();
    terrain.cell = std::bit_cast<double>(in.u64());
    if (terrain.columns < 2 || terrain.rows < 2 || terrain.columns > limits.mostSamples ||
        terrain.rows > limits.mostSamples || kLayers > limits.mostLayers) {
        return bad("a cooked terrain's grid and layers are within the limits");
    }
    if (!(terrain.cell >= limits.leastCell && terrain.cell <= limits.mostCell)) {
        return bad("a cooked terrain's cell is within the limits");
    }
    std::vector<std::size_t> weighted;
    for (std::size_t layer = 0; layer < kLayers; ++layer) {
        if (!in.holds(kLayerBytes)) {
            return bad("a cooked terrain is not as long as its counts say");
        }
        Layer each{.name = {}, .material = in.u64()};
        const std::size_t kName = in.u8();
        if (kName > limits.mostNameBytes || !in.holds(kName + 1)) {
            return bad("a cooked terrain's layer has a name within the limits");
        }
        each.name.assign(reinterpret_cast<const char*>(bytes.data()) + in.at, kName);
        in.at += kName;
        if (!isName(each.name) || std::ranges::contains(terrain.layers, each.name, &Layer::name)) {
            return bad("a cooked terrain's layers are distinct words");
        }
        const std::uint8_t kWeighted = in.u8();
        if (kWeighted > 1 || (layer == 0 && kWeighted != 0)) {
            return bad("a cooked terrain's layer has weights or none, and the first none");
        }
        if (kWeighted != 0) {
            weighted.push_back(layer);
        }
        terrain.layers.push_back(std::move(each));
    }
    // Within the limits, none of this can overflow a 64-bit size.
    const std::size_t kSamples = std::size_t{terrain.columns} * terrain.rows;
    const std::size_t kCells = std::size_t{terrain.columns - 1} * (terrain.rows - 1);
    std::size_t rest = (kSamples * 4) + (weighted.size() * kSamples) + ((kHolds & kHoles) != 0 ? kCells : 0);
    for (std::size_t side = 0; side < kSides; ++side) {
        rest += ((kHolds >> side) & 1U) != 0 ? 8 + (edgeSamples(terrain, side) * 5) - 1 : 0;
    }
    if (bytes.size() - in.at != rest) {
        return bad("a cooked terrain is not as long as its counts say");
    }
    constexpr std::string_view kTooHigh = "a cooked terrain's heights are within the limits";
    auto heights = in.heights(kSamples, limits);
    if (!heights.has_value()) {
        return bad(kTooHigh);
    }
    terrain.heights = std::move(*heights);
    terrain.weights.assign(kSamples * kLayers, 0);
    for (std::size_t at = 0; at < terrain.weights.size(); at += kLayers) {
        terrain.weights[at] = 255;
    }
    for (const std::size_t kLayer : weighted) {
        bool any = false;
        for (std::size_t at = 0; at < terrain.weights.size(); at += kLayers) {
            const std::uint8_t kWeight = in.u8();
            if (kWeight > terrain.weights[at]) {
                return bad("a cooked terrain's weights at a sample are at most 255 together");
            }
            terrain.weights[at] = static_cast<std::uint8_t>(terrain.weights[at] - kWeight);
            terrain.weights[at + kLayer] = kWeight;
            any = any || kWeight != 0;
        }
        if (!any) {
            return bad("a cooked terrain's weighted layer is somewhere");
        }
    }
    if ((kHolds & kHoles) != 0) {
        terrain.holes.resize(kCells);
        std::size_t holes = 0;
        for (std::uint8_t& hole : terrain.holes) {
            hole = in.u8();
            if (hole > 1) {
                return bad("a cooked terrain's cell is a hole or ground");
            }
            holes += hole;
        }
        if (holes == 0 || holes == kCells) {
            return bad("a cooked terrain's holes are some of its cells");
        }
    }
    for (std::size_t side = 0; side < kSides; ++side) {
        if (((kHolds >> side) & 1U) == 0) {
            continue;
        }
        const std::size_t kEdge = edgeSamples(terrain, side);
        Seam& seam = made.seams[side].emplace();
        seam.cell = std::bit_cast<double>(in.u64());
        if (!(seam.cell >= limits.leastCell && seam.cell <= limits.mostCell)) {
            return bad("the cell beside a cooked terrain is within the limits");
        }
        for (std::size_t sample = 0; sample < kEdge; ++sample) {
            Facing each;
            each.x = static_cast<std::int16_t>(in.u16());
            each.z = static_cast<std::int16_t>(in.u16());
            const std::int64_t kX = each.x;
            const std::int64_t kZ = each.z;
            if ((kX * kX) + (kZ * kZ) > std::int64_t{kFacingOne} * kFacingOne) {
                return bad("a cooked terrain's edge faces a way there is");
            }
            seam.faces.push_back(each);
        }
        for (std::size_t cell = 0; cell + 1 < kEdge; ++cell) {
            seam.open.push_back(in.u8());
            if (seam.open.back() > 1) {
                return bad("past a cooked terrain's edge is a hole or ground");
            }
        }
    }
    return made;
}

result::Result<mesh::Mesh> meshIn(std::string_view representation, std::span<const std::byte> bytes) {
    if (representation == mesh::kMeshRepresentation) {
        return mesh::decode(bytes);
    }
    if (representation == kGroundRepresentation) {
        RAWFRAME_TRY_ASSIGN(const Ground kGround, decode(bytes));
        return meshOf(kGround);
    }
    return bad("a mesh in a representation this engine does not read");
}

} // namespace rawframe::terrain
