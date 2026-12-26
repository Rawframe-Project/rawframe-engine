// A room lit by place on any adapter: a white panel at any point of a room
// with a window takes what the same volume gives there in plain code, however
// the room is turned; its probe's picture gives what the walls do; a room in a
// closed one takes nothing of the sky; and one that sees all of the sky takes
// what is under none.

#include "fixture.h"
#include "rawframe/light_volume/volume.h"

#include <utility>

using namespace rawframe;
using namespace rawframe::scene_fixture;

namespace {

using light_volume::Vector3;

/// `way` turned by the quaternion `turn`.
Vector3 turned(const std::array<float, 4>& turn, const Vector3& way) {
    const auto kCross = [](const Vector3& a, const Vector3& b) {
        return Vector3{(a[1] * b[2]) - (a[2] * b[1]), (a[2] * b[0]) - (a[0] * b[2]), (a[0] * b[1]) - (a[1] * b[0])};
    };
    const Vector3 kAxis = {turn[0], turn[1], turn[2]};
    const Vector3 kOnce = kCross(kAxis, way);
    const Vector3 kTwice = kCross(kAxis, kOnce);
    return {way[0] + (2 * ((turn[3] * kOnce[0]) + kTwice[0])),
            way[1] + (2 * ((turn[3] * kOnce[1]) + kTwice[1])),
            way[2] + (2 * ((turn[3] * kOnce[2]) + kTwice[2]))};
}

/// A room four meters wide each way round the origin, all wall but for its
/// side at +X, which is open.
std::shared_ptr<const light_volume::Volume> openAtItsSide() {
    std::vector<light_volume::Face> faces;
    const auto kWall = [&faces](const Vector3& a, const Vector3& b, const Vector3& c, const Vector3& d) {
        faces.push_back({{a, b, c}});
        faces.push_back({{a, c, d}});
    };
    kWall({-2, -2, -2}, {-2, -2, 2}, {2, -2, 2}, {2, -2, -2});
    kWall({-2, 2, -2}, {2, 2, -2}, {2, 2, 2}, {-2, 2, 2});
    kWall({-2, -2, -2}, {-2, 2, -2}, {-2, 2, 2}, {-2, -2, 2});
    kWall({-2, -2, -2}, {2, -2, -2}, {2, 2, -2}, {-2, 2, -2});
    kWall({-2, -2, 2}, {-2, 2, 2}, {2, 2, 2}, {2, -2, 2});
    return std::make_shared<const light_volume::Volume>(
        light_volume::volumeOf(light_volume::Tracer{faces}, {}, {2, 2, 2}, 0.5F));
}

} // namespace

