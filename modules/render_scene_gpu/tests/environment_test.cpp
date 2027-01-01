// The sky's picture on lavapipe: seen behind everything the way
// each point of the target looks, a face of the cube a way; a texture that
// is not an environment is none; a mirror reflects what is behind the eye;
// a rough white ball under a uniform picture is as bright as the sky, and
// under a picture bright above, its top outshines its underside; a point a
// reflection probe of its cluster holds reflects the probe's picture,
// projected onto its box, the first of those holding it that a point takes,
// and the sky's where no probe holds it or the probe's picture is not held.
// The air within a probe's box has the box's light, each stretch of it once
// and of the box a point there takes first; and so has the air of a probe
// whose picture has no cube of its own.
// What the sky gives the surfaces is apart from how it looks; and the sun's
// disc is as wide as its angle, wherever the sun stands, with its glow
// round it. A sky between two pictures is seen, lights and is reflected as
// their mix.

#include "fixture.h"
#include "rawframe/base/half.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/test/test.h"
#include "rawframe/texture/texture.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <numbers>
#include <utility>

using namespace rawframe;
using namespace rawframe::scene_fixture;
using render_scene::SceneFrame;

namespace {

constexpr std::uint64_t kPicture = 0x51c7e0a2b9d34f68ULL;

/// A view along `yaw` and `pitch` with the sky's picture, bright enough to
/// read, and neither sun nor ground.
SceneFrame facing(float yaw, float pitch) {
    const auto kSchema = *schema::RegistryBuilder{}.freeze();
    auto scene = *render_scene::Scene::create(*kSchema, {});
    SceneFrame made =
        scene->queue({.yaw = yaw, .pitch = pitch, .fovY = 1.5707964F, .near = 0.1F, .exposure = 15, .aspect = 1});
    made.temporal.enabled = false;
    made.tonemapper = render_scene::Tonemapper::Agx;
    made.shadows.count = 0;
    made.lights.sun = {0, 0, 0};
    made.lights.ground = {0, 0, 0};
    made.lights.sky = {20000, 20000, 20000};
    made.lights.environment = kPicture;
    return made;
}

/// Whether a pixel is mostly `channel`: it outshines the others by `by`.
bool mostly(const std::array<int, 3>& pixel, std::size_t channel, int by = 40) {
    for (std::size_t other = 0; other < 3; ++other) {
        if (other != channel && pixel[channel] < pixel[other] + by) {
            return false;
        }
    }
    return true;
}

void print(const char* what, const std::array<int, 3>& pixel) {
    std::printf("%s %d %d %d\n", what, pixel[0], pixel[1], pixel[2]);
}

} // namespace

RAWFRAME_TEST(TheSkysPictureIsSeenTheWayEachPointLooks) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    if (!made.has_value() || !framer.has_value()) {
        return;
    }
    // Green along +X, blue along -X, white above, black below, yellow
    // behind (+Z), red ahead (-Z).
    const std::shared_ptr<const texture::Texture> kCube =
        cubeOf({{{0, 1, 0}, {0, 0, 1}, {1, 1, 1}, {0, 0, 0}, {1, 1, 0}, {1, 0, 0}}});
    const render_scene_gpu::TextureSource kTextures = [&kCube](std::uint64_t id) {
        return id == kPicture ? kCube : nullptr;
    };
    const auto kLook = [&](float yaw, float pitch) {
        const auto kPixels = drawn(**framer, **made, facing(yaw, pitch), {}, kTextures);
        RAWFRAME_EXPECT(kPixels.has_value());
        return kPixels.has_value() ? at(*kPixels, kSide / 2, kSide / 2) : std::array<int, 3>{};
    };
    const std::array<int, 3> kAhead = kLook(0, 0);
    const std::array<int, 3> kRight = kLook(-std::numbers::pi_v<float> / 2, 0);
    const std::array<int, 3> kLeft = kLook(std::numbers::pi_v<float> / 2, 0);
    const std::array<int, 3> kUp = kLook(0, 1.5F);
    print("ahead", kAhead);
    print("right", kRight);
    print("left", kLeft);
    print("up", kUp);
    RAWFRAME_EXPECT(mostly(kAhead, 0) && mostly(kRight, 1) && mostly(kLeft, 2));
    RAWFRAME_EXPECT(kUp[0] > 150 && std::abs(kUp[0] - kUp[2]) < 10);
    // A texture that is not an environment is none: the plain sky, grey.
    const std::shared_ptr<const texture::Texture> kFlat = std::make_shared<const texture::Texture>(texture::Texture{
        .format = texture::Format::Rgba8Srgb,
        .levels = {{.width = 1, .height = 1, .bytes = {std::byte{255}, std::byte{0}, std::byte{0}, std::byte{255}}}}});
    const render_scene_gpu::TextureSource kNotACube = [&kFlat](std::uint64_t) {
        return kFlat;
    };
    const auto kPlain = drawn(**framer, **made, facing(0, 0), {}, kNotACube);
    RAWFRAME_EXPECT(kPlain.has_value());
    if (kPlain.has_value()) {
        const std::array<int, 3> kGrey = at(*kPlain, kSide / 2, kSide / 2);
        print("not a cube", kGrey);
        // Grey within a step: AgX's way through Rec.2020 and back keeps it
        // grey to a rounding a device may tip.
        RAWFRAME_EXPECT(kGrey[0] > 150 && std::abs(kGrey[0] - kGrey[1]) <= 1 && std::abs(kGrey[1] - kGrey[2]) <= 1);
    }
}

RAWFRAME_TEST(SurfacesAreLitByThePictureAndReflectIt) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    if (!made.has_value() || !framer.has_value()) {
        return;
    }
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    std::shared_ptr<const texture::Texture> cube =
        cubeOf({{{0, 1, 0}, {0, 0, 1}, {1, 1, 1}, {0, 0, 0}, {1, 1, 0}, {1, 0, 0}}});
    const render_scene_gpu::TextureSource kTextures = [&cube](std::uint64_t id) {
        return id == kPicture ? cube : nullptr;
    };
    // A mirror ball four meters ahead: head on, it shows what is behind the
    // eye, yellow, amid the red ahead (well within its face: the cube is
    // filtered across its edges).
    SceneFrame frame = facing(0, 0);
    render_scene::SceneDraw ball = box(4, 1.5F, {1, 1, 1, 1}, render_scene::kSphere);
    ball.material = 1;
    render_scene::MaterialBlob mirror = render_scene::noMaterial();
    mirror[3] = 1;
    mirror[7] = 0;
    frame.materials = {render_scene::noMaterial(), mirror};
    frame.draws = {ball};
    const auto kMirrored = drawn(**framer, **made, frame, kMeshes, kTextures);
    RAWFRAME_EXPECT(kMirrored.has_value());
    if (kMirrored.has_value()) {
        print("mirror", at(*kMirrored, kSide / 2, kSide / 2));
        print("beside", at(*kMirrored, 8, kSide / 2));
        const std::array<int, 3> kCenter = at(*kMirrored, kSide / 2, kSide / 2);
        RAWFRAME_EXPECT(kCenter[0] > 100 && kCenter[1] > 100 && kCenter[2] + 60 < kCenter[1] &&
                        mostly(at(*kMirrored, 8, kSide / 2), 0));
    }
    // A rough white ball under a uniform picture: as bright as the sky.
    cube = cubeOf({{{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}}});
    frame.materials = {render_scene::noMaterial()};
    frame.draws = {box(4, 1.5F, {1, 1, 1, 1}, render_scene::kSphere)};
    frame.lights.sky = {4000, 4000, 4000};
    const auto kUniform = drawn(**framer, **made, frame, kMeshes, kTextures);
    RAWFRAME_EXPECT(kUniform.has_value());
    if (kUniform.has_value()) {
        print("white ball", at(*kUniform, kSide / 2, kSide / 2));
        print("sky", at(*kUniform, 2, 2));
        RAWFRAME_EXPECT(std::abs(at(*kUniform, kSide / 2, kSide / 2)[0] - at(*kUniform, 2, 2)[0]) < 12);
    }
    // Of a metal as rough as can be, faced squarely, the facets send back one
    // less the logarithm of two, whether a lamp lights it or all that is around.
    const float kGiven = 1 - std::numbers::ln2_v<float>;
    render_scene::MaterialBlob rough = render_scene::noMaterial();
    rough[3] = 1;
    rough[7] = 1;
    SceneFrame metal = frame;
    metal.materials = {render_scene::noMaterial(), rough};
    metal.draws = {ball};
    metal.lights.sky = {4000 / kGiven, 4000 / kGiven, 4000 / kGiven};
    const auto kRough = drawn(**framer, **made, metal, kMeshes, kTextures);
    RAWFRAME_EXPECT(kRough.has_value());
    if (kRough.has_value() && kUniform.has_value()) {
        print("rough metal", at(*kRough, kSide / 2, kSide / 2));
        RAWFRAME_EXPECT(std::abs(at(*kRough, kSide / 2, kSide / 2)[0] - at(*kUniform, 2, 2)[0]) < 5);
    }
    // Under a picture bright above and dim elsewhere, its top outshines
    // its underside.
    cube = cubeOf({{{0.1F, 0.1F, 0.1F},
                    {0.1F, 0.1F, 0.1F},
                    {4, 4, 4},
                    {0.1F, 0.1F, 0.1F},
                    {0.1F, 0.1F, 0.1F},
                    {0.1F, 0.1F, 0.1F}}});
    const auto kAbove = drawn(**framer, **made, frame, kMeshes, kTextures);
    RAWFRAME_EXPECT(kAbove.has_value());
    if (kAbove.has_value()) {
        print("top", at(*kAbove, kSide / 2, 20));
        print("underside", at(*kAbove, kSide / 2, 44));
        RAWFRAME_EXPECT(at(*kAbove, kSide / 2, 20)[0] > at(*kAbove, kSide / 2, 44)[0] + 60);
    }
}

