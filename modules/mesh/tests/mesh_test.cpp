// The cooked mesh: what a shape is packed into, its bytes are fixed, what it writes it reads back, and
// what breaks the format's rules, arrives cut short, or arrives damaged is
// refused without reading past the end.

#include "rawframe/base/color.h"
#include "rawframe/mesh/errors.h"
#include "rawframe/mesh/mesh.h"
#include "rawframe/mesh/shape.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>

using namespace rawframe;
using namespace rawframe::mesh;

namespace {

bool refusedWith(const auto& outcome, MeshError error) {
    return !outcome.has_value() && outcome.error().domain() == kMeshDomain && outcome.error().code() == code(error);
}

std::string hex(std::span<const std::byte> bytes) {
    constexpr std::string_view kDigits = "0123456789abcdef";
    std::string out;
    for (const std::byte kByte : bytes) {
        out.push_back(kDigits[std::to_integer<std::size_t>(kByte) >> 4U]);
        out.push_back(kDigits[std::to_integer<std::size_t>(kByte) & 0xFU]);
    }
    return out;
}

Shape triangle() {
    return Shape{.positions = {{0.0F, 0.0F, 0.0F}, {1.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F}},
                 .indices = {0, 1, 2},
                 .parts = {{.firstIndex = 0, .indexCount = 3}}};
}

constexpr std::array<float, 16> kIdentity = {
    1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};

/// A floor of two parts, the second with a material of its own, with every
/// attribute, skinned to three joints: its left edge follows the first most,
/// its right the second, and nothing the third.
Shape whole() {
    std::array<float, 16> moved = kIdentity;
    moved[12] = -1.0F;
    return Shape{.positions = {{-1.0F, 0.0F, -1.0F}, {1.0F, 0.0F, -1.0F}, {1.0F, 0.0F, 1.0F}, {-1.0F, 0.0F, 1.0F}},
                 .normals = {{0.0F, 2.0F, 0.0F}, {0.0F, 1.0F, 0.0F}, {0.0F, 1.0F, 0.0F}, {0.0F, 1.0F, 0.0F}},
                 .uvs = {{0.0F, 0.0F}, {4.0F, 0.0F}, {4.0F, 4.0F}, {0.0F, 4.0F}},
                 .colors = {{1.0F, 0.5F, 0.0F, 1.0F}, {2.0F, -1.0F, 0.0F, 0.2F}, {1.0F, 1.0F, 1.0F, 1.0F}, {}},
                 .values = {{{{{5.0F, 1.0F, 0.5F, 0.0F}, {}, {}, {-2.0F, 0.0F, 0.0F, 65504.0F}}},
                             {{{0.0F, 0.0F, 0.0F, 1.0F}, {}, {}, {}}}}},
                 .indices = {0, 2, 1, 0, 3, 2},
                 .parts = {{.firstIndex = 0, .indexCount = 3},
                           {.firstIndex = 3, .indexCount = 3, .material = 0x8c41d7e2a95b4f03ULL}},
                 .skin = {.joints = {{.bone = {.high = 0x0123456789abcdefULL, .low = 0xfedcba9876543210ULL},
                                      .inverseBind = kIdentity},
                                     {.bone = {.high = 1, .low = 2}, .inverseBind = moved},
                                     {.bone = {.high = 3, .low = 4}, .inverseBind = kIdentity}},
                          .influences = {{0, 1, 2, 0}, {1, 0, 0, 0}, {1, 0, 0, 0}, {0, 1, 0, 0}},
                          .weights = {{0.75F, 0.25F, 0.0F, 0.0F},
                                      {1.0F, 0.0F, 0.0F, 0.0F},
                                      {0.5F, 0.5F, 0.0F, 0.0F},
                                      {0.4F, 0.3F, 0.2F, 0.1F}}}};
}

/// The triangle three times over, in three pieces: one stands for the first
/// two, and one more for that and the third.
Mesh pieced() {
    Mesh made = *cooked(triangle());
    made.indices = {0, 1, 2, 0, 2, 1, 0, 1, 2};
    made.coarser = {0, 2, 1, 0, 1, 2};
    made.parts[0].indexCount = 9;
    made.parts[0].pieces = 5;
    const Bounds& kRound = made.parts[0].bounds;
    const auto kAdd = [&](std::uint32_t first, float error, std::uint32_t beneath) {
        made.pieces.push_back({.firstIndex = first,
                               .indexCount = 3,
                               .center = kRound.center,
                               .radius = kRound.radius,
                               .error = error,
                               .beneath = beneath});
    };
    kAdd(9, 0.5F, 4);
    kAdd(12, 0.25F, 2);
    kAdd(0, 0, 0);
    kAdd(3, 0, 0);
    kAdd(6, 0, 0);
    return made;
}

/// Every mesh the format is tried on.
std::vector<Mesh> meshes() {
    return {*cooked(triangle()), *cooked(whole()), pieced()};
}

bool near(std::span<const float> made, std::initializer_list<float> expected) {
    return std::ranges::equal(made, expected, [](float left, float right) {
        return std::abs(left - right) < 1e-4F;
    });
}

} // namespace

