// A terrain cooked: written and read back as it was, byte for byte; two
// grounds side by side held to one edge and lit across it as one; made into
// a mesh facing up with its holes open; and bytes that are no ground
// refused.

#include "rawframe/mesh/errors.h"
#include "rawframe/terrain/ground.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace rawframe;
using namespace rawframe::terrain;

namespace {

constexpr std::string_view kSlope = "terrain 2\ngrid 4 3\ncell 2\n"
                                    "layer grass 0000000000000011\nlayer rock 0000000000000022\n"
                                    "heights\n0 0 0.5 1\n0 0.25 1 1.5\n0 0.5 1.5 2.125\n"
                                    "weights rock\n00004080\n0000c0ff\n0000c0ff\n"
                                    "holes\n100\n000\n";
constexpr std::string_view kFlat = "terrain 2\ngrid 3 3\nheights\n0 0 0\n0 0 0\n0 0 0\n";

Terrain read(std::string_view text) {
    auto made = parseTerrain(text);
    RAWFRAME_EXPECT(made.has_value());
    return made.has_value() ? *made : Terrain{};
}

Ground grounded(std::string_view text) {
    auto made = join(read(text), {});
    RAWFRAME_EXPECT(made.has_value());
    return made.has_value() ? *made : Ground{};
}

} // namespace

RAWFRAME_TEST(ATerrainsMeshFacesUpAPartALayer) {
    const auto kMesh = meshOf(grounded(kSlope));
    RAWFRAME_EXPECT(kMesh.has_value());
    if (!kMesh.has_value()) {
        return;
    }
    RAWFRAME_EXPECT(kMesh->positions.size() == 12 && kMesh->indices.size() == 5 * 6);
    RAWFRAME_EXPECT(kMesh->parts.size() == 2 && kMesh->parts[0].material == 0x11 && kMesh->parts[1].material == 0x22);
    RAWFRAME_EXPECT(kMesh->parts[0].indexCount == 3 * 6 && kMesh->parts[1].indexCount == 2 * 6);
    // Five cells of six, the first a hole: the rock has the last column,
    // where it is more than half of the four samples.
    // Each triangle faces up: counter-clockwise seen from above.
    for (std::size_t at = 0; at + 2 < kMesh->indices.size(); at += 3) {
        const auto& kA = kMesh->positions[kMesh->indices[at]];
        const auto& kB = kMesh->positions[kMesh->indices[at + 1]];
        const auto& kC = kMesh->positions[kMesh->indices[at + 2]];
        const float kUp = ((kB[2] - kA[2]) * (kC[0] - kA[0])) - ((kB[0] - kA[0]) * (kC[2] - kA[2]));
        RAWFRAME_EXPECT(kUp > 0);
    }
    // Rising along +X, a sample's normal leans back toward -X.
    RAWFRAME_EXPECT(kMesh->normals[5][0] < 0 && kMesh->normals[5][1] > 0);
    // A flat one's point straight up.
    const auto kLevel = meshOf(grounded(kFlat));
    RAWFRAME_EXPECT(kLevel.has_value() && kLevel->parts.size() == 1 && std::abs(kLevel->normals[4][1] - 1) < 1e-6F);
}

RAWFRAME_TEST(ACookedGroundIsReadBackAsItWasWritten) {
    Ground ground = grounded(kSlope);
    ground.beyond[static_cast<std::size_t>(Side::East)] = {1500, 2000, 2700};
    const std::vector<std::byte> kBytes = encode(ground);
    // Its header, two layers of names of five and four, twelve heights, one
    // layer's twelve weights, six cells and three heights beyond.
    RAWFRAME_EXPECT(kBytes.size() == 26 + 15 + 14 + 48 + 12 + 6 + 12);
    const auto kRead = decode(kBytes);
    RAWFRAME_EXPECT(kRead.has_value() && *kRead == ground && encode(*kRead) == kBytes);
    // A mesh resource in either representation is a mesh.
    const auto kMade = meshOf(ground);
    RAWFRAME_EXPECT(kMade.has_value());
    if (kMade.has_value()) {
        const auto kCooked = mesh::encode(*kMade);
        RAWFRAME_EXPECT(meshIn(kGroundRepresentation, kBytes) == *kMade);
        RAWFRAME_EXPECT(kCooked.has_value() && meshIn(mesh::kMeshRepresentation, *kCooked) == *kMade);
    }
    RAWFRAME_EXPECT(!meshIn(mesh::kMeshRepresentation, kBytes).has_value() && !meshIn("rawframe.other", kBytes));
}