RAWFRAME_TEST(APointReflectsTheProbesThatHoldIt) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    if (!made.has_value() || !framer.has_value()) {
        return;
    }
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    // The sky's picture and the room's: green along +X, blue along -X,
    // white above, black below, yellow behind (+Z), red ahead (-Z); and a
    // green room.
    constexpr std::uint64_t kRoom = 0x3a9e1c75d20b48f6ULL;
    constexpr std::uint64_t kGreen = 0x7c2d5e18a94b03f1ULL;
    constexpr std::uint64_t kMissing = 0x0e6b93d4c1a7582fULL;
    constexpr std::uint64_t kOpen = 0x41d8f0637eb52c9aULL;
    constexpr std::uint64_t kBlue = 0x5be20c91f4a76d38ULL;
    constexpr std::uint64_t kBothOpen = 0x1c84a7e05d3bf962ULL;
    constexpr std::uint64_t kMany = 0x6f1b38c2e94d7a00ULL;
    const std::shared_ptr<const texture::Texture> kCube =
        cubeOf({{{0, 1, 0}, {0, 0, 1}, {1, 1, 1}, {0, 0, 0}, {1, 1, 0}, {1, 0, 0}}});
    const std::shared_ptr<const texture::Texture> kGreenCube =
        cubeOf({{{0, 1, 0}, {0, 1, 0}, {0, 1, 0}, {0, 1, 0}, {0, 1, 0}, {0, 1, 0}}});
    // The green room without its wall behind.
    texture::Texture open = *kGreenCube;
    std::fill_n(open.levels[0].bytes.begin() + (std::ptrdiff_t{4} * 4 * 4 * 8), 4 * 4 * 8, std::byte{0});
    // And one of a room within another that was in its picture, open there too:
    // its share told in two.
    texture::Texture bothOpen = open;
    for (std::size_t texel = 0; texel < std::size_t{4} * 4 * 4; ++texel) {
        bothOpen.levels[0].bytes[(texel * 8) + 6] = std::byte{0x00};
        bothOpen.levels[0].bytes[(texel * 8) + 7] = std::byte{0x40};
    }
    const auto kOpenCube = std::make_shared<const texture::Texture>(std::move(open));
    const auto kBothOpenCube = std::make_shared<const texture::Texture>(std::move(bothOpen));
    const std::shared_ptr<const texture::Texture> kBlueCube =
        cubeOf({{{0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}}});
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) -> std::shared_ptr<const texture::Texture> {
        if (id == kPicture || id == kRoom || (id >= kMany && id < kMany + 20)) {
            return kCube;
        }
        if (id == kOpen) {
            return kOpenCube;
        }
        if (id == kBlue) {
            return kBlueCube;
        }
        if (id == kBothOpen) {
            return kBothOpenCube;
        }
        return id == kGreen ? kGreenCube : nullptr;
    };
    // A frame that draws a probe waits for the probes' pipeline.
    const auto kCenter = [&](const SceneFrame& frame, bool probed = true) {
        const auto kPixels =
            probed
                ? drawnWith(
                      **framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::probesDrawn, kTextures)
                : drawn(**framer, **made, frame, kMeshes, kTextures);
        RAWFRAME_EXPECT(kPixels.has_value());
        return kPixels.has_value() ? at(*kPixels, kSide / 2, kSide / 2) : std::array<int, 3>{};
    };
    render_scene::MaterialBlob mirror = render_scene::noMaterial();
    mirror[3] = 1;
    mirror[7] = 0;
    // A mirror ball four meters ahead in a green room around it: green,
    // where the sky's picture would show yellow.
    SceneFrame frame = facing(0, 0);
    render_scene::SceneDraw ball = box(4, 0.5F, {1, 1, 1, 1}, render_scene::kSphere);
    ball.material = 1;
    frame.materials = {render_scene::noMaterial(), mirror};
    frame.draws = {ball};
    // One cluster, naming the frame's probes in their order.
    const auto kNamed = [&frame] {
        frame.clusters = {.tilesX = 1, .tilesY = 1, .slices = 1};
        frame.clusters.ranges = {0, 0, 0, static_cast<std::uint32_t>(frame.probes.size())};
        frame.clusters.indices.clear();
        for (std::uint32_t at = 0; at < frame.probes.size(); ++at) {
            frame.clusters.indices.push_back(at | (frame.probes[at].room != 0 ? render_scene::kClosedProbe : 0U));
        }
    };
    const render_scene::SceneProbe kGreenRoomProbe{
        .position = {0, 0, -4}, .half = {3, 3, 3}, .environment = kGreen, .intensity = 20000};
    frame.probes = {kGreenRoomProbe};
    kNamed();
    const std::array<int, 3> kGreenRoom = kCenter(frame);
    print("green room", kGreenRoom);
    RAWFRAME_EXPECT(mostly(kGreenRoom, 1));
    // Its picture changed for one that is not there yet, it shows the last,
    // and as bright as that was.
    frame.probes[0].entity = 1;
    static_cast<void>(kCenter(frame));
    frame.probes[0].environment = kMissing;
    frame.probes[0].intensity = 200;
    const std::array<int, 3> kChanging = kCenter(frame);
    print("changing", kChanging);
    frame.probes[0].environment = kBlue;
    frame.probes[0].intensity = kGreenRoomProbe.intensity;
    const auto kWhole = drawnWhole(**framer, **made, frame, kMeshes, kTextures);
    const std::array<int, 3> kChanged = kWhole.has_value() ? at(*kWhole, kSide / 2, kSide / 2) : std::array<int, 3>{};
    print("changed", kChanged);
    RAWFRAME_EXPECT(std::ranges::equal(kChanging,
                                       kGreenRoom,
                                       [](int left, int right) {
                                           return std::abs(left - right) <= 2;
                                       }) &&
                    mostly(kChanged, 2));
    // The farthest of as many rooms as have a picture at once is not kept from its
    // new one by its last.
    frame.probes.assign(16, {.half = {0.5F, 0.5F, 0.5F}, .intensity = 20000});
    for (std::size_t room = 0; room < 15; ++room) {
        frame.probes[room].environment = kMany + room;
        frame.probes[room].entity = 2 + room;
    }
    frame.probes[15] = kGreenRoomProbe;
    frame.probes[15].entity = 1;
    kNamed();
    frame.clusters.ranges = {0, 0, 0, 1};
    frame.clusters.indices = {15};
    static_cast<void>(drawnWhole(**framer, **made, frame, kMeshes, kTextures));
    frame.probes[15].environment = kBlue;
    const auto kFull = drawnWhole(**framer, **made, frame, kMeshes, kTextures);
    const std::array<int, 3> kFarthest = kFull.has_value() ? at(*kFull, kSide / 2, kSide / 2) : std::array<int, 3>{};
    print("the farthest of sixteen", kFarthest);
    RAWFRAME_EXPECT(mostly(kFarthest, 2));
    // The pictures of four rooms to come are there in the first frame that shows
    // them, though two a frame are drawn into cubes: the ball mirrors what is
    // behind the eye in the last of them, not its light from all around.
    constexpr std::size_t kNext = 4;
    frame.probes.clear();
    for (std::size_t room = 0; room < kNext; ++room) {
        frame.comingRooms.push_back(kMany + 16 + room);
    }
    kNamed();
    for (int drawnBefore = 0; drawnBefore < 6; ++drawnBefore) {
        static_cast<void>(kCenter(frame, false));
    }
    // No frame waits for one, be it on its way or not to be had.
    frame.comingRooms.push_back(kMissing);
    static_cast<void>(kCenter(frame, false));
    RAWFRAME_EXPECT((*made)->settled() && (*made)->lacking().things == 0);
    frame.probes.assign(kNext, kGreenRoomProbe);
    for (std::size_t room = 0; room < kNext; ++room) {
        frame.probes[room].environment = frame.comingRooms[room];
    }
    frame.comingRooms.clear();
    kNamed();
    frame.clusters.ranges = {0, 0, 0, 1};
    frame.clusters.indices = {kNext - 1};
    const std::array<int, 3> kCome = kCenter(frame, false);
    print("the last of the rooms that came", kCome);
    const auto kSettled = drawnWhole(**framer, **made, frame, kMeshes, kTextures);
    const std::array<int, 3> kStays = kSettled.has_value() ? at(*kSettled, kSide / 2, kSide / 2) : std::array<int, 3>{};
    print("and once all is there", kStays);
    RAWFRAME_EXPECT(kStays[1] > kStays[2] + 60 && std::ranges::equal(kCome, kStays, [](int left, int right) {
                        return std::abs(left - right) <= 2;
                    }));
    frame.probes = {kGreenRoomProbe};
    kNamed();
    // A dull one, which reflects nothing to speak of, is lit green there.
    SceneFrame dull = frame;
    dull.lights.sun = {0, 0, 0};
    dull.draws[0].material = 0;
    const std::array<int, 3> kLitGreen = kCenter(dull);
    print("lit by the green room", kLitGreen);
    RAWFRAME_EXPECT(mostly(kLitGreen, 1));
    // In a long low room whose middle is five meters to its right, what it
    // reflects behind the eye meets the room's back wall far to the left of
    // the room's middle, where its picture is blue: projected onto the box.
    const render_scene::SceneProbe kLowRoom{
        .position = {5, 0, -4}, .half = {6, 3, 1.5F}, .environment = kRoom, .intensity = 20000};
    frame.probes = {kLowRoom};
    kNamed();
    const std::array<int, 3> kProjected = kCenter(frame);
    print("projected", kProjected);
    RAWFRAME_EXPECT(mostly(kProjected, 2));
    // Both holding it, the first a point takes: the green room, then the
    // low room.
    frame.probes = {kGreenRoomProbe, kLowRoom};
    kNamed();
    const std::array<int, 3> kGreenFirst = kCenter(frame);
    frame.probes = {kLowRoom, kGreenRoomProbe};
    kNamed();
    const std::array<int, 3> kLowFirst = kCenter(frame);
    print("green first", kGreenFirst);
    print("low first", kLowFirst);
    RAWFRAME_EXPECT(mostly(kGreenFirst, 1) && mostly(kLowFirst, 2));
    // A probe whose box is well away, or whose picture is not held, is
    // passed over for the sky's: yellow behind the eye.
    const auto kYellow = [](const std::array<int, 3>& pixel) {
        return pixel[0] > 100 && pixel[1] > 100 && pixel[2] + 60 < pixel[1];
    };
    render_scene::SceneProbe away = kGreenRoomProbe;
    away.position = {20, 0, -4};
    frame.probes = {away};
    kNamed();
    const std::array<int, 3> kAway = kCenter(frame);
    render_scene::SceneProbe missing = kLowRoom;
    missing.environment = kMissing;
    frame.probes = {missing};
    kNamed();
    const std::array<int, 3> kSky = kCenter(frame, false);
    print("away", kAway);
    print("sky in its place", kSky);
    RAWFRAME_EXPECT(kYellow(kAway) && kYellow(kSky));
    // What a closed room lights hangs on where a wall faces: ten centimeters past
    // its side one that faces out of it shows the sky, and one that faces into it
    // the room, each whole; an open room fades there for both.
    const auto kWallOf = [&](float middle, std::uint32_t room) {
        frame.probes = {kGreenRoomProbe};
        frame.probes[0].position[2] = middle;
        frame.probes[0].room = room;
        kNamed();
        return kCenter(frame);
    };
    const std::array<int, 3> kOutOfOpen = kWallOf(-6.6F, 0);
    const std::array<int, 3> kOutOfClosed = kWallOf(-6.6F, 1);
    const std::array<int, 3> kIntoClosed = kWallOf(-0.4F, 1);
    print("out of an open room", kOutOfOpen);
    print("out of a closed one", kOutOfClosed);
    print("into it", kIntoClosed);
    RAWFRAME_EXPECT(kOutOfOpen != kSky && kOutOfClosed == kSky && kIntoClosed == kGreenRoom);
    // Where the room's wall behind is open, the sky's yellow is seen through it
    // over the edge of what stands there, and below the edge dark land; in a blue
    // hall, the hall, unless that was about it when its picture was taken.
    render_scene::SceneProbe opening = kGreenRoomProbe;
    opening.environment = kOpen;
    frame.probes = {opening};
    kNamed();
    frame.skyline.assign(render_scene::kSkylineWays, -1.0F);
    const std::array<int, 3> kOver = kCenter(frame);
    frame.skyline.assign(render_scene::kSkylineWays, 1.0F);
    const std::array<int, 3> kUnder = kCenter(frame);
    render_scene::SceneProbe hall = kGreenRoomProbe;
    hall.half = {9, 9, 9};
    hall.environment = kBlue;
    frame.probes = {opening, hall};
    kNamed();
    const std::array<int, 3> kInHall = kCenter(frame);
    opening.environment = kBothOpen;
    frame.probes = {opening, hall};
    kNamed();
    const std::array<int, 3> kFromBoth = kCenter(frame);
    print("in the hall", kInHall);
    print("out of both", kFromBoth);
    print("over the edge", kOver);
    print("under it", kUnder);
    RAWFRAME_EXPECT(kYellow(kOver) && kUnder[0] + 60 < kOver[0] && kUnder[1] + 60 < kOver[1] && mostly(kInHall, 2) &&
                    std::ranges::equal(kFromBoth, kUnder, [](int left, int right) {
                        return std::abs(left - right) <= 2;
                    }));
}