RAWFRAME_TEST(AShapeIsWorkedOutAndPacked) {
    const Mesh kMesh = *cooked(whole());
    // The normal's length goes, and the tangent runs along u.
    RAWFRAME_EXPECT(near(normalOf(kMesh.shading[0]), {0, 1, 0}));
    RAWFRAME_EXPECT(near(tangentOf(kMesh.shading[0]), {1, 0, 0, 1}));
    RAWFRAME_EXPECT(kMesh.colors[0] == 0xFF00BCFFU && kMesh.colors[1] == 0x330000FFU);
    // A picked color comes back to its very bytes, a dark one too.
    Shape painted = whole();
    painted.colors[2] = base::colorAndAlphaOf(0x102080FFU);
    RAWFRAME_EXPECT(cooked(painted)->colors[2] == 0xFF802010U);
    RAWFRAME_EXPECT((kMesh.values[0][0] == Values{0x4500, 0x3C00, 0x3800, 0}) && kMesh.values[0][3][3] == 0x7BFF);
    // Two texture sides a meter; the sphere reaches the corners.
    RAWFRAME_EXPECT(kMesh.parts[1].uvPerMeter == 2.0F && kMesh.parts[1].material == 0x8c41d7e2a95b4f03ULL);
    RAWFRAME_EXPECT((kMesh.parts[0].bounds.low == Vector3{-1, 0, -1}) &&
                    (kMesh.parts[0].bounds.high == Vector3{1, 0, 1}));
    RAWFRAME_EXPECT(std::abs(kMesh.parts[0].bounds.radius - std::sqrt(2.0F)) < 1e-6F);
    // Every weight counts to the last: what rounding down leaves goes to
    // those it took most from.
    RAWFRAME_EXPECT((kMesh.influences[3].weights == std::array<std::uint16_t, 4>{26214, 19661, 13107, 6553}));
    RAWFRAME_EXPECT((kMesh.influences[0].weights == std::array<std::uint16_t, 4>{49151, 16384, 0, 0}));
    // What a joint moves, in its own space; one named with no weight, and
    // one that moves nothing at all, are not counted.
    RAWFRAME_EXPECT((kMesh.joints[1].moved == Moved{.low = {-2, 0, -1}, .high = {0, 0, 1}}));
    RAWFRAME_EXPECT(!kMesh.joints[2].moved.has_value());

    // A roof's ridge takes both slopes' normals, the larger counting more,
    // and without coordinates the tangent lies across the normal somewhere.
    const Shape kRoof{.positions = {{0, 1, 0}, {0, 1, 1}, {1, 0, 0}, {1, 0, 1}, {-1, 1, 0}},
                      .indices = {0, 1, 2, 2, 1, 3, 0, 4, 1},
                      .parts = {{.firstIndex = 0, .indexCount = 9}}};
    const Mesh kMade = *cooked(kRoof);
    const float kLength = std::sqrt(5.0F);
    RAWFRAME_EXPECT(near(normalOf(kMade.shading[0]), {1 / kLength, 2 / kLength, 0}));
    const Vector3 kNormal = normalOf(kMade.shading[0]);
    const std::array<float, 4> kTangent = tangentOf(kMade.shading[0]);
    RAWFRAME_EXPECT(std::abs((kNormal[0] * kTangent[0]) + (kNormal[1] * kTangent[1]) + (kNormal[2] * kTangent[2])) <
                    1e-4F);
    RAWFRAME_EXPECT(kMade.parts[0].uvPerMeter == 0.0F && kMade.colors.empty() && kMade.joints.empty());
}

