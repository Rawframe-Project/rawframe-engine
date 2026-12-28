// A probe's picture baked from six faces: each direction of the
// picture is taken from the face that looks its way, and within a face
// from the pixel the face's own view and projection put it at.

#include "rawframe/render_scene/scene.h"
#include "rawframe/scene_bake/bake.h"
#include "rawframe/test/test.h"

#include <array>
#include <cmath>
#include <vector>

using namespace rawframe;
using namespace rawframe::scene_bake;

namespace {

/// The faces the six cameras see, as the queue stage makes their views,
/// each `side` pixels square and lit by `light(face, column, row)`.
template <typename Light> std::vector<BakedFace> facesLit(std::uint32_t side, Light light) {
    const auto kSchema = *schema::RegistryBuilder{}.freeze();
    auto scene = *render_scene::Scene::create(*kSchema, {});
    std::vector<BakedFace> faces;
    const std::array<render_scene::SceneCamera, 6> kCameras = faceCameras({1000, 2, -3}, 1, 10);
    for (std::size_t face = 0; face < 6; ++face) {
        const render_scene::SceneFrame& kFrame = scene->queue(kCameras[face]);
        BakedFace made{.view = kFrame.view, .projection = kFrame.projection};
        made.light = {.width = side, .height = side};
        for (std::uint32_t row = 0; row < side; ++row) {
            for (std::uint32_t column = 0; column < side; ++column) {
                const std::array<float, 3> kLight = light(face, column, row);
                made.light.light.insert(made.light.light.end(), kLight.begin(), kLight.end());
            }
        }
        faces.push_back(std::move(made));
    }
    return faces;
}

std::array<float, 3> at(const texture_import::LightImage& picture, double u, double v) {
    const auto kX = static_cast<std::size_t>(u * picture.width);
    const auto kY = static_cast<std::size_t>(v * picture.height);
    const std::size_t kAt = ((kY * picture.width) + kX) * 3;
    return {picture.rgb[kAt], picture.rgb[kAt + 1], picture.rgb[kAt + 2]};
}

} // namespace

RAWFRAME_TEST(EachDirectionIsTakenFromTheFaceThatLooksItsWay) {
    // Each face lit by its number, one to six.
    const std::vector<BakedFace> kFaces = facesLit(16, [](std::size_t face, std::uint32_t, std::uint32_t) {
        return std::array<float, 3>{static_cast<float>(face + 1), 0, 0};
    });
    const auto kPicture = pictureOf(kFaces, 64);
    RAWFRAME_EXPECT(kPicture.has_value() && kPicture->width == 64 && kPicture->height == 32 &&
                    kPicture->rgb.size() == std::size_t{64} * 32 * 3);
    if (!kPicture.has_value()) {
        return;
    }
    // +X, -X, +Y, -Y, +Z, -Z, where cookEnvironment reads them.
    RAWFRAME_EXPECT(at(*kPicture, 0.75, 0.5)[0] == 1 && at(*kPicture, 0.25, 0.5)[0] == 2 &&
                    at(*kPicture, 0.4, 0.01)[0] == 3 && at(*kPicture, 0.4, 0.99)[0] == 4 &&
                    at(*kPicture, 0.01, 0.5)[0] == 5 && at(*kPicture, 0.5, 0.5)[0] == 6);
    // For a box turned a quarter to the left, its own +X is the World's -Z.
    std::vector<BakedFace> turned = kFaces;
    for (BakedFace& face : turned) {
        face.view = along(face.view, {0, 0.7071F, 0, 0.7071F});
    }
    const auto kTurned = pictureOf(turned, 64);
    RAWFRAME_EXPECT(kTurned.has_value() && at(*kTurned, 0.75, 0.5)[0] == 6 && at(*kTurned, 0.4, 0.01)[0] == 3);
    // In a box of 2 by 1 by 4 meters, with walls all about but past +X, where
    // what is seen lies 5 meters off, and at -X, a little outside its box.
    std::vector<BakedFace> room = kFaces;
    for (std::size_t face = 0; face < room.size(); ++face) {
        const std::array<float, 6> kAhead = {5, 1.1F, 0.5F, 0.5F, 2, 2};
        room[face].light.ahead.assign(room[face].light.light.size() / 3, kAhead[face]);
    }
    // And in a hall about it, eight meters long past +X, turned by a half turn.
    const std::array<double, 3> kMiddle = {10, 0, 0};
    std::vector<render_scene::ProbeInstance> probes(2);
    probes[0].probe = {.halfX = 1, .halfY = 0.5F, .halfZ = 2, .environment = 1};
    probes[0].position = kMiddle;
    probes[1].probe = {.halfX = 5, .halfY = 5, .halfZ = 5, .environment = 2};
    probes[1].position = {13, 0, 0};
    probes[1].rotation = {0, 1, 0, 0};
    const auto kRoom = pictureOf(room, 64, roomsAbout(std::span{probes}.first(1), probes[0]));
    const auto kInHall = pictureOf(room, 64, roomsAbout(probes, probes[0]));
    RAWFRAME_EXPECT(kInHall.has_value() && std::ranges::min(kInHall->own) == 2 && at(*kInHall, 0.75, 0.5)[0] == 1);
    RAWFRAME_EXPECT(kRoom.has_value() && kRoom->own.size() * 3 == kRoom->rgb.size());
    if (kRoom.has_value() && kRoom->own.size() == std::size_t{64} * 32) {
        const auto kOwn = [&kRoom](std::size_t x, std::size_t y) {
            return kRoom->own[(y * 64) + x];
        };
        RAWFRAME_EXPECT(kOwn(48, 16) == 0 && at(*kRoom, 0.75, 0.5)[0] == 0 && kOwn(16, 16) == 1 &&
                        at(*kRoom, 0.25, 0.5)[0] == 2 && kOwn(32, 16) == 1 && kOwn(25, 0) == 1);
    }
    // None without a face that fills its sides.
    std::vector<BakedFace> empty(1);
    RAWFRAME_EXPECT(!pictureOf(empty, 64).has_value());
}