RAWFRAME_TEST(WhatTheSkyGivesIsApartFromHowItLooks) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    if (!made.has_value() || !framer.has_value()) {
        return;
    }
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    const std::shared_ptr<const texture::Texture> kCube =
        cubeOf({{{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}}});
    // Light from below the horizon alone, as over a town by night.
    const std::shared_ptr<const texture::Texture> kTown =
        cubeOf({{{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {1, 1, 1}, {0, 0, 0}, {0, 0, 0}}});
    constexpr std::uint64_t kTownsPicture = kPicture + 1;
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        return id == kPicture ? kCube : id == kTownsPicture ? kTown : nullptr;
    };
    // A white box below the middle: its top faces up, its front the eye.
    SceneFrame frame = facing(0, 0);
    frame.tonemapper = render_scene::Tonemapper::Linear;
    frame.dither = false;
    frame.lights.sky = {16000, 16000, 16000};
    frame.lights.ground = {16000, 16000, 16000};
    render_scene::SceneDraw box = scene_fixture::box(3, 1, {1, 1, 1, 1});
    box.model[13] = -2;
    frame.draws = {box};
    // A sky all clouds, which nothing but the sky lights, is as it looks too.
    frame.clouds = {.enabled = true, .cover = 1, .above = 1, .streaksAbove = 4};
    // The same with the sky's picture and without.
    for (const std::uint64_t kSky : {kPicture, std::uint64_t{0}}) {
        frame.lights.environment = kSky;
        const auto kLook = [&](float share, std::array<float, 3> above, std::array<float, 3> below) {
            frame.lights.skyShare = share;
            frame.lights.above = above;
            frame.lights.below = below;
            const auto kPixels = drawn(**framer, **made, frame, kMeshes, kTextures);
            RAWFRAME_EXPECT(kPixels.has_value());
            return std::array{kPixels.has_value() ? lightAt(*kPixels, 32, 8) : std::array<float, 3>{},
                              kPixels.has_value() ? lightAt(*kPixels, 32, 44) : std::array<float, 3>{},
                              kPixels.has_value() ? lightAt(*kPixels, 32, 56) : std::array<float, 3>{}};
        };
        const auto kWhole = kLook(1, {0, 0, 0}, {0, 0, 0});
        const auto kHalf = kLook(0.5F, {0, 0, 0}, {0, 0, 0});
        // Red from above, blue from below, and nothing of the sky's.
        const auto kGiven = kLook(0, {16000, 0, 0}, {0, 0, 16000});
        std::printf("sky %.3f, %.3f at half; top %.3f, %.3f; given: top %.3f %.3f %.3f, front %.3f %.3f %.3f\n",
                    kWhole[0][1],
                    kHalf[0][1],
                    kWhole[1][1],
                    kHalf[1][1],
                    kGiven[1][0],
                    kGiven[1][1],
                    kGiven[1][2],
                    kGiven[2][0],
                    kGiven[2][1],
                    kGiven[2][2]);
        RAWFRAME_EXPECT(kWhole[0] == kHalf[0] && kWhole[0] == kGiven[0]);
        RAWFRAME_EXPECT(kWhole[1][1] > 0.2F && std::abs(kHalf[1][1] - (0.5F * kWhole[1][1])) < 0.01F);
        // The top takes all of what is above; the front half of each.
        RAWFRAME_EXPECT(kGiven[1][0] > 0.2F && kGiven[1][1] < 0.01F && kGiven[1][2] < 0.01F);
        RAWFRAME_EXPECT(std::abs(kGiven[2][0] - (0.5F * kGiven[1][0])) < 0.02F &&
                        std::abs(kGiven[2][0] - kGiven[2][2]) < 0.01F);
        // Clouds that let a quarter of it by and give the other three themselves leave the
        // top as light as it was, and the sky as it looks.
        frame.lights.skyThrough = 0.25F;
        frame.lights.clouds = {12000, 12000, 12000};
        const auto kUnder = kLook(1, {0, 0, 0}, {0, 0, 0});
        std::printf("the top under clouds %.3f, without %.3f\n", kUnder[1][1], kWhole[1][1]);
        RAWFRAME_EXPECT(std::abs(kUnder[1][1] - kWhole[1][1]) < 0.01F && kUnder[0] == kWhole[0]);
        // Under a picture dark overhead they give the top as much, but for what it
        // mirrors, a tenth, and must not make the picture's light parts many times lighter
        // for it: the front has less than the top.
        frame.lights.environment = kSky == 0 ? 0 : kTownsPicture;
        const auto kNight = kLook(1, {0, 0, 0}, {0, 0, 0});
        std::printf("under clouds over a town: top %.3f, front %.3f\n", kNight[1][1], kNight[2][1]);
        RAWFRAME_EXPECT(kSky == 0 || (kNight[1][1] > 0.65F * kWhole[1][1] && kNight[1][1] < 0.76F * kWhole[1][1] &&
                                      kNight[2][1] < kNight[1][1]));
        frame.lights.skyThrough = 1;
        frame.lights.clouds = {0, 0, 0};
    }
}

