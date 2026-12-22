#include "rawframe/terrain/ground.h"

#include "rawframe/mesh/errors.h"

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

/// A height, in millimeters, `along` a side and `in` from it, in meters,
/// held to the grid: on the straight lines between the samples there.
double heightFrom(const Terrain& terrain, std::size_t side, double along, double in) {
    const auto kSpan = [&terrain](double at, std::uint32_t samples) {
        const double kIn = std::clamp(at / terrain.cell, 0.0, static_cast<double>(samples - 1));
        const double kFirst = std::min(std::floor(kIn), static_cast<double>(samples - 2));
        return std::pair{static_cast<std::size_t>(kFirst), kIn - kFirst};
    };
    const double kDepth = ((alongZ(side) ? terrain.columns : terrain.rows) - 1) * terrain.cell;
    const double kAcross = far(side) ? kDepth - in : in;
    const auto [kColumn, kU] = kSpan(alongZ(side) ? kAcross : along, terrain.columns);
    const auto [kRow, kV] = kSpan(alongZ(side) ? along : kAcross, terrain.rows);
    const auto kAt = [&terrain](std::size_t column, std::size_t row) {
        return static_cast<double>(terrain.heights[(row * terrain.columns) + column]);
    };
    const double kNear = kAt(kColumn, kRow) + (kU * (kAt(kColumn + 1, kRow) - kAt(kColumn, kRow)));
    const double kNext = kAt(kColumn, kRow + 1) + (kU * (kAt(kColumn + 1, kRow + 1) - kAt(kColumn, kRow + 1)));
    return kNear + (kV * (kNext - kNear));
}

void putU32(std::vector<std::byte>& out, std::uint32_t value) {
    for (std::uint32_t shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<std::byte>((value >> shift) & 0xFFU));
    }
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

result::Result<Ground> join(const Terrain& terrain, const std::array<const Terrain*, kSides>& beside) {
    Ground made{.terrain = terrain, .beyond = {}};
    made.terrain.beside = {};
    for (std::size_t side = 0; side < kSides; ++side) {
        if (beside[side] == nullptr) {
            continue;
        }
        const Terrain& kOther = *beside[side];
        const std::size_t kFacing = side ^ 1U;
        const auto kRefused = [side](const std::string& why) {
            return result::fail(result::ErrorClass::InvalidArgument,
                                mesh::kMeshDomain,
                                code(mesh::MeshError::BadSource),
                                "a terrain's " + std::string{kSideNames[side]} +
                                    " side does not meet the terrain beside it: " + why);
        };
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
        // One of this terrain's cells on; a terrain narrower than that goes
        // on as it slopes.
        const double kWidth = ((alongZ(kFacing) ? kOther.columns : kOther.rows) - 1) * kOther.cell;
        const double kIn = std::min(terrain.cell, kWidth);
        for (std::size_t sample = 0; sample < kSamples; ++sample) {
            const double kAlong = static_cast<double>(sample) * terrain.cell;
            const double kEdge = heightFrom(terrain, side, kAlong, 0);
            const double kOn = kEdge + ((heightFrom(kOther, kFacing, kAlong, kIn) - kEdge) * (terrain.cell / kIn));
            const double kMost = TerrainLimits{}.mostMillimeters;
            made.beyond[side].push_back(static_cast<std::int32_t>(std::round(std::clamp(kOn, -kMost, kMost))));
        }
    }
    return made;
}

result::Result<mesh::Mesh> meshOf(const Ground& ground) {
    const Terrain& kTerrain = ground.terrain;
    mesh::Mesh made;
    const auto kHeight = [&kTerrain](std::uint32_t column, std::uint32_t row) {
        return static_cast<double>(kTerrain.heights[(static_cast<std::size_t>(row) * kTerrain.columns) + column]) /
               1000;
    };
    // The slope at a sample along one axis, from the samples either side of
    // it: past an edge the ground's beyond it, or the edge's own.
    const auto kSlope =
        [&](std::uint32_t at, std::uint32_t samples, Side low, Side high, std::uint32_t across, const auto& height) {
            const std::vector<std::int32_t>& kLow = ground.beyond[static_cast<std::size_t>(low)];
            const std::vector<std::int32_t>& kHigh = ground.beyond[static_cast<std::size_t>(high)];
            const bool kFromLow = at > 0 || !kLow.empty();
            const bool kToHigh = at + 1 < samples || !kHigh.empty();
            const double kBefore = at > 0 ? height(at - 1) : !kLow.empty() ? kLow[across] / 1000.0 : height(at);
            const double kAfter = at + 1 < samples ? height(at + 1)
                                  : !kHigh.empty() ? kHigh[across] / 1000.0
                                                   : height(at);
            return (kAfter - kBefore) / (kTerrain.cell * (kFromLow && kToHigh ? 2 : 1));
        };
    for (std::uint32_t row = 0; row < kTerrain.rows; ++row) {
        for (std::uint32_t column = 0; column < kTerrain.columns; ++column) {
            made.positions.push_back({static_cast<float>(column * kTerrain.cell),
                                      static_cast<float>(kHeight(column, row)),
                                      static_cast<float>(row * kTerrain.cell)});
            const double kAcross = kSlope(column, kTerrain.columns, Side::West, Side::East, row, [&](std::uint32_t at) {
                return kHeight(at, row);
            });
            const double kAlong = kSlope(row, kTerrain.rows, Side::North, Side::South, column, [&](std::uint32_t at) {
                return kHeight(column, at);
            });
            const double kLength = std::sqrt((kAcross * kAcross) + 1 + (kAlong * kAlong));
            made.normals.push_back({static_cast<float>(-kAcross / kLength),
                                    static_cast<float>(1 / kLength),
                                    static_cast<float>(-kAlong / kLength)});
            made.uvs.push_back({static_cast<float>(column) / static_cast<float>(kTerrain.columns - 1),
                                static_cast<float>(row) / static_cast<float>(kTerrain.rows - 1)});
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
            const std::uint32_t kB = kA + 1;
            const std::uint32_t kC = kA + kTerrain.columns;
            const std::uint32_t kD = kC + 1;
            made.indices.insert(made.indices.end(), {kA, kC, kB, kB, kC, kD});
        }
        const auto kCount = static_cast<std::uint32_t>(made.indices.size()) - kFirst;
        if (kCount != 0) {
            made.parts.push_back(
                mesh::Part{.firstIndex = kFirst,
                           .indexCount = kCount,
                           .material = layer < kTerrain.layers.size() ? kTerrain.layers[layer].material : 0});
        }
    }
    RAWFRAME_TRY(mesh::validate(made));
    return made;
}

std::vector<std::byte> encode(const Ground& ground) {
    const Terrain& kTerrain = ground.terrain;
    const std::size_t kLayers = kTerrain.layers.size();
    std::uint8_t holds = kTerrain.holes.empty() ? 0 : kHoles;
    for (std::size_t side = 0; side < kSides; ++side) {
        holds |= static_cast<std::uint8_t>(ground.beyond[side].empty() ? 0U : 1U << side);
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
    for (const std::vector<std::int32_t>& kSide : ground.beyond) {
        for (const std::int32_t kEach : kSide) {
            putU32(out, std::bit_cast<std::uint32_t>(kEach));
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
        return bad("a cooked terrain of a version this engine does not read");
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
        rest += ((kHolds >> side) & 1U) != 0 ? edgeSamples(terrain, side) * 4 : 0;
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
        auto beyond = in.heights(edgeSamples(terrain, side), limits);
        if (!beyond.has_value()) {
            return bad(kTooHigh);
        }
        made.beyond[side] = std::move(*beyond);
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