RAWFRAME_TEST(ACookedMeshHasFixedBytes) {
    // Changing the format moves these, and needs a new version. Written out
    // from its description by hand, not by the engine.
    RAWFRAME_EXPECT(hex(*encode(*cooked(triangle()))) ==
                    "52464d53040000000300000003000000000000000100000000000000000000000000000000000000"
                    "0300000000000000000000000000003f0000003f00000000f404353f000000000000000000000000"
                    "0000803f0000803f0000000000000000000000000000000000000000000000000000803f00000000"
                    "00000000000000000000803f0000000000000000ff7f0000000000000000000000000000ff7f0000"
                    "000000000000000000000000ff7f00000000000000000000000000000100000002000000");
    RAWFRAME_EXPECT(hex(*encode(*cooked(whole()))) ==
                    "52464d53040f00000400000006000000000000000200000000000000030000000000000000000000"
                    "030000000000000000000000000000000000000000000000f404b53f000080bf00000000000080bf"
                    "0000803f000000000000803f00000040000000000300000003000000034f5ba9e2d7418c00000000"
                    "0000000000000000f404b53f000080bf00000000000080bf0000803f000000000000803f00000040"
                    "00000000efcdab89674523011032547698badcfe0000803f00000000000000000000000000000000"
                    "0000803f000000000000000000000000000000000000803f00000000000000000000000000000000"
                    "0000803f01000000000080bf00000000000080bf0000803f000000000000803f0100000000000000"
                    "02000000000000000000803f000000000000000000000000000000000000803f0000000000000000"
                    "00000000000000000000803f00000000000080bf00000000000000000000803f01000000000000c0"
                    "00000000000080bf00000000000000000000803f030000000000000004000000000000000000803f"
                    "000000000000000000000000000000000000803f000000000000000000000000000000000000803f"
                    "000000000000000000000000000000000000803f0000000000000000000000000000000000000000"
                    "0000000000000000000080bf00000000000080bf0000803f00000000000080bf0000803f00000000"
                    "0000803f000080bf000000000000803f0000ff7fff7f000000000000000000000000ff7fff7f0000"
                    "00008040000000000000ff7fff7f000000008040000080400000ff7fff7f00000000000000008040"
                    "ffbc00ffff000033ffffffff000000000045003c0038000000000000000000000000000000000000"
                    "00c000000000ff7b000000000000003c000000000000000000000000000000000000000000000000"
                    "0000010002000000ffbf0040000000000100000000000000ffff0000000000000100000000000000"
                    "0080ff7f0000000000000100000000006666cd4c3333991900000000020000000100000000000000"
                    "0300000002000000");
    RAWFRAME_EXPECT(hex(*encode(pieced())) ==
                    "52464d53040000000300000009000000060000000100000005000000000000000000000000000000"
                    "0900000000000000000000000000003f0000003f00000000f404353f000000000000000000000000"
                    "0000803f0000803f00000000000000000500000009000000030000000000003f0000003f00000000"
                    "f404353f0000003f040000000c000000030000000000003f0000003f00000000f404353f0000803e"
                    "0200000000000000030000000000003f0000003f00000000f404353f000000000000000003000000"
                    "030000000000003f0000003f00000000f404353f000000000000000006000000030000000000003f"
                    "0000003f00000000f404353f00000000000000000000000000000000000000000000803f00000000"
                    "00000000000000000000803f0000000000000000ff7f0000000000000000000000000000ff7f0000"
                    "000000000000000000000000ff7f0000000000000000000000000000010000000200000000000000"
                    "02000000010000000000000001000000020000000000000002000000010000000000000001000000"
                    "02000000");
}

RAWFRAME_TEST(ACookedMeshReadsBackWhole) {
    for (const Mesh& kMesh : meshes()) {
        const auto kRead = decode(*encode(kMesh));
        RAWFRAME_EXPECT(kRead.has_value() && *kRead == kMesh);
    }
}