RAWFRAME_TEST(TheSunsDiscIsAsWideAsItsAngle) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    if (!made.has_value() || !framer.has_value()) {
        return;
    }
    const std::shared_ptr<const texture::Texture> kCube =
        cubeOf({{{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}}});
    const render_scene_gpu::TextureSource kTextures = [&kCube](std::uint64_t id) {
        return id == kPicture ? kCube : nullptr;
    };
    SceneFrame frame = facing(0, 0);
    frame.tonemapper = render_scene::Tonemapper::Linear;
    frame.dither = false;
    frame.lights.sky = {2000, 2000, 2000};
    // Twenty degrees across, the most a sun is: 5.7 pixels from its middle
    // to its edge.
    frame.lights.sunWidth = 2 * std::tan(0.175F);
    frame.lights.toSun = {0, 0, -1};
    for (const std::uint64_t kSky : {kPicture, std::uint64_t{0}}) {
        frame.lights.environment = kSky;
        const auto kLook = [&](std::array<float, 3> disc, std::array<float, 3> halo) {
            frame.lights.disc = disc;
            frame.lights.halo = halo;
            frame.lights.haloSpread = 0.2F;
            const auto kPixels = drawn(**framer, **made, frame, {}, kTextures);
            RAWFRAME_EXPECT(kPixels.has_value());
            return kPixels.value_or(std::vector<std::byte>(std::size_t{kSide} * kSide * 4));
        };
        frame.lights.toSun = {0, 0, -1};
        const auto kBare = kLook({0, 0, 0}, {0, 0, 0});
        const auto kDisc = kLook({20000, 0, 0}, {0, 0, 0});
        const auto kGlow = kLook({0, 0, 0}, {0, 20000, 0});
        const float kMiddle = lightAt(kDisc, 32, 32)[0];
        const float kInside = lightAt(kDisc, 36, 32)[0];
        // A pixel's light over the bare sky's, and the glow's by its angle.
        const float kSeen = lightAt(kGlow, 42, 32)[1] - lightAt(kBare, 42, 32)[1];
        const float kAngle = std::atan(std::hypot(10.5F, 0.5F) / 32);
        const float kAsked = (lightAt(kGlow, 32, 32)[1] - lightAt(kBare, 32, 32)[1]) *
                             std::exp(-(2 * std::sin(kAngle / 2)) / 0.2F) / std::exp(-0.0221F / 0.2F);
        std::printf("disc: middle %.3f, inside %.3f, outside %d of %d; glow %.3f, asked %.3f\n",
                    kMiddle,
                    kInside,
                    at(kDisc, 40, 32)[0],
                    at(kBare, 40, 32)[0],
                    kSeen,
                    kAsked);
        // Dimmer to its edge, then nothing at once.
        RAWFRAME_EXPECT(kMiddle > 0.4F && kInside < kMiddle * 0.9F && kInside > kMiddle * 0.5F);
        RAWFRAME_EXPECT(at(kDisc, 40, 32) == at(kBare, 40, 32) && at(kDisc, 32, 24) == at(kBare, 32, 24));
        RAWFRAME_EXPECT(std::abs(kSeen - kAsked) < 0.01F);
        // Behind the eye it is not seen.
        frame.lights.toSun = {0, 0, 1};
        RAWFRAME_EXPECT(kLook({20000, 0, 0}, {0, 0, 0}) == kBare);
    }
    // Ten times past what a target holds it keeps its color, a low sun's orange: each
    // channel cut by itself it would be yellow, and its glare over all of a picture.
    frame = facing(0, 0);
    frame.lights.environment = 0;
    frame.lights.sky = {0, 0, 0};
    frame.lights.sunWidth = 2 * std::tan(0.175F);
    frame.lights.toSun = {0, 0, -1};
    constexpr float kMost = 65504 * 1.2F * 32768;
    frame.lights.disc = {10 * kMost, 6.1F * kMost, 2.5F * kMost};
    (*made)->capture();
    RAWFRAME_EXPECT(drawn(**framer, **made, frame, {}, kTextures).has_value());
    const auto kHeld = (*made)->captured().value_or(std::nullopt);
    RAWFRAME_EXPECT(kHeld.has_value());
    if (kHeld.has_value()) {
        const std::size_t kCenter = ((std::size_t{kSide} / 2 * kSide) + (kSide / 2)) * 3;
        const float kRed = kHeld->light[kCenter];
        std::printf("a sun past what is held: %.4f of it, 1 : %.3f : %.3f\n",
                    kRed / kMost,
                    kHeld->light[kCenter + 1] / kRed,
                    kHeld->light[kCenter + 2] / kRed);
        RAWFRAME_EXPECT(std::abs((kRed / kMost) - 1) < 0.01F &&
                        std::abs((kHeld->light[kCenter + 1] / kRed) - 0.61F) < 0.005F &&
                        std::abs((kHeld->light[kCenter + 2] / kRed) - 0.25F) < 0.005F);
    }
    // Air that lets a millionth by dims what the disc is, not what a target
    // holds of it: a sun far past that still dazzles through it.
    frame = facing(0, 0.5F);
    frame.tonemapper = render_scene::Tonemapper::Linear;
    frame.dither = false;
    frame.lights.sky = {0, 0, 0};
    frame.lights.sunWidth = 2 * std::tan(0.175F);
    frame.lights.toSun = {0, std::sin(0.5F), -std::cos(0.5F)};
    frame.lights.disc = {1e11F, 1e11F, 1e11F};
    frame.air = render_scene::airOf(render_scene::Fog{.mist = 60, .mistDepth = 100}, 0);
    const auto kThrough = drawn(**framer, **made, frame, {}, kTextures);
    RAWFRAME_EXPECT(kThrough.has_value());
    if (kThrough.has_value()) {
        std::printf("a sun through thick air: %.3f, beside it %.3f\n",
                    lightAt(*kThrough, 32, 32)[1],
                    lightAt(*kThrough, 32, 10)[1]);
        RAWFRAME_EXPECT(lightAt(*kThrough, 32, 32)[1] > 0.9F && lightAt(*kThrough, 32, 10)[1] < 0.1F);
    }
    // A veil of streaks leaves a noon's sun dazzling, and a closed cover hides it: no
    // brighter there than the cloud beside it.
    frame.air = {};
    frame.lights.disc = {2e9F, 2e9F, 2e9F};
    for (const bool kClosed : {false, true}) {
        frame.clouds = {.enabled = true, .cover = kClosed ? 1.0F : 0.0F, .streaks = 1, .above = 1, .streaksAbove = 4};
        const auto kClouded = drawn(**framer, **made, frame, {}, kTextures);
        RAWFRAME_EXPECT(kClouded.has_value());
        if (kClouded.has_value()) {
            const float kSun = lightAt(*kClouded, 32, 32)[1];
            const float kBeside = lightAt(*kClouded, 32, 10)[1];
            std::printf(
                "a sun behind %s: %.3f, beside it %.3f\n", kClosed ? "a closed cover" : "streaks", kSun, kBeside);
            RAWFRAME_EXPECT(kBeside < 0.1F && (kClosed ? kSun < 0.1F : kSun > 0.9F));
        }
    }
    // Heaps over a quarter of the sky leave three quarters of the sun, by one place and
    // the next.
    frame.lights.disc = {20000, 20000, 20000};
    const auto kSunBehind = [&](const render_scene::SceneClouds& clouds) {
        frame.clouds = clouds;
        const auto kSky = drawn(**framer, **made, frame, {}, kTextures);
        RAWFRAME_EXPECT(kSky.has_value());
        return kSky.has_value() ? lightAt(*kSky, 32, 32)[1] : 0.0F;
    };
    const float kClear = kSunBehind({});
    float comes = 0;
    constexpr int kPlaces = 40;
    for (int place = 0; place < kPlaces; ++place) {
        comes +=
            kSunBehind(
                {.enabled = true, .cover = 0.25F, .above = 1, .streaksAbove = 4, .place = {place * 3.7, place * 5.3}}) /
            kPlaces;
    }
    std::printf("a sun of %.2f through a quarter of heaps: %.2f\n", kClear, comes);
    RAWFRAME_EXPECT(kClear > 0.3F && comes > 0.6F * kClear && comes < 0.9F * kClear);
    // By the sky alone a cover is as bright as its heaps get of the sky's light.
    frame.lights.disc = {0, 0, 0};
    frame.lights.sky = {5000, 5000, 5000};
    const float kAll = kSunBehind({.enabled = true, .cover = 1, .above = 1, .streaksAbove = 4});
    const float kHalf = kSunBehind({.enabled = true, .cover = 1, .above = 1, .streaksAbove = 4, .heapsAround = 0.5F});
    std::printf("a cover by the sky's light alone: %.3f, by half of it: %.3f\n", kAll, kHalf);
    RAWFRAME_EXPECT(kAll > 0.05F && std::abs((kHalf / kAll) - 0.53F) < 0.05F);
    // A closed cover comes down to the horizon as grey as it is higher up, and no blue
    // sky shows under it.
    frame = facing(0, 0);
    frame.lights.sky = {1000, 2000, 5000};
    frame.clouds = {.enabled = true,
                    .cover = 1,
                    .above = 1,
                    .streaksAbove = 4,
                    .heapsSun = {40000, 40000, 40000},
                    .heapsAround = 0.35F,
                    .heapsSides = {0.28F, 1}};
    const auto kClosedLow = drawn(**framer, **made, frame, {}, kTextures);
    RAWFRAME_EXPECT(kClosedLow.has_value());
    if (kClosedLow.has_value()) {
        const std::array<float, 3> kLow = lightAt(*kClosedLow, 32, 31);
        const std::array<float, 3> kUp = lightAt(*kClosedLow, 32, 16);
        std::printf(
            "a closed cover by the horizon: %.3f %.3f, higher up %.3f %.3f\n", kLow[0], kLow[2], kUp[0], kUp[2]);
        RAWFRAME_EXPECT(kUp[0] > 0.02F && std::abs((kLow[2] / kLow[0]) - (kUp[2] / kUp[0])) < 0.3F);
        // Streaks over it do not show, a hundred times as bright.
        frame.clouds.streaks = 1;
        frame.clouds.streaksSun = {4e6F, 4e6F, 4e6F};
        const auto kStreaked = drawn(**framer, **made, frame, {}, kTextures);
        RAWFRAME_EXPECT(kStreaked.has_value() && lightAt(*kStreaked, 32, 16) == kUp &&
                        lightAt(*kStreaked, 32, 31) == kLow);
        frame.clouds.streaks = 0;
    }
    // Neither does a low sun shine through it, as bright as it is; half a cover lets half
    // of a dim one by.
    const auto kLowSun = [&](float cover, float light) {
        constexpr float kUpBy = 0.0524F;
        frame.tonemapper = render_scene::Tonemapper::Linear;
        frame.lights.sunWidth = 2 * std::tan(0.175F);
        frame.lights.toSun = {0, std::sin(kUpBy), -std::cos(kUpBy)};
        frame.lights.disc = {light, light, light};
        frame.clouds.cover = cover;
        frame.clouds.enabled = cover > 0;
        frame.lights.sky = {0, 0, 0};
        frame.clouds.heapsSun = {0, 0, 0};
        const auto kSky = drawn(**framer, **made, frame, {}, kTextures);
        RAWFRAME_EXPECT(kSky.has_value());
        return kSky.has_value() ? lightAt(*kSky, 32, 30)[1] : 1.0F;
    };
    const float kBare = kLowSun(0, 20000);
    const float kShut = kLowSun(1, 2e9F);
    const float kBroken = kLowSun(0.5F, 20000);
    std::printf("a sun at three degrees: %.3f, behind half a cover %.3f, a brighter one behind a closed %.3f\n",
                kBare,
                kBroken,
                kShut);
    RAWFRAME_EXPECT(kBare > 0.2F && kShut < 0.01F && kBroken > 0.25F * kBare && kBroken < 0.75F * kBare);
}