RAWFRAME_TEST(ALampThatAClosedBoxPartsFromWhatItLightsIsTold) {
    // Walls two meters about where the faces stand, but for +X, where what is seen
    // lies five meters off.
    std::vector<BakedFace> faces = facesLit(16, [](std::size_t, std::uint32_t, std::uint32_t) {
        return std::array<float, 3>{};
    });
    for (std::size_t face = 0; face < faces.size(); ++face) {
        faces[face].light.ahead.assign(16UL * 16, face == 0 ? 5.0F : 2.0F);
    }
    // A closed box a hand's breadth within the walls, one the same but open, and a
    // closed one where the far thing stands.
    std::vector<render_scene::ProbeInstance> probes(3);
    probes[0].probe = {.halfX = 1.9F, .halfY = 1.9F, .halfZ = 1.9F, .environment = 1};
    probes[0].position = {1000, 2, -3};
    probes[0].closed = true;
    probes[1] = probes[0];
    probes[1].closed = false;
    probes[2] = probes[0];
    probes[2].position = {1006, 2, -3};
    std::vector<render_scene::LightInstance> lamps(3);
    for (render_scene::LightInstance& lamp : lamps) {
        lamp.light.range = 10;
        lamp.position = probes[0].position;
    }
    lamps[1].crosses = true;
    // This one shines along +X alone, short of what is there.
    lamps[2].spot = true;
    lamps[2].light.outer = 0.3F;
    lamps[2].light.range = 4;
    lamps[2].rotation = {0, -0.7071F, 0, 0.7071F};
    std::vector<PartedLamp> parted = partedLamps(lamps, probes);
    RAWFRAME_EXPECT(parted.size() == 2 && parted[0].within && parted[0].room.position == probes[0].position);
    if (parted.size() != 2) {
        return;
    }
    // One side of six; then none; then all, once it reaches there.
    const double kPoint = strayingShare(parted[0], faces);
    RAWFRAME_EXPECT(kPoint > 0.15 && kPoint < 0.18 && strayingShare(parted[1], faces) == 0);
    parted[1].lamp.light.range = 10;
    RAWFRAME_EXPECT(strayingShare(parted[1], faces) > 0.99);
    // In no closed box, it would light what is in the one ahead: a square of 3.8
    // meters at five, but for a wall's breadth at its sides, 0.03 of all ways.
    probes[0].closed = false;
    const std::vector<PartedLamp> kInto = partedLamps(std::span{lamps}.first(1), probes);
    RAWFRAME_EXPECT(kInto.size() == 1 && !kInto[0].within && strayingShare(kInto[0], faces) > 0.02 &&
                    strayingShare(kInto[0], faces) < 0.05);
}

RAWFRAME_TEST(WithinAFaceEachDirectionIsTakenWhereItsViewPutsIt) {
    // Each face's pixels lit by their column and row.
    const std::vector<BakedFace> kFaces = facesLit(32, [](std::size_t, std::uint32_t column, std::uint32_t row) {
        return std::array<float, 3>{static_cast<float>(column), static_cast<float>(row), 0};
    });
    const auto kPicture = pictureOf(kFaces, 256);
    RAWFRAME_EXPECT(kPicture.has_value());
    if (!kPicture.has_value()) {
        return;
    }
    // Looking along -Z, the middle of the face; rightward, its columns
    // rise, and downward, its rows.
    const std::array<float, 3> kAhead = at(*kPicture, 0.5, 0.5);
    const std::array<float, 3> kRight = at(*kPicture, 0.55, 0.5);
    const std::array<float, 3> kBelow = at(*kPicture, 0.5, 0.6);
    RAWFRAME_EXPECT(std::abs(kAhead[0] - 15.5F) < 1 && std::abs(kAhead[1] - 15.5F) < 1);
    RAWFRAME_EXPECT(kRight[0] > kAhead[0] + 2 && std::abs(kRight[1] - kAhead[1]) < 1);
    RAWFRAME_EXPECT(kBelow[1] > kAhead[1] + 2 && std::abs(kBelow[0] - kAhead[0]) < 1);
}