RAWFRAME_TEST(ARoomIsLitByWhatItsPlacesSeeOfTheSky) {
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
    constexpr std::uint64_t kGreen = 0x7c2d5e18a94b03f1ULL;
    const auto kGreenCube = cubeOf({{{0, 1, 0}, {0, 1, 0}, {0, 1, 0}, {0, 1, 0}, {0, 1, 0}, {0, 1, 0}}});
    constexpr std::uint64_t kEvening = 0x2b91f0c76de3485aULL;
    const auto kEveningCube = cubeOf({{{2, 1, 0.5F},
                                       {0.4F, 0.5F, 0.8F},
                                       {0.3F, 0.6F, 1.5F},
                                       {0.5F, 0.3F, 0.1F},
                                       {1, 0.8F, 0.6F},
                                       {0.5F, 0.6F, 0.8F}}});
    // One side a hundred times as bright as the rest, as at a tunnel's mouth.
    constexpr std::uint64_t kMouth = 0x91e4c7025bd8f36dULL;
    const auto kMouthCube = cubeOf({{{0.02F, 0.02F, 0.02F},
                                     {0.02F, 0.02F, 0.02F},
                                     {2, 2, 2},
                                     {0.02F, 0.02F, 0.02F},
                                     {0.02F, 0.02F, 0.02F},
                                     {0.02F, 0.02F, 0.02F}}});
    // All window: nothing of it is the picture's own.
    constexpr std::uint64_t kGlazed = 0x3a6fd2b4817ce059ULL;
    const auto kGlazedCube = cubeOf({}, 0);
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) -> std::shared_ptr<const texture::Texture> {
        return id == kGreen     ? kGreenCube
               : id == kEvening ? kEveningCube
               : id == kMouth   ? kMouthCube
               : id == kGlazed  ? kGlazedCube
                                : nullptr;
    };
    // A white panel that reflects nothing, 0.8 meters ahead and facing the
    // eye, under a sky three times as bright as the ground.
    constexpr Vector3 kPanel = {0, 0, -0.8F};
    render_scene::SceneFrame frame = looking();
    frame.tonemapper = render_scene::Tonemapper::Linear;
    frame.dither = false;
    frame.shadows.count = 0;
    frame.lights.sun = {0, 0, 0};
    frame.lights.sky = {15000, 15000, 15000};
    frame.lights.ground = {5000, 5000, 5000};
    render_scene::MaterialBlob matte = render_scene::noMaterial();
    matte[4] = matte[5] = matte[6] = 0;
    render_scene::MaterialBlob mirror = matte;
    mirror[3] = 1;
    mirror[7] = 0;
    frame.materials = {matte};
    frame.draws = {box(1, 0.2F, {1, 1, 1, 1})};
    frame.clusters = {.tilesX = 1, .tilesY = 1, .slices = 1};
    const auto kSeen = [&](std::vector<render_scene::SceneProbe> rooms, bool placed) {
        frame.probes = std::move(rooms);
        frame.clusters.ranges = {0, 0, 0, static_cast<std::uint32_t>(frame.probes.size())};
        frame.clusters.indices.clear();
        for (std::uint32_t at = 0; at < frame.probes.size(); ++at) {
            frame.clusters.indices.push_back(at);
        }
        const auto kPixels = placed ? drawnWith(**framer,
                                                **made,
                                                frame,
                                                kMeshes,
                                                &render_scene_gpu::RendererStatistics::roomsLitByPlace,
                                                kTextures)
                                    : drawn(**framer, **made, frame, kMeshes, kTextures);
        RAWFRAME_EXPECT(kPixels.has_value());
        return kPixels.has_value() ? lightAt(*kPixels, kSide / 2, kSide / 2) : std::array<float, 3>{};
    };
    // Under the open sky it takes the mean of both.
    const float kOpen = kSeen({}, false)[1] / 10000;
    std::printf("under the open sky %.3f\n", kOpen * 10000);
    RAWFRAME_EXPECT(kOpen * 10000 > 0.05F && kOpen * 10000 < 0.95F);

    const std::shared_ptr<const light_volume::Volume> kRoom = openAtItsSide();
    const float kHalfTurn = std::sqrt(0.5F);
    for (const std::array<float, 4>& kTurn : {std::array<float, 4>{0, 0, 0, 1},
                                              std::array<float, 4>{0, kHalfTurn, 0, kHalfTurn},
                                              std::array<float, 4>{0, 0, kHalfTurn, kHalfTurn}}) {
        const std::array<float, 4> kBack = {-kTurn[0], -kTurn[1], -kTurn[2], kTurn[3]};
        std::vector<light_volume::Terms> terms;
        for (const light_volume::Seen& kPlace : kRoom->seen) {
            terms.push_back(light_volume::litBy(kPlace, [&](const Vector3& way) {
                const float kLight = turned(kTurn, way)[1] > 0 ? 15000 : 5000;
                return Vector3{kLight, kLight, kLight};
            }));
        }
        for (const Vector3& kPoint :
             {Vector3{1.4F, 0.3F, -0.9F}, Vector3{0.1F, -1.1F, 0.7F}, Vector3{-1.6F, 0.6F, 0.2F}}) {
            const float kPlain = light_volume::lightAt(*kRoom, terms, kPoint, turned(kBack, {0, 0, 1}))[1];
            const Vector3 kFrom = turned(kTurn, kPoint);
            const render_scene::SceneProbe kAbout{
                .position = {kPanel[0] - kFrom[0], kPanel[1] - kFrom[1], kPanel[2] - kFrom[2]},
                .turn = kTurn,
                .half = {2, 2, 2},
                .places = kRoom};
            const float kDrawn = kSeen({kAbout}, true)[1] / kOpen;
            // A mirror there is light at the open side and dark within too. It
            // looks on along the way from the eye, which goes through the
            // middle of its texel, half a one aside.
            const float kAside = 1.0F / static_cast<float>(kSide);
            const Vector3 kLooks = {kAside / frame.projection[0], -kAside / frame.projection[5], 1};
            const float kLong = std::hypot(kLooks[0], kLooks[1], kLooks[2]);
            const float kPlainAside = light_volume::lightAt(
                *kRoom, terms, kPoint, turned(kBack, {kLooks[0] / kLong, kLooks[1] / kLong, kLooks[2] / kLong}))[1];
            frame.materials = {mirror};
            const float kShown = kSeen({kAbout}, true)[1] / kOpen;
            frame.materials = {matte};
            std::printf("at %.1f %.1f %.1f: %.0f, in plain code %.0f; a mirror %.0f, in plain code %.0f\n",
                        static_cast<double>(kPoint[0]),
                        static_cast<double>(kPoint[1]),
                        static_cast<double>(kPoint[2]),
                        static_cast<double>(kDrawn),
                        static_cast<double>(kPlain),
                        static_cast<double>(kShown),
                        static_cast<double>(kPlainAside));
            RAWFRAME_EXPECT(std::abs(kDrawn - kPlain) < (kPlain * 0.03F) + 60 &&
                            std::abs(kShown - kPlainAside) < (kPlainAside * 0.03F) + 60);
        }
    }

    // A closed room gets what its probe's picture shows of its walls, as one
    // without a volume does; and the open room in a closed one nothing, though
    // every other place of that one lies in its walls and sees the outside.
    auto closed = std::make_shared<light_volume::Volume>(*kRoom);
    for (std::size_t at = 0; at < closed->seen.size(); ++at) {
        closed->seen[at].backs = at % 2 == 0 ? 0 : 255;
        closed->seen[at].outside.fill(at % 2 == 0 ? 0 : 255);
    }
    render_scene::SceneProbe green{
        .position = {0.3F, 0.2F, -1}, .half = {2, 2, 2}, .environment = kGreen, .intensity = 9000};
    const std::array<float, 3> kWithout = kSeen({green}, false);
    green.places = closed;
    const std::array<float, 3> kWith = kSeen({green}, true);
    const float kInside = kSeen({{.position = {0, 0, -1}, .half = {2, 2, 2}, .places = kRoom},
                                 {.position = {0, 0, -1}, .half = {6, 6, 6}, .places = closed}},
                                true)[1];
    std::printf("by its walls %.3f %.3f %.3f, without a volume %.3f; within a closed room %.3f\n",
                static_cast<double>(kWith[0]),
                static_cast<double>(kWith[1]),
                static_cast<double>(kWith[2]),
                static_cast<double>(kWithout[1]),
                static_cast<double>(kInside));
    RAWFRAME_EXPECT(std::abs(kWith[1] - kWithout[1]) < kWithout[1] * 0.03F && kWith[0] < 0.001F);
    RAWFRAME_EXPECT(kInside < 0.001F);

    // Places that see the whole sky light a panel turned up, to the side, and
    // down as the sky does with no room there, in every color: by its picture,
    // and by what the game adds from above and below.
    auto open = std::make_shared<light_volume::Volume>(*kRoom);
    for (light_volume::Seen& each : open->seen) {
        each.outside.fill(255);
        each.distance.fill(255);
        each.backs = 0;
    }
    frame.lights.sky = {4000, 4000, 4000};
    frame.lights.above = {1000, 2000, 6000};
    frame.lights.below = {7000, 3000, 1000};
    const auto kPanelUp = [&kPanel](float up) {
        const float kLevel = std::sqrt(1 - (up * up));
        render_scene::SceneDraw panel = box(1, 1, {1, 1, 1, 1});
        panel.model = {
            0.2F, 0, 0, 0, 0, 0.2F * kLevel, -0.2F * up, 0, 0, 0.01F * up, 0.01F * kLevel, 0, 0, 0, kPanel[2], 1};
        panel.previous = panel.model;
        return panel;
    };
    for (const auto& [kSky, kUp] : {std::pair{kEvening, 0.87F},
                                    std::pair{kEvening, 0.0F},
                                    std::pair{kEvening, -0.87F},
                                    std::pair{kMouth, 0.87F},
                                    std::pair{kMouth, 0.0F},
                                    std::pair{kMouth, -0.87F}}) {
        frame.lights.environment = kSky;
        frame.draws = {kPanelUp(kUp)};
        const std::array<float, 3> kBare = kSeen({}, false);
        const std::array<float, 3> kPlaced = kSeen({{.position = kPanel, .half = {2, 2, 2}, .places = open}}, true);
        std::printf("turned up by %.2f: %.3f %.3f %.3f under the sky, %.3f %.3f %.3f by places\n",
                    static_cast<double>(kUp),
                    static_cast<double>(kBare[0]),
                    static_cast<double>(kBare[1]),
                    static_cast<double>(kBare[2]),
                    static_cast<double>(kPlaced[0]),
                    static_cast<double>(kPlaced[1]),
                    static_cast<double>(kPlaced[2]));
        for (std::size_t channel = 0; channel < 3; ++channel) {
            RAWFRAME_EXPECT(std::abs(kPlaced[channel] - kBare[channel]) < 0.008F);
        }
        // The same room within one that has only a picture: what that gives.
        const render_scene::SceneProbe kOuter{
            .position = kPanel, .half = {6, 6, 6}, .environment = kSky, .intensity = 6000};
        const std::array<float, 3> kAlone = kSeen({kOuter}, false);
        const std::array<float, 3> kWithin =
            kSeen({{.position = kPanel, .half = {2, 2, 2}, .places = open}, kOuter}, true);
        // The room has no picture, so a mirror shows what its places have:
        // turned half as far, it looks where the white panel does.
        frame.materials = {mirror};
        frame.draws = {kPanelUp(std::sin(std::asin(kUp) / 2))};
        const std::array<float, 3> kShown = kSeen({{.position = kPanel, .half = {2, 2, 2}, .places = open}}, true);
        frame.materials = {matte};
        std::printf("within a room %.3f %.3f %.3f, by it alone %.3f %.3f %.3f; a mirror shows %.3f %.3f %.3f\n",
                    static_cast<double>(kWithin[0]),
                    static_cast<double>(kWithin[1]),
                    static_cast<double>(kWithin[2]),
                    static_cast<double>(kAlone[0]),
                    static_cast<double>(kAlone[1]),
                    static_cast<double>(kAlone[2]),
                    static_cast<double>(kShown[0]),
                    static_cast<double>(kShown[1]),
                    static_cast<double>(kShown[2]));
        for (std::size_t channel = 0; channel < 3; ++channel) {
            RAWFRAME_EXPECT(std::abs(kWithin[channel] - kAlone[channel]) < 0.008F &&
                            std::abs(kShown[channel] - kBare[channel]) < 0.008F);
        }
    }

    // A coach that is all window rides out of the room by its open side, five
    // centimeters a picture: a panel in it is lit as the room alone lights one
    // there, dark within and light at the mouth, and no more in steps.
    frame.lights.environment = 0;
    frame.lights.sky = {15000, 15000, 15000};
    frame.lights.ground = {5000, 5000, 5000};
    frame.lights.above = frame.lights.below = {0, 0, 0};
    frame.draws = {box(1, 0.2F, {1, 1, 1, 1})};
    const auto kOf = [&open](const Vector3& half, std::uint8_t outside) {
        auto volume = std::make_shared<light_volume::Volume>(*open);
        volume->half = half;
        for (light_volume::Seen& seen : volume->seen) {
            seen.outside.fill(outside);
        }
        return std::shared_ptr<const light_volume::Volume>(std::move(volume));
    };
    const std::shared_ptr<const light_volume::Volume> kWindows = kOf({0.6F, 0.3F, 0.3F}, 255);
    float farthest = 0;
    std::array<float, 2> steps{};
    std::array<float, 2> before{};
    for (int at = 0; at <= 80; ++at) {
        const float kAlong = -1.8F + (static_cast<float>(at) * 0.05F);
        const render_scene::SceneProbe kRound{
            .position = {-kAlong, -0.2F, kPanel[2] - 0.1F}, .half = {2, 2, 2}, .places = kRoom};
        const render_scene::SceneProbe kCoach{.position = kPanel, .half = {0.6F, 0.3F, 0.3F}, .places = kWindows};
        const std::array<float, 2> kLit = {kSeen({kCoach, kRound}, true)[1] / kOpen, kSeen({kRound}, true)[1] / kOpen};
        if (at % 10 == 0) {
            std::printf("a coach at %.2f takes %.0f, the room alone gives %.0f\n",
                        static_cast<double>(kAlong),
                        static_cast<double>(kLit[0]),
                        static_cast<double>(kLit[1]));
        }
        // About the opening the room goes over to the sky by its fade, and the
        // coach by how much of a stretch of it is out.
        if (kAlong < 1.78F || kAlong > 2.22F) {
            farthest = std::max(farthest, std::abs(kLit[0] - kLit[1]));
        }
        for (std::size_t each = 0; each < 2 && at > 0; ++each) {
            steps.at(each) = std::max(steps.at(each), std::abs(kLit.at(each) - before.at(each)));
        }
        before = kLit;
    }
    std::printf("a coach's light lies %.0f off at most, steps by %.0f at most, the room's by %.0f\n",
                static_cast<double>(farthest),
                static_cast<double>(steps[0]),
                static_cast<double>(steps[1]));
    RAWFRAME_EXPECT(farthest < 300 && steps[0] < steps[1] * 1.2F);

    // The shares of the rooms a coach stands in add up to one, whatever their
    // sizes: across the joint of two that let half through, one of them more
    // than twice as long, it has what it has in either; with both within a
    // third, half of that; and at a dark hall's wall, a hand's breadth past
    // its end, all of its own windows' light.
    const auto kLitIn = [&](const std::vector<render_scene::SceneProbe>& rooms, float aside) {
        std::vector<render_scene::SceneProbe> all{
            {.position = {kPanel[0] - aside, kPanel[1], kPanel[2]}, .half = {0.6F, 0.3F, 0.3F}, .places = kWindows}};
        all.insert(all.end(), rooms.begin(), rooms.end());
        return kSeen(all, true)[1] / kOpen;
    };
    const auto kRoomAt = [&](float along, const Vector3& half) {
        return render_scene::SceneProbe{
            .position = {kPanel[0] + along, kPanel[1], kPanel[2]}, .half = half, .places = kOf(half, 128)};
    };
    const render_scene::SceneProbe kShort = kRoomAt(-2, {2, 2, 2});
    const render_scene::SceneProbe kLongRoom = kRoomAt(5, {5, 2, 2});
    const float kInOne = kLitIn({kRoomAt(0, {5, 2, 2})}, 0);
    const float kAcross = kLitIn({kShort, kLongRoom}, 0);
    const float kNested = kLitIn({kRoomAt(0, {5, 2, 2}), kRoomAt(0, {12, 9, 9})}, 0);
    const float kFree = kLitIn({}, 0.5F);
    const float kBeside = kLitIn({{.position = {kPanel[0] + 0.1F + 0.2F + 6, kPanel[1], kPanel[2]},
                                   .half = {6, 6, 6},
                                   .places = kOf({6, 6, 6}, 0)}},
                                 0.5F);
    std::printf("a coach takes %.0f in one room, %.0f across two, %.0f in one within another; %.0f beside a dark hall, "
                "%.0f without it\n",
                static_cast<double>(kInOne),
                static_cast<double>(kAcross),
                static_cast<double>(kNested),
                static_cast<double>(kBeside),
                static_cast<double>(kFree));
    RAWFRAME_EXPECT(kInOne > 1000 && std::abs(kAcross - kInOne) < 0.02F * kInOne &&
                    std::abs(kNested - (0.5F * kInOne)) < 0.02F * kInOne && std::abs(kBeside - kFree) < 0.01F * kFree);

    // Past the windows of a picture a mirror shows what the room about it has that
    // way: the sky by its open side, and nothing of it by its wall.
    frame.materials = {mirror};
    const auto kMirrored = [&](float turn) {
        return kSeen({{.position = kPanel,
                       .half = {1, 1, 1},
                       .environment = kGlazed,
                       .intensity = 1,
                       .places = kOf({1, 1, 1}, 255)},
                      {.position = kPanel, .turn = {0, turn, 0, kHalfTurn}, .half = {2, 2, 2}, .places = kRoom}},
                     true)[1] /
               kOpen;
    };
    const float kByOpening = kMirrored(-kHalfTurn);
    const float kByWall = kMirrored(kHalfTurn);
    frame.materials = {matte};
    std::printf("past its windows a mirror shows %.0f by the opening, %.0f by the wall\n",
                static_cast<double>(kByOpening),
                static_cast<double>(kByWall));
    RAWFRAME_EXPECT(kByOpening > 5000 && kByWall < 0.02F * kByOpening);

    // As its probe's picture is taken, the closed room is dark: its old
    // picture is not in it, nor does the sky come through its walls.
    static_cast<void>(kSeen({green}, true));
    render_scene::asReflected(frame);
    const auto kTaken = drawn(**framer, **made, frame, kMeshes, kTextures);
    RAWFRAME_EXPECT(kTaken.has_value() && lightAt(*kTaken, kSide / 2, kSide / 2)[1] < 0.001F);
}