RAWFRAME_TEST(AMeshBreakingTheRulesIsRefused) {
    constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
    const std::vector<void (*)(Shape&)> kShapes = {
        [](Shape& shape) {
            shape.indices[2] = 4;
        },
        [](Shape& shape) {
            shape.positions[1][2] = kNaN;
        },
        [](Shape& shape) {
            shape.normals.pop_back();
        },
        [](Shape& shape) {
            shape.values[1][2][0] = 65536.0F;
        },
        [](Shape& shape) {
            shape.parts[1].firstIndex = 0;
        },
        [](Shape& shape) {
            shape.parts = {{.firstIndex = 0, .indexCount = 4}, {.firstIndex = 4, .indexCount = 2}};
        },
        [](Shape& shape) {
            shape.parts.pop_back();
        },
        [](Shape& shape) {
            shape = {};
        },
        [](Shape& shape) {
            shape.skin.influences[2][1] = 3;
        },
        [](Shape& shape) {
            shape.skin.weights.pop_back();
        },
        [](Shape& shape) {
            shape.skin.weights[0][0] = 0.7F;
        },
        [](Shape& shape) {
            shape.skin.weights[1] = {1.5F, -0.5F, 0.0F, 0.0F};
        },
        [](Shape& shape) {
            shape.skin.joints[1].inverseBind[5] = kNaN;
        },
        [](Shape& shape) {
            shape.skin.joints.clear();
        },
    };
    for (const auto kBreak : kShapes) {
        Shape broken = whole();
        kBreak(broken);
        RAWFRAME_EXPECT(refusedWith(cooked(broken), MeshError::BadMesh));
    }
    // What a shape cannot be cooked into, but a mesh made by hand can hold.
    const std::vector<void (*)(Mesh&)> kMeshes = {
        [](Mesh& mesh) {
            mesh.shading.pop_back();
        },
        [](Mesh& mesh) {
            mesh.values[0][1][2] = 0x7C00;
        },
        [](Mesh& mesh) {
            std::swap(mesh.parts[0].bounds.low, mesh.parts[0].bounds.high);
        },
        [](Mesh& mesh) {
            mesh.parts[0].bounds.radius = -1;
        },
        [](Mesh& mesh) {
            ++mesh.influences[0].weights[2];
        },
        [](Mesh& mesh) {
            mesh.influences.clear();
        },
        // Parts whose counts come round to it in 32 bits.
        [](Mesh& mesh) {
            Part part = mesh.parts[0];
            mesh.parts = {part};
            for (const std::uint32_t kFirst : {3U, 2U, 1U}) {
                part.firstIndex = kFirst;
                part.indexCount = 0xFFFFFFFF;
                mesh.parts.push_back(part);
            }
            part.firstIndex = 0;
            part.indexCount = 6;
            mesh.parts.push_back(part);
        },
        // Pieces of what is bent.
        [](Mesh& mesh) {
            for (Part& part : mesh.parts) {
                part.pieces = 1;
                mesh.pieces.push_back({.firstIndex = part.firstIndex, .indexCount = part.indexCount});
            }
        },
        [](Mesh& mesh) {
            std::swap(mesh.joints[1].moved->low, mesh.joints[1].moved->high);
        },
    };
    for (const auto kBreak : kMeshes) {
        Mesh broken = *cooked(whole());
        kBreak(broken);
        RAWFRAME_EXPECT(refusedWith(encode(broken), MeshError::BadMesh));
    }
    const std::vector<void (*)(Mesh&)> kPieces = {
        // A finest one that is not next to the one before, or is off.
        [](Mesh& mesh) {
            mesh.pieces[3].firstIndex = 0;
        },
        [](Mesh& mesh) {
            mesh.pieces[4].error = 0.1F;
        },
        // One over others that takes only some of what lies beneath another,
        // reaches past its part, or has the mesh's own triangles.
        [](Mesh& mesh) {
            mesh.pieces[0].beneath = 2;
        },
        [](Mesh& mesh) {
            mesh.pieces[0].beneath = 5;
        },
        [](Mesh& mesh) {
            mesh.pieces[0].firstIndex = 0;
        },
        // Counts that come round in 32 bits: of what lies beneath, and of the
        // finest ones' triangles.
        [](Mesh& mesh) {
            mesh.pieces[1].beneath = 0xFFFFFFFF;
        },
        [](Mesh& mesh) {
            mesh.coarser.clear();
            mesh.pieces.clear();
            for (const auto& [first, count] :
                 {std::pair{0U, 3U}, {3U, 0xFFFFFFFFU}, {2U, 0xFFFFFFFFU}, {1U, 0xFFFFFFFFU}, {0U, 9U}}) {
                mesh.pieces.push_back({.firstIndex = first, .indexCount = count});
            }
        },
        // As many triangles as those beneath, and an error no larger.
        [](Mesh& mesh) {
            mesh.pieces[1].indexCount = 6;
        },
        [](Mesh& mesh) {
            mesh.pieces[0].error = mesh.pieces[1].error;
        },
        [](Mesh& mesh) {
            mesh.pieces[0].error = std::numeric_limits<float>::infinity();
        },
        // A vertex there is not, triangles no piece has, and pieces no part has.
        [](Mesh& mesh) {
            mesh.coarser[1] = 3;
        },
        [](Mesh& mesh) {
            mesh.coarser.insert(mesh.coarser.end(), {0, 1, 2});
        },
        [](Mesh& mesh) {
            mesh.pieces.push_back(mesh.pieces.back());
        },
        [](Mesh& mesh) {
            mesh.parts[0].pieces = 0;
        },
    };
    for (const auto kBreak : kPieces) {
        Mesh broken = pieced();
        kBreak(broken);
        RAWFRAME_EXPECT(refusedWith(encode(broken), MeshError::BadMesh));
    }
    RAWFRAME_EXPECT(refusedWith(encode(pieced(), {.maximumPieces = 4}), MeshError::OverLimit));
    RAWFRAME_EXPECT(refusedWith(encode(pieced(), {.maximumIndices = 14}), MeshError::OverLimit));
    // A weight's rounding is kept within a thousandth of one.
    Shape rounded = whole();
    rounded.skin.weights[0] = {0.7505F, 0.2499F, 0.0F, 0.0F};
    RAWFRAME_EXPECT(cooked(rounded).has_value());
    for (const MeshLimits& kLimits : {MeshLimits{.maximumVertices = 3},
                                      MeshLimits{.maximumIndices = 3},
                                      MeshLimits{.maximumParts = 1},
                                      MeshLimits{.maximumJoints = 1}}) {
        RAWFRAME_EXPECT(refusedWith(cooked(whole(), kLimits), MeshError::OverLimit));
    }
}

