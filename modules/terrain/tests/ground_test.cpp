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
#include <cstdint>
#include <map>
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

/// Terrains by name, each beside those its document names.
struct Map {
    std::map<std::string, Terrain> terrains;

    void put(const std::string& name, std::string_view text) {
        terrains[name] = read(text);
    }
    [[nodiscard]] result::Result<Ground> ground(const std::string& name) const {
        return join(terrains.at(name), [this](const Terrain& of, Side side) -> result::Result<const Terrain*> {
            const auto kFound = terrains.find(of.beside[static_cast<std::size_t>(side)]);
            return kFound != terrains.end() ? &kFound->second : nullptr;
        });
    }
    /// The normal of `name`'s mesh at a sample.
    [[nodiscard]] mesh::Vector3 normal(const std::string& name, std::uint32_t column, std::uint32_t row) const {
        const auto kGround = ground(name);
        RAWFRAME_EXPECT(kGround.has_value());
        const auto kMesh = kGround.has_value() ? meshOf(*kGround) : result::Result<mesh::Mesh>{mesh::Mesh{}};
        RAWFRAME_EXPECT(kMesh.has_value());
        const std::size_t kAt = (std::size_t{row} * terrains.at(name).columns) + column;
        return kMesh.has_value() && kAt < kMesh->shading.size() ? mesh::normalOf(kMesh->shading[kAt]) : mesh::Vector3{};
    }
};

std::string hex(std::span<const std::byte> bytes) {
    constexpr std::string_view kDigits = "0123456789abcdef";
    std::string text;
    for (const std::byte kByte : bytes) {
        text += kDigits[std::to_integer<std::size_t>(kByte >> 4)];
        text += kDigits[std::to_integer<std::size_t>(kByte & std::byte{15})];
    }
    return text;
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
    const mesh::Vector3 kLeaning = mesh::normalOf(kMesh->shading[5]);
    RAWFRAME_EXPECT(kLeaning[0] < 0 && kLeaning[1] > 0);
    // A flat one's point straight up.
    const auto kLevel = meshOf(grounded(kFlat));
    RAWFRAME_EXPECT(kLevel.has_value() && kLevel->parts.size() == 1 &&
                    std::abs(mesh::normalOf(kLevel->shading[4])[1] - 1) < 1e-6F);
}

RAWFRAME_TEST(TheGroundIsSampledWhereItsMeshIs) {
    // Bent every way: in each triangle's middle the mesh and heightAt are
    // one, so whichever of the two splits a cell otherwise is found.
    const Ground kGround =
        grounded("terrain 2\ngrid 4 4\ncell 2\nheights\n0 1 0.5 3\n2 0 1.5 0\n0.25 4 0 1\n3 0 2 0.5\n");
    const auto kMesh = meshOf(kGround);
    RAWFRAME_EXPECT(kMesh.has_value() && kMesh->indices.size() == 9 * 6);
    if (!kMesh.has_value()) {
        return;
    }
    for (std::size_t at = 0; at + 2 < kMesh->indices.size(); at += 3) {
        std::array<double, 3> middle{};
        for (std::size_t corner = 0; corner < 3; ++corner) {
            for (std::size_t axis = 0; axis < 3; ++axis) {
                middle[axis] += kMesh->positions[kMesh->indices[at + corner]][axis] / 3.0;
            }
        }
        const auto kHeight = heightAt(kGround.terrain, middle[0], middle[2]);
        RAWFRAME_EXPECT(kHeight.has_value() && std::abs(*kHeight - middle[1]) < 1e-6);
    }
    // And which way it splits, the first cell from its first sample to the
    // one across and the next the other way: a saddle's middle is as high as
    // the ends of the line its triangles share.
    RAWFRAME_EXPECT(heightAt(kGround.terrain, 1, 1) == 0 && heightAt(kGround.terrain, 3, 1) == 0.25);
    RAWFRAME_EXPECT(heightAt(kGround.terrain, 1, 3) == 0.125 && heightAt(kGround.terrain, 3, 3) == 0);
}