RAWFRAME_TEST(ASkyBetweenTwoPicturesIsTheirMix) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    if (!made.has_value() || !framer.has_value()) {
        return;
    }
    constexpr std::uint64_t kNext = 0x7d0be3f5a16c2948ULL;
    // Each face its own light, so a face or a turn mixed up shows; the
    // second twice as wide as the first and of more levels.
    const std::array<std::array<float, 3>, 6> kFrom = {
        {{0.8F, 0, 0}, {0.4F, 0, 0}, {0, 0.8F, 0}, {0, 0.4F, 0}, {0, 0, 0.8F}, {0, 0, 0.4F}}};
    const std::array<std::array<float, 3>, 6> kTo = {
        {{0, 0.4F, 0}, {0, 0.8F, 0}, {0.6F, 0, 0}, {0.2F, 0, 0}, {0.8F, 0.4F, 0}, {0.4F, 0.8F, 0}}};
    const std::shared_ptr<const texture::Texture> kFirst = cubeOf(kFrom);
    auto wider = std::make_shared<texture::Texture>(*cubeOf(kTo));
    const texture::Level kSmall = wider->levels.front();
    texture::Level wide{.width = 8, .height = 8};
    for (std::size_t face = 0; face < 6; ++face) {
        const auto kFace = kSmall.bytes.begin() + static_cast<std::ptrdiff_t>(face * 128);
        for (std::size_t copies = 0; copies < 4; ++copies) {
            wide.bytes.insert(wide.bytes.end(), kFace, kFace + 128);
        }
    }
    wider->levels.insert(wider->levels.begin(), std::move(wide));
    const std::shared_ptr<const texture::Texture> kSecond = wider;
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        return id == kPicture ? kFirst : id == kNext ? kSecond : nullptr;
    };
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    // The sky each way, and a white ball in it lit by it alone.
    constexpr float kTurn = std::numbers::pi_v<float> / 2;
    constexpr std::array<std::array<float, 2>, 6> kWays = {
        {{-kTurn, 0}, {kTurn, 0}, {0, 1.5F}, {0, -1.5F}, {2 * kTurn, 0}, {0, 0}}};
    const auto kLook = [&](std::size_t way, float share, bool ball) {
        SceneFrame frame = facing(kWays[way][0], kWays[way][1]);
        frame.tonemapper = render_scene::Tonemapper::Linear;
        frame.dither = false;
        frame.lights.nextEnvironment = kNext;
        frame.lights.nextShare = share;
        if (ball) {
            frame.draws = {scene_fixture::box(3, 1.5F, {1, 1, 1, 1}, render_scene::kSphere)};
        }
        // The first frames may lack the skies' pipeline and show one
        // picture alone.
        auto pixels = drawn(**framer, **made, frame, kMeshes, kTextures);
        for (int tries = 0; tries < 1000 && !(*made)->settled(); ++tries) {
            pixels = drawn(**framer, **made, frame, kMeshes, kTextures);
        }
        RAWFRAME_EXPECT(pixels.has_value());
        return pixels.has_value() ? lightAt(*pixels, 32, 32) : std::array<float, 3>{};
    };
    for (std::size_t way = 0; way < kWays.size(); ++way) {
        const std::array<float, 3> kHere = kLook(way, 0, false);
        const std::array<float, 3> kThere = kLook(way, 1, false);
        const std::array<float, 3> kBetween = kLook(way, 0.25F, false);
        std::printf("way %zu: %.3f %.3f %.3f to %.3f %.3f %.3f, a quarter %.3f %.3f %.3f\n",
                    way,
                    kHere[0],
                    kHere[1],
                    kHere[2],
                    kThere[0],
                    kThere[1],
                    kThere[2],
                    kBetween[0],
                    kBetween[1],
                    kBetween[2]);
        for (std::size_t channel = 0; channel < 3; ++channel) {
            // The picture's own colors, by its light over the exposure's
            // and the scale that puts middle grey where AgX does.
            const float kUnit = 1.03614F * 20000 / (1.2F * 32768);
            RAWFRAME_EXPECT(std::abs(kHere[channel] - (kFrom[way][channel] * kUnit)) < 0.01F &&
                            std::abs(kThere[channel] - (kTo[way][channel] * kUnit)) < 0.01F);
            RAWFRAME_EXPECT(std::abs(kBetween[channel] - std::lerp(kHere[channel], kThere[channel], 0.25F)) < 0.01F);
        }
    }
    // A ball's light is the mix of its light in each; and the sky goes on
    // from where it was, whichever share came before.
    const std::array<float, 3> kLit = kLook(5, 0, true);
    const std::array<float, 3> kLitThere = kLook(5, 1, true);
    for (const float kShare : {0.75F, 0.25F}) {
        const std::array<float, 3> kLitBetween = kLook(5, kShare, true);
        std::printf("the ball: %.3f to %.3f, at %.2f %.3f\n", kLit[1], kLitThere[1], kShare, kLitBetween[1]);
        for (std::size_t channel = 0; channel < 3; ++channel) {
            RAWFRAME_EXPECT(std::abs(kLitBetween[channel] - std::lerp(kLit[channel], kLitThere[channel], kShare)) <
                            0.01F);
        }
    }
}