RAWFRAME_TEST(GroundsSideBySideAreOneGround) {
    // One ramp cut in two: the west half in cells of one meter, the east in
    // cells of two, both sloping a quarter all the way.
    const Terrain kWest = read("terrain 2\ngrid 3 5\nbeside east e.terrain\nheights\n0 0.25 0.5\n0 0.25 0.5\n"
                               "0 0.25 0.5\n0 0.25 0.5\n0 0.25 0.5\n");
    Terrain east = read("terrain 2\ngrid 2 3\ncell 2\nheights\n0.5 1\n0.5 1\n0.5 1\n");
    const auto kLeft = join(kWest, {nullptr, &east, nullptr, nullptr});
    const auto kRight = join(east, {&kWest, nullptr, nullptr, nullptr});
    RAWFRAME_EXPECT(kLeft.has_value() && kRight.has_value());
    if (!kLeft.has_value() || !kRight.has_value()) {
        return;
    }
    RAWFRAME_EXPECT(kLeft->beyond[1] == (std::vector<std::int32_t>(5, 750)) && kLeft->terrain.beside[1].empty());
    RAWFRAME_EXPECT(kRight->beyond[0] == (std::vector<std::int32_t>(3, 0)) && kRight->beyond[1].empty());
    // A crease at the seam is lit alike from both sides: the east level.
    east.heights = {500, 500, 500, 500, 500, 500};
    const auto kCreased = join(kWest, {nullptr, &east, nullptr, nullptr});
    const auto kLevel = join(east, {&kWest, nullptr, nullptr, nullptr});
    RAWFRAME_EXPECT(kCreased.has_value() && kLevel.has_value());
    if (kCreased.has_value() && kLevel.has_value()) {
        const auto kOne = meshOf(*kCreased);
        const auto kOther = meshOf(*kLevel);
        RAWFRAME_EXPECT(kOne.has_value() && kOther.has_value() && kOne->normals[2] == kOther->normals[0]);
        RAWFRAME_EXPECT(kOne.has_value() && kOne->normals[2][0] < 0 && kOne->normals[2][0] > kOne->normals[1][0]);
    }
    // An edge a centimeter off, in between the coarser one's samples too,
    // and one of another length do not meet.
    Terrain off = kWest;
    off.heights[(1 * 3) + 2] += 10;
    const auto kOff = join(off, {nullptr, &east, nullptr, nullptr});
    RAWFRAME_EXPECT(!kOff.has_value() && kOff.error().code() == code(mesh::MeshError::BadSource) &&
                    kOff.error().description().find("east") != std::string::npos);
    east.cell = 1;
    RAWFRAME_EXPECT(!join(kWest, {nullptr, &east, nullptr, nullptr}).has_value());
}

RAWFRAME_TEST(BytesThatAreNoGroundAreRefused) {
    const std::vector<std::byte> kBytes = encode(grounded(kSlope));
    // Cut anywhere, or longer than it says.
    for (std::size_t length = 0; length < kBytes.size(); ++length) {
        RAWFRAME_EXPECT(!decode(std::span{kBytes}.first(length)).has_value());
    }
    std::vector<std::byte> changed = kBytes;
    changed.push_back(std::byte{0});
    RAWFRAME_EXPECT(!decode(changed).has_value());
    // The version, what it holds, a grid of one sample or past the limits,
    // a cell of nought, more weight than there is, a cell neither hole nor
    // ground, and holes that are none.
    const std::size_t kCells = kBytes.size() - 6;
    const std::size_t kWeights = kCells - 12;
    const auto kRefuses = [&kBytes](std::size_t at, std::size_t count, std::uint8_t value) {
        std::vector<std::byte> bytes = kBytes;
        std::fill_n(bytes.begin() + static_cast<std::ptrdiff_t>(at), count, std::byte{value});
        const auto kRead = decode(bytes);
        return !kRead.has_value() && kRead.error().code() == code(mesh::MeshError::BadMesh);
    };
    RAWFRAME_EXPECT(kRefuses(4, 1, 2) && kRefuses(5, 1, 0x30) && kRefuses(6, 1, 1) && kRefuses(7, 1, 9));
    RAWFRAME_EXPECT(kRefuses(18, 8, 0) && kRefuses(kWeights, 12, 0) && kRefuses(kCells, 1, 2));
    RAWFRAME_EXPECT(kRefuses(kCells, 6, 0) && kRefuses(kCells, 6, 1));
    // A second layer's weights with a third's past the whole.
    const Terrain kThree =
        read("terrain 2\ngrid 2 2\nlayer a 0000000000000001\nlayer b 0000000000000002\nlayer c 0000000000000003\n"
             "heights\n0 0\n0 0\nweights b\n8000\n0000\nweights c\n7f00\n0000\n");
    std::vector<std::byte> over = encode(Ground{.terrain = kThree, .beyond = {}});
    RAWFRAME_EXPECT(decode(over).has_value());
    over[over.size() - 4] = std::byte{0x80};
    RAWFRAME_EXPECT(!decode(over).has_value());
}