RAWFRAME_TEST(ACookedGroundIsReadBackAsItWasWritten) {
    Ground ground = grounded(kSlope);
    ground.seams[static_cast<std::size_t>(Side::East)] =
        Seam{.faces = {{.x = -6000, .z = 40}, {.x = 0, .z = 32767}, {.x = 9, .z = -9}}, .open = {0, 1}, .cell = 0.5};
    const std::vector<std::byte> kBytes = encode(ground);
    // Its header, two layers of names of five and four, twelve heights, one
    // layer's twelve weights, six cells, and a seam's cell, three samples and
    // two cells.
    RAWFRAME_EXPECT(kBytes.size() == 26 + 15 + 14 + 48 + 12 + 6 + 8 + 12 + 2);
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

RAWFRAME_TEST(ACookedGroundHasFixedBytes) {
    // Two layers, a hole, and a seam with a neighbor of another cell.
    Map map;
    map.put("a",
            "terrain 2\ngrid 3 3\nbeside east b\nlayer a 0000000000000011\nlayer b 0000000000000022\n"
            "heights\n0 0.1 0.5\n0 0.2 0.75\n0 0.4 1\nweights b\n0040ff\n0000ff\n000000\nholes\n10\n00\n");
    map.put("b", "terrain 2\ngrid 2 2\ncell 2\nbeside west a\nheights\n0.5 0.7\n1 0.3\n");
    const auto kGround = map.ground("a");
    RAWFRAME_EXPECT(kGround.has_value());
    if (!kGround.has_value()) {
        return;
    }
    // Changing the format moves this, and needs a new version.
    RAWFRAME_EXPECT(hex(encode(*kGround)) == "524654520212"
                                             "030000000300000002000000000000000000f03f"
                                             "1100000000000000016100"
                                             "2200000000000000016201"
                                             "0000000064000000f4010000"
                                             "00000000c8000000ee020000"
                                             "0000000090010000e8030000"
                                             "0040ff0000ff000000"
                                             "01000000"
                                             "0000000000000040"
                                             "d5e1d5e12ce975e198f02fe1"
                                             "0000");
}

RAWFRAME_TEST(GroundsSideBySideAreLitAsOne) {
    // Ground that bends each way, cells of one meter on the west and of two
    // on the east: both sides of the seam face alike at the samples they
    // share, and the finer between them as light runs there on the coarser.
    Map map;
    map.put("west",
            "terrain 2\ngrid 3 5\nbeside east east\nheights\n0 0 0.5\n0 0.25 0.7\n0 0.4 0.9\n"
            "0 0.1 1.2\n0 0 1.5\n");
    map.put("east", "terrain 2\ngrid 2 3\ncell 2\nbeside west west\nheights\n0.5 0.5\n0.9 2\n1.5 0\n");
    for (std::uint32_t row = 0; row < 3; ++row) {
        RAWFRAME_EXPECT(map.normal("west", 2, row * 2) == map.normal("east", 0, row));
    }
    // At the first: 0.5 m up in the west's last meter, level over the east's
    // first, so a slope of a quarter; and 0.2 m a meter along the edge.
    const mesh::Vector3 kFirst = map.normal("east", 0, 0);
    RAWFRAME_EXPECT(std::abs((kFirst[0] / kFirst[1]) + 0.25F) < 1e-3F &&
                    std::abs((kFirst[2] / kFirst[1]) + 0.2F) < 1e-3F);
    const mesh::Vector3 kSecond = map.normal("east", 0, 1);
    const mesh::Vector3 kBetween = map.normal("west", 2, 1);
    for (std::size_t axis = 0; axis < 3; axis += 2) {
        const float kSpan = std::hypot(kFirst[0] + kSecond[0], kFirst[1] + kSecond[1], kFirst[2] + kSecond[2]);
        RAWFRAME_EXPECT(std::abs(kBetween[axis] - ((kFirst[axis] + kSecond[axis]) / kSpan)) < 1e-3F);
    }
    // One that does not have the other beside it is refused where it is
    // named.
    map.put("east", "terrain 2\ngrid 2 3\ncell 2\nheights\n0.5 0.5\n0.9 2\n1.5 0\n");
    const auto kOneWay = map.ground("west");
    RAWFRAME_EXPECT(!kOneWay.has_value() && kOneWay.error().code() == code(mesh::MeshError::BadSource) &&
                    kOneWay.error().description().find("each names the other") != std::string::npos);
    // An edge a centimeter off, in between the coarser one's samples too,
    // and one of another length do not meet.
    map.put("east", "terrain 2\ngrid 2 3\ncell 2\nbeside west west\nheights\n0.5 0.5\n0.9 2\n1.5 0\n");
    map.terrains["west"].heights[(1 * 3) + 2] += 10;
    const auto kOff = map.ground("west");
    RAWFRAME_EXPECT(!kOff.has_value() && kOff.error().code() == code(mesh::MeshError::BadSource) &&
                    kOff.error().description().find("east") != std::string::npos);
    map.terrains["west"].heights[(1 * 3) + 2] -= 10;
    map.terrains["east"].cell = 1;
    RAWFRAME_EXPECT(!map.ground("west").has_value());
}

RAWFRAME_TEST(GroundsThatMeetAtACornerFaceOneWayThere) {
    // Four round a point two meters up, each sloping its own way to it.
    const auto kFour = [](bool last) {
        Map map;
        map.put("a", "terrain 2\ngrid 2 2\nbeside east b\nbeside south c\nheights\n0 1\n0.5 2\n");
        map.put("b",
                std::string{"terrain 2\ngrid 2 2\nbeside west a\n"} + (last ? "beside south d\n" : "") +
                    "heights\n1 0\n2 3\n");
        map.put("c",
                std::string{"terrain 2\ngrid 2 2\nbeside north a\n"} + (last ? "beside east d\n" : "") +
                    "heights\n0.5 2\n0 1.5\n");
        if (last) {
            map.put("d", "terrain 2\ngrid 2 2\nbeside north b\nbeside west c\nheights\n2 3\n1.5 0\n");
        }
        return map;
    };
    const Map kAll = kFour(true);
    const mesh::Vector3 kFace = kAll.normal("a", 1, 1);
    // From half a meter to three across it, from one to one and a half along.
    RAWFRAME_EXPECT(std::abs((kFace[0] / kFace[1]) + 1.25F) < 1e-3F && std::abs((kFace[2] / kFace[1]) + 0.25F) < 1e-3F);
    RAWFRAME_EXPECT(kAll.normal("b", 0, 1) == kFace && kAll.normal("c", 1, 0) == kFace &&
                    kAll.normal("d", 0, 0) == kFace);
    // Three in an L: the two at its ends reach each other past the one
    // between, though neither names the other.
    const Map kThree = kFour(false);
    const mesh::Vector3 kBend = kThree.normal("a", 1, 1);
    RAWFRAME_EXPECT(kThree.normal("b", 0, 1) == kBend && kThree.normal("c", 1, 0) == kBend);
    // The end of a seam no other ground goes on from.
    RAWFRAME_EXPECT(kThree.normal("a", 1, 0) == kThree.normal("b", 0, 0));
}

RAWFRAME_TEST(GroundsOfTwoCellsThatMeetAtACornerFaceOneWayThere) {
    // Two of one meter and two of two, corner to corner round a point two
    // meters up: each measured one meter to every side.
    Map map;
    map.put("a", "terrain 2\ngrid 3 3\nbeside east b\nbeside south c\nheights\n0 0.5 1\n0 1 1.5\n0.5 1.25 2\n");
    map.put("b", "terrain 2\ngrid 2 2\ncell 2\nbeside west a\nbeside south d\nheights\n1 0\n2 3\n");
    map.put("c", "terrain 2\ngrid 2 2\ncell 2\nbeside north a\nbeside east d\nheights\n0.5 2\n0 1.5\n");
    map.put("d", "terrain 2\ngrid 3 3\nbeside north b\nbeside west c\nheights\n2 2.5 3\n1.75 0 0\n1.5 0 0\n");
    const mesh::Vector3 kFace = map.normal("a", 2, 2);
    // From 1.25 m to 2.5 across it, and from 1.5 to 1.75 along.
    RAWFRAME_EXPECT(std::abs((kFace[0] / kFace[1]) + 0.625F) < 1e-3F &&
                    std::abs((kFace[2] / kFace[1]) + 0.125F) < 1e-3F);
    RAWFRAME_EXPECT(map.normal("b", 0, 1) == kFace && map.normal("c", 1, 0) == kFace && map.normal("d", 0, 0) == kFace);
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
    RAWFRAME_EXPECT(kRefuses(4, 1, 1) && kRefuses(5, 1, 0x30) && kRefuses(6, 1, 1) && kRefuses(7, 1, 9));
    RAWFRAME_EXPECT(kRefuses(18, 8, 0) && kRefuses(kWeights, 12, 0) && kRefuses(kCells, 1, 2));
    RAWFRAME_EXPECT(kRefuses(kCells, 6, 0) && kRefuses(kCells, 6, 1));
    // A second layer's weights with a third's past the whole.
    const Terrain kThree =
        read("terrain 2\ngrid 2 2\nlayer a 0000000000000001\nlayer b 0000000000000002\nlayer c 0000000000000003\n"
             "heights\n0 0\n0 0\nweights b\n8000\n0000\nweights c\n7f00\n0000\n");
    std::vector<std::byte> over = encode(Ground{.terrain = kThree, .seams = {}});
    RAWFRAME_EXPECT(decode(over).has_value());
    over[over.size() - 4] = std::byte{0x80};
    RAWFRAME_EXPECT(!decode(over).has_value());
    // A seam that faces no way there is, longer than one; beside no cell; and
    // past which is neither hole nor ground.
    Ground seamed = grounded(kFlat);
    const Seam kSeam{.faces = {3, Facing{.x = 32767, .z = 0}}, .open = {0, 1}, .cell = 2};
    seamed.seams[0] = kSeam;
    RAWFRAME_EXPECT(decode(encode(seamed)).has_value());
    seamed.seams[0]->faces[2] = Facing{.x = -32768, .z = -32768};
    RAWFRAME_EXPECT(!decode(encode(seamed)).has_value());
    seamed.seams[0] = kSeam;
    seamed.seams[0]->cell = 0;
    RAWFRAME_EXPECT(!decode(encode(seamed)).has_value());
    seamed.seams[0] = kSeam;
    seamed.seams[0]->open[1] = 2;
    RAWFRAME_EXPECT(!decode(encode(seamed)).has_value());
}