RAWFRAME_TEST(AClearSkyIsDrawnAsItsDomesHaveIt) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    if (!made.has_value() || !framer.has_value()) {
        return;
    }
    // The sun to the west of north, and lower the second time, which draws the sky anew; and
    // so does another haze, though the sun has all but stood. Clouds then leave half of the
    // sky's light to the land, which is drawn so, and the sky behind them as it was.
    render_scene::SkyKeeper keeper;
    constexpr float kUnit = 1.03614F * 20000 / (1.2F * 32768);
    for (const auto& [kHigh, kHaze] : {std::pair{0.35F, 0.1F}, std::pair{0.05F, 0.1F}, std::pair{0.0504F, 0.3F}}) {
        render_scene::SceneSky sky;
        for (int frame = 0; frame < 2000 && sky.haze != kHaze; ++frame) {
            sky = keeper.about(kHaze, {-0.6F * std::cos(kHigh), std::sin(kHigh), -0.8F * std::cos(kHigh)});
        }
        const std::array<float, 3> kMean = meanOf(sky);
        sky.by = {0.3F / kMean[0], 0.3F / kMean[1], 0.3F / kMean[2]};
        sky.night = {0, 0, 0.1F};
        sky.ground = {0.1F, 0.2F, 0.3F};
        const auto kLook = [&](float yaw, float pitch) {
            SceneFrame frame = facing(yaw, pitch);
            frame.tonemapper = render_scene::Tonemapper::Linear;
            frame.dither = false;
            frame.lights.environment = 0;
            frame.lights.clear = sky;
            frame.lights.skyThrough = kHaze == 0.3F ? 0.5F : 1.0F;
            auto pixels = drawn(**framer, **made, frame, {}, {});
            for (int tries = 0; tries < 1000 && !(*made)->settled(); ++tries) {
                pixels = drawn(**framer, **made, frame, {}, {});
            }
            RAWFRAME_EXPECT(pixels.has_value());
            return pixels.has_value() ? lightAt(*pixels, 32, 32) : std::array<float, 3>{};
        };
        // Toward the sun and away from it, overhead, aside, and the ground.
        for (const auto& [kYaw, kPitch] : {std::pair{0.6435F, 0.9F},
                                           std::pair{0.6435F, 0.3F},
                                           std::pair{3.7851F, 0.2F},
                                           std::pair{2.2F, 1.4F},
                                           std::pair{-0.9F, 0.5F},
                                           std::pair{0.5F, -0.6F}}) {
            // The pixel read lies half a one to the right of the view's middle and under it,
            // most of a degree, which shows next to the sun.
            constexpr float kHalf = 1.0F / 64;
            const float kAhead = std::cos(kPitch) + (kHalf * std::sin(kPitch));
            const float kLong = std::sqrt(1 + (2 * kHalf * kHalf));
            const std::array<float, 3> kGiven =
                seenIn(sky,
                       {((-std::sin(kYaw) * kAhead) + (kHalf * std::cos(kYaw))) / kLong,
                        (std::sin(kPitch) - (kHalf * std::cos(kPitch))) / kLong,
                        ((-std::cos(kYaw) * kAhead) - (kHalf * std::sin(kYaw))) / kLong});
            const std::array<float, 3> kShown = kLook(kYaw, kPitch);
            std::printf("sun %.2f up, yaw %.2f pitch %.2f: %.3f %.3f %.3f of %.3f %.3f %.3f\n",
                        kHigh,
                        kYaw,
                        kPitch,
                        kShown[0],
                        kShown[1],
                        kShown[2],
                        kGiven[0] * kUnit,
                        kGiven[1] * kUnit,
                        kGiven[2] * kUnit);
            const float kLeft = kHaze == 0.3F && kPitch < 0 ? 0.5F : 1.0F;
            for (std::size_t channel = 0; channel < 3; ++channel) {
                const float kLight = std::min(kGiven[channel] * kLeft * kUnit, 1.0F);
                RAWFRAME_EXPECT(std::abs(kShown[channel] - kLight) < 0.01F + (0.03F * kLight));
            }
        }
    }
    // A turn of a hundredth of a degree: the sky of a day is not drawn again for it, nor
    // that of a night; that of a dusk is. Twice the light beside it tells the two.
    for (const auto& [kHigh, kAgain] : {std::pair{20.0F, false}, std::pair{-6.0F, true}, std::pair{-19.0F, false}}) {
        const auto kOverhead = [&](float degrees, float by) {
            const float kUp = degrees * std::numbers::pi_v<float> / 180;
            render_scene::SceneSky sky = keeper.about(0.3F, {0, std::sin(kUp), -std::cos(kUp)});
            const std::array<float, 3> kMean = meanOf(sky);
            sky.by = {by / kMean[0], by / kMean[1], by / kMean[2]};
            SceneFrame frame = facing(2.2F, 1.4F);
            frame.tonemapper = render_scene::Tonemapper::Linear;
            frame.dither = false;
            frame.lights.environment = 0;
            frame.lights.clear = sky;
            const auto kPixels = drawn(**framer, **made, frame, {}, {});
            RAWFRAME_EXPECT(kPixels.has_value());
            return kPixels.has_value() ? lightAt(*kPixels, 32, 32)[2] : 0.0F;
        };
        const float kFirst = kOverhead(kHigh, 0.2F);
        const float kThen = kOverhead(kHigh - 0.01F, 0.4F);
        std::printf("sun %.0f degrees up: %.3f, and a hundredth lower %.3f\n", kHigh, kFirst, kThen);
        RAWFRAME_EXPECT(kFirst > 0.02F && std::abs((kThen / kFirst) - (kAgain ? 2.0F : 1.0F)) < 0.1F);
    }
}