RAWFRAME_TEST(DamagedCookedMeshesAreRefused) {
    for (const Mesh& kMesh : meshes()) {
        const std::vector<std::byte> kBytes = *encode(kMesh);
        // Every length short of whole, and one byte more.
        for (std::size_t length = 0; length < kBytes.size(); ++length) {
            RAWFRAME_EXPECT(refusedWith(decode(std::span{kBytes}.first(length)), MeshError::BadMesh));
        }
        std::vector<std::byte> longer = kBytes;
        longer.push_back(std::byte{0});
        RAWFRAME_EXPECT(refusedWith(decode(longer), MeshError::BadMesh));
        // Every bit of every byte flipped: refused, or read as a valid mesh
        // that encodes to the same bytes.
        for (std::size_t at = 0; at < kBytes.size(); ++at) {
            for (std::uint32_t bit = 0; bit < 8; ++bit) {
                std::vector<std::byte> damaged = kBytes;
                damaged[at] ^= static_cast<std::byte>(1U << bit);
                const auto kRead = decode(damaged);
                RAWFRAME_EXPECT(!kRead.has_value() || encode(*kRead) == damaged);
            }
        }
        // Each count past the limits is refused before anything is allocated.
        for (const std::size_t kCount : {8U, 12U, 16U, 20U, 24U, 28U}) {
            std::vector<std::byte> huge = kBytes;
            huge[kCount + 3] = std::byte{0xFF};
            RAWFRAME_EXPECT(refusedWith(decode(huge), MeshError::OverLimit));
        }
    }
}