RAWFRAME_TEST(AChangedPictureOfASkyBetweenTwoIsMixedAgainOnceItIsHeld) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    if (!made.has_value() || !framer.has_value()) {
        return;
    }
    // Pictures too big for the uploads of one frame, of one color each.
    const auto kBig = [](std::size_t channel) {
        constexpr std::uint32_t kPictureSide = 704;
        texture::Texture picture{.format = texture::Format::Rgba16Float, .faces = 6};
        texture::Level level{.width = kPictureSide, .height = kPictureSide};
        level.bytes.assign(std::size_t{kPictureSide} * kPictureSide * 6 * 8, std::byte{0});
        const std::uint16_t kOne = base::halfOf(1);
        for (std::size_t at = channel * 2; at < level.bytes.size(); at += 8) {
            level.bytes[at] = static_cast<std::byte>(kOne & 0xFFU);
            level.bytes[at + 1] = static_cast<std::byte>(kOne >> 8U);
        }
        picture.levels.push_back(std::move(level));
        return std::make_shared<const texture::Texture>(std::move(picture));
    };
    constexpr std::uint64_t kNext = 0x51c0ffee00000002ULL;
    const std::shared_ptr<const texture::Texture> kRed = kBig(0);
    std::shared_ptr<const texture::Texture> next = kBig(1);
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) -> std::shared_ptr<const texture::Texture> {
        return id == kPicture ? kRed : id == kNext ? next : nullptr;
    };
    SceneFrame frame = facing(0, 0);
    frame.tonemapper = render_scene::Tonemapper::Linear;
    frame.dither = false;
    frame.lights.nextEnvironment = kNext;
    frame.lights.nextShare = 0.5F;
    const auto kSettled = [&] {
        auto pixels = drawn(**framer, **made, frame, {}, kTextures);
        std::uint32_t frames = 1;
        for (; frames < 1000 && !(*made)->settled(); ++frames) {
            pixels = drawn(**framer, **made, frame, {}, kTextures);
        }
        const std::array<float, 3> kSeen = pixels.has_value() ? lightAt(*pixels, 32, 32) : std::array<float, 3>{};
        std::printf("after %u frames %.3f %.3f %.3f\n", frames, kSeen[0], kSeen[1], kSeen[2]);
        return kSeen;
    };
    const std::array<float, 3> kGreen = kSettled();
    RAWFRAME_EXPECT(kGreen[0] > 0.1F && std::abs(kGreen[0] - kGreen[1]) < 0.01F && kGreen[2] < 0.01F);
    // The second picture changes and takes some frames to arrive.
    next = kBig(2);
    const std::array<float, 3> kBlue = kSettled();
    RAWFRAME_EXPECT(kBlue[0] > 0.1F && std::abs(kBlue[0] - kBlue[2]) < 0.01F && kBlue[1] < 0.01F);
}

RAWFRAME_TEST(AProbesPictureHoldsTheSkyAsSurfacesReflectIt) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    if (!made.has_value() || !framer.has_value()) {
        return;
    }
    const std::shared_ptr<const texture::Texture> kCube =
        cubeOf({{{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}}});
    const render_scene_gpu::TextureSource kTextures = [&kCube](std::uint64_t id) {
        return id == kPicture ? kCube : nullptr;
    };
    for (const std::uint64_t kSky : {kPicture, std::uint64_t{0}}) {
        SceneFrame frame = facing(0, 0);
        frame.tonemapper = render_scene::Tonemapper::Linear;
        frame.dither = false;
        frame.lights.environment = kSky;
        frame.lights.sky = {16000, 16000, 16000};
        const auto kLook = [&](const SceneFrame& seen) {
            const auto kPixels = drawn(**framer, **made, seen, {}, kTextures);
            RAWFRAME_EXPECT(kPixels.has_value());
            return kPixels.has_value() ? lightAt(*kPixels, 32, 32)[1] : 0.0F;
        };
        const float kBare = kLook(frame);
        // With a sun in the middle of the view, and half of the sky's light
        // for the surfaces.
        frame.lights.skyShare = 0.5F;
        frame.lights.toSun = {0, 0, -1};
        frame.lights.sunWidth = 0.1F;
        frame.lights.disc = {30000, 30000, 30000};
        frame.lights.halo = {30000, 30000, 30000};
        frame.lights.haloSpread = 0.2F;
        const float kSeen = kLook(frame);
        render_scene::asReflected(frame);
        const float kReflected = kLook(frame);
        std::printf("the sky %.3f, with a sun %.3f, in a probe's picture %.3f\n", kBare, kSeen, kReflected);
        RAWFRAME_EXPECT(kBare > 0.2F && kSeen > kBare * 1.5F && std::abs(kReflected - (0.5F * kBare)) < 0.01F);
    }
}

RAWFRAME_TEST(TheAirOfARoomHasTheRoomsLight) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    if (!made.has_value() || !framer.has_value()) {
        return;
    }
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    const std::shared_ptr<const texture::Texture> kGreen =
        cubeOf({{{0, 1, 0}, {0, 1, 0}, {0, 1, 0}, {0, 1, 0}, {0, 1, 0}, {0, 1, 0}}});
    const std::shared_ptr<const texture::Texture> kBlue =
        cubeOf({{{0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}}});
    // As many green pictures more as there are cubes, and a blue one.
    constexpr std::uint64_t kMost = 16;
    constexpr std::uint64_t kOther = kPicture + kMost + 1;
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        return id == kOther ? kBlue : id >= kPicture && id < kOther ? kGreen : nullptr;
    };
    // A black wall a hundred meters off through a haze that a red sky and
    // ground light, and green rooms.
    constexpr float kLight = 15000;
    SceneFrame frame = facing(0, 0);
    frame.tonemapper = render_scene::Tonemapper::Linear;
    frame.dither = false;
    frame.lights.environment = 0;
    frame.lights.sky = {kLight, 0, 0};
    frame.lights.ground = {kLight, 0, 0};
    frame.air = render_scene::airOf(render_scene::Fog{.visibility = 200}, 0);
    render_scene::MaterialBlob unlit = render_scene::noMaterial();
    unlit[render_scene::kFlagsAt] = 1;
    frame.materials = {unlit};
    frame.draws = {box(200, 100, {0, 0, 0, 1})};
    const auto kSeen = [&](std::vector<render_scene::SceneProbe> rooms) {
        const bool kRoomed = !rooms.empty();
        frame.probes = std::move(rooms);
        const auto kPixels =
            kRoomed
                ? drawnWith(
                      **framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::probesDrawn, kTextures)
                : drawn(**framer, **made, frame, kMeshes, kTextures);
        RAWFRAME_EXPECT(kPixels.has_value());
        return kPixels.has_value() ? lightAt(*kPixels, kSide / 2, kSide / 2) : std::array<float, 3>{};
    };
    const auto kRoom = [](float middle, float half, std::uint64_t picture = kPicture) {
        return render_scene::SceneProbe{
            .position = {0, 0, -middle}, .half = {half, half, half}, .environment = picture, .intensity = kLight};
    };
    // A far one of each picture before the one the way goes through.
    std::vector<render_scene::SceneProbe> many;
    for (std::uint64_t at = 1; at <= kMost; ++at) {
        many.push_back(kRoom(200 + (static_cast<float>(at) * 10), 5, kPicture + at));
    }
    many.push_back(kRoom(50, 20));
    const auto kPasses = [&frame](float meters) {
        return std::exp(-frame.air.extinction[0] * meters);
    };
    // Two pictures get their cubes a frame, and none is whole before all
    // sixteen near it have theirs.
    frame.probes = many;
    std::uint64_t frames = 0;
    for (; frames < 1000 && (frames == 0 || !(*made)->settled()); ++frames) {
        static_cast<void>(drawn(**framer, **made, frame, kMeshes, kTextures));
    }
    RAWFRAME_EXPECT(frames >= kMost / 2 && frames < 1000);
    const std::array<float, 3> kOpen = kSeen({});
    const float kWhole = kOpen[0] / (1 - kPasses(100));
    // Six coaches in a green tunnel round the eye, each of a light of its own.
    std::vector<render_scene::SceneProbe> train;
    float coached = 0;
    for (int at = 0; at < 6; ++at) {
        const float kMiddle = 20 + (static_cast<float>(at) * 10);
        train.push_back(kRoom(kMiddle, 3, kOther));
        train.back().intensity += static_cast<float>(at);
        coached += kPasses(kMiddle - 3) - kPasses(kMiddle + 3);
    }
    train.push_back(kRoom(50, 55));
    // A bore of nine rooms in a row, and the open air past it.
    std::vector<render_scene::SceneProbe> bore;
    for (int at = 0; at < 9; ++at) {
        bore.push_back(kRoom(4 + (static_cast<float>(at) * 10), 5));
        bore.back().intensity += static_cast<float>(at);
    }
    // And another room some way on.
    std::vector<render_scene::SceneProbe> beyond = bore;
    beyond.push_back(kRoom(97, 2, kOther));
    // As many rooms as a view has, one after another in the open air.
    std::vector<render_scene::SceneProbe> apart;
    float shut = 0;
    for (int at = 0; at < 32; ++at) {
        const float kMiddle = 3 + (static_cast<float>(at) * 3);
        apart.push_back(kRoom(kMiddle, 1));
        apart.back().half = {5, 5, 1};
        apart.back().intensity += static_cast<float>(at);
        shut += kPasses(kMiddle - 1) - kPasses(kMiddle + 1);
    }
    // Six coaches in a bore of twelve rooms that each reach a little into the next,
    // the eye in the first of them, the smallest there.
    std::vector<render_scene::SceneProbe> ride;
    float ridden = 1 - kPasses(3.9F);
    ride.push_back(kRoom(0, 3.9F, kOther));
    for (int at = 1; at < 6; ++at) {
        const float kMiddle = static_cast<float>(at) * 9;
        ride.push_back(kRoom(kMiddle, 4, kOther));
        ride.back().intensity += static_cast<float>(at);
        ridden += kPasses(kMiddle - 4) - kPasses(kMiddle + 4);
    }
    for (int at = 0; at < 12; ++at) {
        ride.push_back(kRoom(4 + (static_cast<float>(at) * 9), 5));
        ride.back().intensity += static_cast<float>(at);
    }
    // A hall that sixteen small rooms stand in, and one in a room, both of so
    // nearly the light of the hall round them that a pixel passes the first over.
    std::vector<render_scene::SceneProbe> hall;
    float small = 0;
    for (int at = 0; at < 16; ++at) {
        const float kMiddle = 5 + (static_cast<float>(at) * 6);
        hall.push_back(kRoom(kMiddle, 1.5F, kOther));
        hall.back().intensity += static_cast<float>(at);
        small += kPasses(kMiddle - 1.5F) - kPasses(kMiddle + 1.5F);
    }
    hall.push_back(kRoom(50, 60));
    std::vector<render_scene::SceneProbe> within = {kRoom(50, 20), kRoom(50, 5), kRoom(50, 60)};
    within[0].intensity *= 1.0007F;
    within[1].intensity *= 1.0014F;
    // The eye in a room and the wall in another, two that lie in one
    // another, one past the wall, and two that share a part with open air
    // before and behind.
    struct Case {
        std::vector<render_scene::SceneProbe> rooms;
        float green;
        float blue = 0;
    };
    const std::vector<Case> kCases = {
        {{kRoom(0, 40), kRoom(100, 30)}, 1 - kPasses(40) + kPasses(70) - kPasses(100)},
        {{kRoom(50, 60), kRoom(50, 60)}, 1 - kPasses(100)},
        {{kRoom(200, 40)}, 0},
        // Turned a quarter, its short side lies along the way.
        {{{.position = {0, 0, -50},
           .turn = {0, 0.70710678F, 0, 0.70710678F},
           .half = {20, 60, 60},
           .environment = kPicture,
           .intensity = kLight}},
         kPasses(30) - kPasses(70)},
        {{kRoom(40, 20), kRoom(60, 20)}, kPasses(20) - kPasses(80)},
        // A closet in a hall, and one the hall goes before.
        {{kRoom(50, 10, kOther), kRoom(50, 30)},
         kPasses(20) - kPasses(40) + kPasses(60) - kPasses(80),
         kPasses(40) - kPasses(60)},
        {{kRoom(50, 30), kRoom(50, 10, kOther)}, kPasses(20) - kPasses(80)},
        {many, kPasses(30) - kPasses(70)},
        {train, 1 - kPasses(100) - coached, coached},
        {bore, 1 - kPasses(89)},
        {beyond, 1 - kPasses(89), kPasses(95) - kPasses(99)},
        {apart, shut},
        {ride, 1 - kPasses(100) - ridden, ridden},
        {hall, 1 - kPasses(100) - small, small},
        {within, 1 - kPasses(100)},
        // Three that all reach into one another, and one in
        // one in one.
        {{kRoom(30, 20), kRoom(40, 20, kOther), kRoom(50, 20)},
         kPasses(10) - kPasses(50) + kPasses(60) - kPasses(70),
         kPasses(50) - kPasses(60)},
        {{kRoom(50, 5), kRoom(50, 20, kOther), kRoom(50, 40)},
         kPasses(10) - kPasses(30) + kPasses(45) - kPasses(55) + kPasses(70) - kPasses(90),
         kPasses(30) - kPasses(45) + kPasses(55) - kPasses(70)}};
    RAWFRAME_EXPECT(kOpen[0] > 0.1F && kOpen[0] < 0.9F && kOpen[1] < 0.004F);
    for (const Case& kCase : kCases) {
        const std::array<float, 3> kPixel = kSeen(kCase.rooms);
        const float kRed = kWhole * (1 - kPasses(100) - kCase.green - kCase.blue);
        RAWFRAME_EXPECT(std::abs(kPixel[0] - kRed) < 0.01F && std::abs(kPixel[1] - (kWhole * kCase.green)) < 0.01F &&
                        std::abs(kPixel[2] - (kWhole * kCase.blue)) < 0.01F);
    }
    // Each into all before it: past what a way may ask the smallest are left out.
    std::vector<render_scene::SceneProbe> tangled;
    for (int at = 0; at < 32; ++at) {
        tangled.push_back(kRoom(40 + static_cast<float>(at), 30));
    }
    const std::uint64_t kBefore = (*made)->statistics().airRoomsLeftOut;
    static_cast<void>(kSeen(tangled));
    RAWFRAME_EXPECT(kBefore == 0 && (*made)->statistics().airRoomsLeftOut >= 27);
    // A closet of next to no air in the hall the eye is in, which a picture opened
    // six stops for the dark shows all the same.
    frame.air = render_scene::airOf(render_scene::Fog{.visibility = 20000}, 0);
    frame.exposure -= 6;
    const float kThin = kWhole * 64 * (kPasses(49) - kPasses(51));
    RAWFRAME_EXPECT(std::abs(kSeen({kRoom(50, 1, kOther), kRoom(0, 120)})[2] - kThin) < kThin / 4);
}
