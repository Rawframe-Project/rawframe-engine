// A render texture's view on the device on lavapipe: a
// view draws its frame into its texture, and the player's view samples it
// where a material names the render texture; before the view has drawn,
// the material samples white; a split-screen view is placed in its
// region, and one drawn at a render scale is scaled to fill it.
// An editor's view modes draw a surface's own color unlit, or its normal
// as a color.
// Skips where no adapter answers, unless RAWFRAME_REQUIRE_GPU is set.

#include "fixture.h"
#include "rawframe/render/device.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <vector>

using namespace rawframe;
using namespace rawframe::scene_fixture;
using render_scene::SceneDraw;
using render_scene::SceneFrame;

RAWFRAME_TEST(AViewsTextureIsSampledByTheSceneItShows) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    constexpr std::uint64_t kScreen = 0xd1;
    auto scene = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(scene.has_value() && framer.has_value());
    if (!scene.has_value() || !framer.has_value()) {
        return;
    }
    // Its renderer draws with the player's view's pipelines.
    auto view = render_scene_gpu::TextureView::create(*kDevice, **scene, kScreen, 32, 32);
    RAWFRAME_EXPECT(view.has_value());
    if (!view.has_value()) {
        return;
    }
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    render_scene::MaterialBlob unlit = render_scene::noMaterial();
    unlit[15] = 1 + 2;
    // What the view sees: an unlit red wall, mapped linearly, filling it.
    SceneFrame seen = looking();
    seen.shadows.count = 0;
    seen.dither = false;
    seen.tonemapper = render_scene::Tonemapper::Linear;
    SceneDraw wall = box(24, 20, {1, 0, 0, 1});
    wall.material = 1;
    seen.draws = {wall};
    seen.materials = {render_scene::noMaterial(), unlit};
    seen.textures = {{}, {}};
    // What the player sees: an unlit white box whose material's color is
    // the render texture's.
    SceneFrame shown = looking();
    shown.shadows.count = 0;
    shown.dither = false;
    shown.tonemapper = render_scene::Tonemapper::Linear;
    SceneDraw screen = box(4, 1.5F, {1, 1, 1, 1});
    screen.material = 1;
    shown.draws = {screen};
    shown.materials = {render_scene::noMaterial(), unlit};
    shown.textures = {{}, {.base = {.id = kScreen}}};
    const std::array<render_scene_gpu::TextureView*, 1> kViews = {view->get()};
    const std::array<render::FrameRecorder*, 2> kRecorders = {view->get(), scene->get()};
    bool missed = false;
    const auto kDraw = [&](const SceneFrame* drawnInto) {
        (**view).prepare(drawnInto, kMeshes);
        missed = (**view).missed();
        (**scene).prepare(&shown, kMeshes, {}, kViews);
        RAWFRAME_EXPECT((*framer)->finish(scene_fixture::kFrameWait).has_value());
        RAWFRAME_EXPECT(
            (*framer)->make(kRecorders, {.width = kSide, .height = kSide, .readBack = true}).value_or(false));
        RAWFRAME_EXPECT((*framer)->finish(scene_fixture::kFrameWait).has_value());
        return (*framer)->pixels();
    };
    // Before the view has drawn, white.
    std::optional<std::vector<std::byte>> pixels;
    for (int attempt = 0; attempt < 1000 && (**scene).statistics().frames == 0; ++attempt) {
        pixels = kDraw(nullptr);
    }
    RAWFRAME_EXPECT(pixels.has_value() && !(**view).picture().has_value());
    // Nobody gives the render texture: the view that shows it is whole without.
    for (int attempt = 0; attempt < 1000 && (**scene).lacking().things > 0; ++attempt) {
        pixels = kDraw(nullptr);
    }
    RAWFRAME_EXPECT((**scene).lacking().things == 0);
    if (pixels.has_value()) {
        const std::array<int, 3> kWhite = at(*pixels, 32, 32);
        RAWFRAME_EXPECT(kWhite[0] > 200 && kWhite[1] > 200 && kWhite[2] > 200);
    }
    // A frame given it that no frame drew is told as missed by the next.
    (**view).prepare(&seen, kMeshes);
    const std::array<render::FrameRecorder*, 1> kWithout = {scene->get()};
    RAWFRAME_EXPECT((*framer)->make(kWithout, {.width = kSide, .height = kSide}).value_or(false));
    RAWFRAME_EXPECT((*framer)->finish(scene_fixture::kFrameWait).has_value());
    pixels = kDraw(&seen);
    RAWFRAME_EXPECT(missed);
    // Once it has drawn, its red, and nothing missed.
    for (int attempt = 0; attempt < 1000 && (**view).statistics().frames == 0; ++attempt) {
        pixels = kDraw(&seen);
    }
    pixels = kDraw(&seen);
    RAWFRAME_EXPECT(!missed);
    RAWFRAME_EXPECT(pixels.has_value() && (**view).picture().has_value());
    if (pixels.has_value()) {
        const std::array<int, 3> kRed = at(*pixels, 32, 32);
        RAWFRAME_EXPECT(kRed[0] > 200 && kRed[1] < 40 && kRed[2] < 40);
    }
    // A frame in which no view names it keeps what it last drew.
    pixels = kDraw(nullptr);
    if (pixels.has_value()) {
        const std::array<int, 3> kKept = at(*pixels, 32, 32);
        RAWFRAME_EXPECT(kKept[0] > 200 && kKept[1] < 40 && kKept[2] < 40);
    }
}

RAWFRAME_TEST(SplitScreenViewsArePlacedInTheirRegions) {
    // Two local players' views, each drawn apart and copied into its
    // half of the frame's picture, the first clearing it.
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto scene = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(scene.has_value() && framer.has_value());
    if (!scene.has_value() || !framer.has_value()) {
        return;
    }
    auto left = render_scene_gpu::TextureView::create(*kDevice, **scene, 0, 16, 16);
    auto right = render_scene_gpu::TextureView::create(*kDevice, **scene, 0, 16, 16);
    RAWFRAME_EXPECT(left.has_value() && right.has_value());
    if (!left.has_value() || !right.has_value()) {
        return;
    }
    // Each its region's size from the next frame.
    // The right letterboxed: half as tall, between blue bars.
    RAWFRAME_EXPECT((**left).resize(kSide / 2, kSide).has_value() &&
                    (**right).resize(kSide / 2, kSide / 2).has_value() && (**right).width() == kSide / 2);
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    render_scene::MaterialBlob unlit = render_scene::noMaterial();
    unlit[15] = 1 + 2;
    const auto kWall = [&](std::array<float, 4> color) {
        SceneFrame seen = looking();
        seen.shadows.count = 0;
        seen.dither = false;
        seen.tonemapper = render_scene::Tonemapper::Linear;
        SceneDraw wall = box(24, 20, color);
        wall.material = 1;
        seen.draws = {wall};
        seen.materials = {render_scene::noMaterial(), unlit};
        seen.textures = {{}, {}};
        return seen;
    };
    const SceneFrame kRed = kWall({1, 0, 0, 1});
    const SceneFrame kGreen = kWall({0, 1, 0, 1});
    const std::array<render::FrameRecorder*, 3> kRecorders = {left->get(), right->get(), scene->get()};
    std::optional<std::vector<std::byte>> pixels;
    for (int attempt = 0; attempt < 1000 && ((**left).statistics().frames == 0 || (**right).statistics().frames == 0);
         ++attempt) {
        constexpr std::array<std::uint8_t, 3> kBlue{0, 0, 255};
        (**left).prepare(&kRed, kMeshes, {}, {}, render_scene_gpu::Placement{.x = 0, .y = 0, .bars = kBlue});
        (**right).prepare(
            &kGreen, kMeshes, {}, {}, render_scene_gpu::Placement{.x = kSide / 2, .y = kSide / 4, .bars = kBlue});
        (**scene).prepare(nullptr, kMeshes);
        RAWFRAME_EXPECT(
            (*framer)->make(kRecorders, {.width = kSide, .height = kSide, .readBack = true}).value_or(false));
        RAWFRAME_EXPECT((*framer)->finish(scene_fixture::kFrameWait).has_value());
        pixels = (*framer)->pixels();
    }
    RAWFRAME_EXPECT(pixels.has_value());
    if (pixels.has_value()) {
        const std::array<int, 3> kLeft = at(*pixels, kSide / 4, kSide / 2);
        const std::array<int, 3> kRight = at(*pixels, kSide * 3 / 4, kSide / 2);
        RAWFRAME_EXPECT(kLeft[0] > 200 && kLeft[1] < 40 && kLeft[2] < 40);
        RAWFRAME_EXPECT(kRight[0] < 40 && kRight[1] > 200 && kRight[2] < 40);
        const std::array<int, 3> kBar = at(*pixels, kSide * 3 / 4, 2);
        RAWFRAME_EXPECT(kBar[0] == 0 && kBar[1] == 0 && kBar[2] >= 254);
    }
}

RAWFRAME_TEST(SplitScreenViewsJoiningAfterTheSceneDrawTheSamePicture) {
    // The scene draws the whole picture alone first; then two players'
    // views join after it, as a split's views join a running client's
    // frames, the scene drawing nothing of its own while they show. The
    // picture is the one the same views make when they come before the
    // scene: the scene's earlier frame leaves nothing behind, and nothing
    // the scene records covers the views' regions.
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto scene = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(scene.has_value() && framer.has_value());
    if (!scene.has_value() || !framer.has_value()) {
        return;
    }
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    render_scene::MaterialBlob unlit = render_scene::noMaterial();
    unlit[15] = 1 + 2;
    const auto kWall = [&](std::array<float, 4> color) {
        SceneFrame seen = looking();
        seen.shadows.count = 0;
        seen.dither = false;
        seen.tonemapper = render_scene::Tonemapper::Linear;
        SceneDraw wall = box(24, 20, color);
        wall.material = 1;
        seen.draws = {wall};
        seen.materials = {render_scene::noMaterial(), unlit};
        seen.textures = {{}, {}};
        return seen;
    };
    const SceneFrame kWhite = kWall({1, 1, 1, 1});
    const SceneFrame kRed = kWall({1, 0, 0, 1});
    const SceneFrame kGreen = kWall({0, 1, 0, 1});
    // The scene alone, white across the picture.
    const auto kAlone = drawn(**framer, **scene, kWhite, kMeshes);
    RAWFRAME_EXPECT(kAlone.has_value() && at(*kAlone, kSide / 2, kSide / 2)[1] > 200);
    // The views, in the scene's order or before it, until each has drawn.
    constexpr std::array<std::uint8_t, 3> kBlue{0, 0, 255};
    const auto kSplit = [&](bool afterTheScene) -> std::optional<std::vector<std::byte>> {
        auto left = render_scene_gpu::TextureView::create(*kDevice, **scene, 0, kSide / 2, kSide);
        auto right = render_scene_gpu::TextureView::create(*kDevice, **scene, 0, kSide / 2, kSide / 2);
        RAWFRAME_EXPECT(left.has_value() && right.has_value());
        if (!left.has_value() || !right.has_value()) {
            return std::nullopt;
        }
        const std::array<render::FrameRecorder*, 3> kRecorders =
            afterTheScene ? std::array<render::FrameRecorder*, 3>{scene->get(), left->get(), right->get()}
                          : std::array<render::FrameRecorder*, 3>{left->get(), right->get(), scene->get()};
        std::optional<std::vector<std::byte>> pixels;
        for (int attempt = 0;
             attempt < 1000 && ((**left).statistics().frames == 0 || (**right).statistics().frames == 0);
             ++attempt) {
            (**left).prepare(&kRed, kMeshes, {}, {}, render_scene_gpu::Placement{.x = 0, .y = 0, .bars = kBlue});
            (**right).prepare(
                &kGreen, kMeshes, {}, {}, render_scene_gpu::Placement{.x = kSide / 2, .y = kSide / 4, .bars = kBlue});
            (**scene).prepare(nullptr, kMeshes);
            RAWFRAME_EXPECT(
                (*framer)->make(kRecorders, {.width = kSide, .height = kSide, .readBack = true}).value_or(false));
            RAWFRAME_EXPECT((*framer)->finish(scene_fixture::kFrameWait).has_value());
            pixels = (*framer)->pixels();
        }
        return pixels;
    };
    const auto kLate = kSplit(true);
    const auto kEarly = kSplit(false);
    RAWFRAME_EXPECT(kLate.has_value() && kEarly.has_value() && kLate->size() == kEarly->size());
    if (!kLate.has_value() || !kEarly.has_value() || kLate->size() != kEarly->size()) {
        return;
    }
    // Every channel of every pixel within 2 of the other order's.
    int most = 0;
    for (std::size_t channel = 0; channel < kLate->size(); ++channel) {
        most = std::max(most,
                        std::abs(std::to_integer<int>((*kLate)[channel]) - std::to_integer<int>((*kEarly)[channel])));
    }
    std::printf("the orders differ by %d at most\n", most);
    RAWFRAME_EXPECT(most <= 2);
    // And it is the split: red, green between blue bars, no white left.
    const std::array<int, 3> kLeft = at(*kLate, kSide / 4, kSide / 2);
    const std::array<int, 3> kRight = at(*kLate, kSide * 3 / 4, kSide / 2);
    const std::array<int, 3> kBar = at(*kLate, kSide * 3 / 4, 2);
    RAWFRAME_EXPECT(kLeft[0] > 200 && kLeft[1] < 40 && kLeft[2] < 40);
    RAWFRAME_EXPECT(kRight[0] < 40 && kRight[1] > 200 && kRight[2] < 40);
    RAWFRAME_EXPECT(kBar[0] == 0 && kBar[1] == 0 && kBar[2] >= 254);
}

RAWFRAME_TEST(AViewDrawnAtItsRenderScaleFillsItsRegion) {
    // A view drawn at half its region's size each way, scaled into
    // the whole frame's picture: red to its corners.
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto scene = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(scene.has_value() && framer.has_value());
    if (!scene.has_value() || !framer.has_value()) {
        return;
    }
    auto view = render_scene_gpu::TextureView::create(*kDevice, **scene, 0, kSide / 2, kSide / 2);
    RAWFRAME_EXPECT(view.has_value());
    if (!view.has_value()) {
        return;
    }
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    render_scene::MaterialBlob unlit = render_scene::noMaterial();
    unlit[15] = 1 + 2;
    SceneFrame red = looking();
    red.shadows.count = 0;
    red.dither = false;
    red.tonemapper = render_scene::Tonemapper::Linear;
    SceneDraw wall = box(24, 20, {1, 0, 0, 1});
    wall.material = 1;
    red.draws = {wall};
    red.materials = {render_scene::noMaterial(), unlit};
    red.textures = {{}, {}};
    const std::array<render::FrameRecorder*, 2> kRecorders = {view->get(), scene->get()};
    std::optional<std::vector<std::byte>> pixels;
    const auto kRed = [](const std::array<int, 3>& color) {
        return color[0] > 200 && color[1] < 40 && color[2] < 40;
    };
    for (int attempt = 0; attempt < 1000 &&
                          (!pixels.has_value() || !kRed(at(*pixels, 1, 1)) || !kRed(at(*pixels, kSide - 2, kSide - 2)));
         ++attempt) {
        (**view).prepare(
            &red, kMeshes, {}, {}, render_scene_gpu::Placement{.x = 0, .y = 0, .width = kSide, .height = kSide});
        (**scene).prepare(nullptr, kMeshes);
        RAWFRAME_EXPECT(
            (*framer)->make(kRecorders, {.width = kSide, .height = kSide, .readBack = true}).value_or(false));
        RAWFRAME_EXPECT((*framer)->finish(scene_fixture::kFrameWait).has_value());
        pixels = (*framer)->pixels();
    }
    RAWFRAME_EXPECT(pixels.has_value());
    if (pixels.has_value()) {
        RAWFRAME_EXPECT(kRed(at(*pixels, 1, 1)) && kRed(at(*pixels, kSide - 2, kSide - 2)) &&
                        kRed(at(*pixels, kSide / 2, kSide / 2)));
    }
}

RAWFRAME_TEST(AnEditorsViewModesDrawColorsAndNormals) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto scene = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(scene.has_value() && framer.has_value());
    if (!scene.has_value() || !framer.has_value()) {
        return;
    }
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    // A red box filling the middle, lit by the sky alone, mapped linearly.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    frame.dither = false;
    frame.tonemapper = render_scene::Tonemapper::Linear;
    frame.lights.sun = {0, 0, 0};
    frame.lights.ground = {0, 0, 0};
    frame.draws = {box(5, 1, {1, 0, 0, 1})};
    const auto kMiddle = [&]() -> std::optional<std::array<int, 3>> {
        const auto kPixels = drawn(**framer, **scene, frame, kMeshes);
        if (!kPixels.has_value()) {
            return std::nullopt;
        }
        const auto [kRed, kGreen, kBlue] = at(*kPixels, kSide / 2, kSide / 2);
        return std::array<int, 3>{kRed, kGreen, kBlue};
    };
    const auto kLit = kMiddle();
    frame.mode = view::ViewMode::Unlit;
    const auto kUnlit = kMiddle();
    frame.mode = view::ViewMode::Normals;
    const auto kNormals = kMiddle();
    RAWFRAME_EXPECT(kLit.has_value() && kUnlit.has_value() && kNormals.has_value());
    if (!kLit.has_value() || !kUnlit.has_value() || !kNormals.has_value()) {
        return;
    }
    std::printf("lit %d %d %d, unlit %d %d %d, normals %d %d %d\n",
                (*kLit)[0],
                (*kLit)[1],
                (*kLit)[2],
                (*kUnlit)[0],
                (*kUnlit)[1],
                (*kUnlit)[2],
                (*kNormals)[0],
                (*kNormals)[1],
                (*kNormals)[2]);
    // Unlit: its own red, brighter than the sky alone lights it.
    RAWFRAME_EXPECT((*kUnlit)[0] > 200 && (*kUnlit)[1] < 30 && (*kUnlit)[0] > (*kLit)[0] + 20);
    // Normals: the face toward the eye along +Z, half red and green, blue.
    RAWFRAME_EXPECT(std::abs((*kNormals)[0] - (*kNormals)[1]) < 12 && (*kNormals)[2] > (*kNormals)[0] + 30 &&
                    (*kNormals)[0] > 60);
}

RAWFRAME_TEST(ViewsHoldOnceWhatTheyAllDraw) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(framer.has_value());
    if (!framer.has_value()) {
        return;
    }
    const auto kBox = render_scene::engineMesh(render_scene::kBox);
    const render_scene_gpu::MeshSource kMeshes = [&](std::uint64_t id) {
        return id == render_scene::kSphere ? render_scene::engineMesh(id) : kBox;
    };
    // Boxes and the sphere by their identities, the later the smaller.
    const auto kSeeing = [](std::initializer_list<std::uint64_t> meshes) {
        SceneFrame frame = looking();
        frame.shadows.count = 0;
        frame.dither = false;
        float size = 1;
        for (const std::uint64_t kMesh : meshes) {
            frame.draws.push_back(box(4, 1, {1, 1, 1, 1}, kMesh));
            frame.named.push_back({.mesh = kMesh, .why = render_scene::NamedFor::View, .size = size});
            size /= 2;
        }
        return frame;
    };
    struct Two {
        std::unique_ptr<render_scene_gpu::SceneRenderer> window;
        std::unique_ptr<render_scene_gpu::TextureView> screen;
    };
    const auto kMade = [&](render_scene_gpu::RendererLimits limits) {
        Two two;
        auto window = render_scene_gpu::SceneRenderer::create(*kDevice, limits);
        RAWFRAME_EXPECT(window.has_value());
        if (window.has_value()) {
            auto screen = render_scene_gpu::TextureView::create(*kDevice, **window, 0, 16, 16, limits);
            RAWFRAME_EXPECT(screen.has_value());
            two = {.window = std::move(*window), .screen = screen.has_value() ? std::move(*screen) : nullptr};
        }
        return two;
    };
    const auto kFrame = [&](const Two& two, const SceneFrame* window, const SceneFrame* screen, bool screenFirst) {
        std::vector<render::FrameRecorder*> recorders = {two.window.get()};
        two.window->prepare(window, kMeshes);
        if (two.screen != nullptr) {
            two.screen->prepare(screen, kMeshes);
            recorders.insert(screenFirst ? recorders.begin() : recorders.end(), two.screen.get());
        }
        RAWFRAME_EXPECT((*framer)->finish(kFrameWait).has_value() &&
                        (*framer)->make(recorders, {.width = kSide, .height = kSide}).has_value());
    };
    const auto kUploaded = [](const Two& two) {
        return two.window->statistics().meshesUploaded +
               (two.screen != nullptr ? two.screen->statistics().meshesUploaded : 0);
    };
    // A mesh past what a frame uploads is whole in two views of it after as
    // many frames as in one, uploaded once; until then neither is settled.
    const SceneFrame kSmall = kSeeing({1});
    const SceneFrame kLarge = kSeeing({render_scene::kSphere});
    const render_scene_gpu::RendererLimits kLittle{
        .uploadBytesPerFrame = (2 * kSmall.clusters.ranges.size() * sizeof(std::uint32_t)) + 48000,
        .uploadBytesAhead = 0};
    const auto kSettledSmall = [&](const Two& two) {
        for (int frame = 0; frame < 400 && !(two.window->settled() && two.screen->settled()); ++frame) {
            kFrame(two, &kSmall, &kSmall, true);
        }
        return two.window->settled() && two.screen->settled();
    };
    const auto kFrames = [&](bool both) {
        const Two kTwo = kMade(kLittle);
        if (kTwo.window == nullptr || kTwo.screen == nullptr) {
            return 0;
        }
        RAWFRAME_EXPECT(kSettledSmall(kTwo));
        int frames = 0;
        do {
            kFrame(kTwo, &kLarge, both ? &kLarge : &kSmall, true);
            RAWFRAME_EXPECT(kTwo.screen->settled() == (!both || kTwo.window->settled()));
        } while (!kTwo.window->settled() && ++frames < 400);
        RAWFRAME_EXPECT(kUploaded(kTwo) == 2);
        return frames;
    };
    const int kAlone = kFrames(false);
    const int kBoth = kFrames(true);
    std::printf("frames until a large mesh is whole: %d in one view, %d in two\n", kAlone, kBoth);
    RAWFRAME_EXPECT(kAlone > 2 && kBoth == kAlone);

    // Room for three. What a resting view drew last goes after all that no view
    // names.
    Two two = kMade({.maximumMeshes = 2, .uploadBytesAhead = 0, .meshesAhead = 1});
    if (two.window == nullptr || two.screen == nullptr) {
        return;
    }
    const SceneFrame kOwn = kSeeing({9});
    for (int frame = 0; frame < 400 && !(two.window->settled() && two.screen->settled()); ++frame) {
        kFrame(two, &kSmall, &kOwn, true);
    }
    for (const std::uint64_t kFirst : {2U, 4U, 6U}) {
        const SceneFrame kCut = kSeeing({kFirst, kFirst + 1});
        kFrame(two, &kCut, nullptr, true);
        RAWFRAME_EXPECT(two.window->settled());
    }
    const std::uint64_t kBefore = kUploaded(two);
    kFrame(two, &kSmall, &kOwn, true);
    RAWFRAME_EXPECT(two.screen->settled() && kUploaded(two) == kBefore + 1);
    // Where not all find room the smallest goes without, whoever draws first.
    for (const bool kScreenFirst : {true, false}) {
        const std::uint64_t kNew = kScreenFirst ? 20 : 30;
        const SceneFrame kWindow = kSeeing({kNew + 2, kNew + 3});
        SceneFrame screen = kSeeing({kNew, kNew + 1});
        screen.named[0].size = 0.6F;
        // Larger than the window's last from the eye, and not in pixels.
        screen.named[1].size = 0.55F;
        kFrame(two, &kWindow, &screen, kScreenFirst);
        const auto kPast = two.screen->meshesPast();
        RAWFRAME_EXPECT(two.window->settled() && !two.window->meshesPast().has_value());
        RAWFRAME_EXPECT(!kScreenFirst || (kPast.has_value() && kPast->mesh == kNew + 1 && kPast->count == 1));
        RAWFRAME_EXPECT(two.window->statistics().modelsLeftOut == 0);
    }
    // One that goes away leaves what it had begun for the other to finish.
    two = kMade(kLittle);
    if (two.window == nullptr || two.screen == nullptr) {
        return;
    }
    RAWFRAME_EXPECT(kSettledSmall(two));
    kFrame(two, &kSmall, &kLarge, true);
    two.screen.reset();
    for (int frame = 0; frame < kAlone + 1; ++frame) {
        kFrame(two, &kLarge, nullptr, true);
    }
    RAWFRAME_EXPECT(two.window->settled());
}

RAWFRAME_TEST(AFullStoreIsAtRestWhileAViewIsToCome) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    constexpr std::size_t kRoom = 6;
    const render_scene_gpu::RendererLimits kLimits{
        .maximumMeshes = 2, .maximumTextures = kRoom, .meshesAhead = kRoom - 2, .texturesAhead = 1};
    auto framer = render::Framer::create(*kDevice);
    auto window = render_scene_gpu::SceneRenderer::create(*kDevice, kLimits);
    RAWFRAME_EXPECT(framer.has_value() && window.has_value());
    if (!framer.has_value() || !window.has_value()) {
        return;
    }
    auto screen = render_scene_gpu::TextureView::create(*kDevice, **window, 0, 16, 16, kLimits);
    RAWFRAME_EXPECT(screen.has_value() && kDevice->adapter().has_value());
    if (!screen.has_value() || !kDevice->adapter().has_value()) {
        return;
    }
    // One mesh and two pictures can never be held: what is missing or still
    // decoded, as a render texture is to a material, and what the device does
    // not sample.
    constexpr std::uint64_t kMissing = 99;
    constexpr std::uint64_t kUnread = 98;
    const auto kBox = render_scene::engineMesh(render_scene::kBox);
    const render_scene_gpu::MeshSource kMeshes = [&kBox](std::uint64_t id) {
        return id == kMissing ? nullptr : kBox;
    };
    const auto kPicture = [](texture::Format format, std::size_t bytes) {
        texture::Texture made{.format = format};
        made.levels.push_back(texture::Level{.width = 4, .height = 4, .bytes = std::vector<std::byte>(bytes)});
        return std::make_shared<const texture::Texture>(std::move(made));
    };
    const auto kPlain = kPicture(texture::Format::Rgba8, 64);
    // A Mac samples them all: there it is one more that is missing.
    std::shared_ptr<const texture::Texture> other;
    for (const texture::Format kFormat : {texture::Format::Bc7, texture::Format::Astc4x4, texture::Format::Etc2Rgba8}) {
        if (!render::samples(*kDevice->adapter(), kFormat)) {
            other = kPicture(kFormat, 16);
        }
    }
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        return id == kMissing ? nullptr : id == kUnread ? other : kPlain;
    };
    const auto kSeeing = [](std::uint64_t mesh) {
        SceneFrame frame = looking();
        frame.shadows.count = 0;
        frame.dither = false;
        frame.draws = {box(4, 1, {1, 1, 1, 1}, mesh)};
        frame.named = {{.mesh = mesh, .why = render_scene::NamedFor::View, .size = 1}};
        frame.textures.resize(1);
        return frame;
    };
    const auto kName = [](SceneFrame& frame, std::uint64_t mesh, std::uint64_t texture, render_scene::NamedFor why) {
        frame.named.push_back(
            {.mesh = mesh, .material = static_cast<std::uint32_t>(frame.textures.size()), .why = why, .size = 0.1F});
        frame.textures.push_back({.base = {.id = texture}});
    };
    const SceneFrame kScreen = kSeeing(2);
    // The screen draws every other frame, the window what `shown` says.
    std::uint64_t made = 0;
    const auto kDraw = [&](const SceneFrame& shown) {
        (**window).prepare(&shown, kMeshes, kTextures);
        (**screen).prepare(++made % 2 == 0 ? &kScreen : nullptr, kMeshes, kTextures);
        const std::array<render::FrameRecorder*, 3> kRecorders = {screen->get(), window->get(), &(**window).ahead()};
        RAWFRAME_EXPECT((*framer)->finish(kFrameWait).has_value() &&
                        (*framer)->make(kRecorders, {.width = kSide, .height = kSide}).has_value());
    };
    const auto kMoved = [&] {
        const auto& of = (**window).statistics();
        return std::array{of.uploadsAhead,
                          of.meshesUploaded + (**screen).statistics().meshesUploaded,
                          of.texturesUploaded + (**screen).statistics().texturesUploaded,
                          of.meshesLetGo};
    };
    // The World names more than there is room for.
    SceneFrame shown = kSeeing(1);
    for (std::uint64_t each = 0; each < 2 * kRoom; ++each) {
        kName(shown, 10 + each, 20 + each, render_scene::NamedFor::World);
    }
    for (int frame = 0; frame < 60; ++frame) {
        kDraw(shown);
    }
    const auto kFull = kMoved();
    kName(shown, 30, 40, render_scene::NamedFor::Coming);
    kName(shown, kMissing, kMissing, render_scene::NamedFor::Coming);
    kName(shown, 31, kUnread, render_scene::NamedFor::Coming);
    for (int frame = 0; frame < 60; ++frame) {
        kDraw(shown);
    }
    // Both meshes and the picture there can be came, once, and then nothing
    // goes in or out.
    const auto kCame = kMoved();
    RAWFRAME_EXPECT(kCame[0] == kFull[0] + 3 && kCame[3] == kFull[3] + 2);
    const auto kRests = [&] {
        const auto kBefore = kMoved();
        for (int frame = 0; frame < 100; ++frame) {
            kDraw(shown);
        }
        return kMoved() == kBefore;
    };
    RAWFRAME_EXPECT(kRests());
    // What the window turns to meanwhile takes the places of the World's and of
    // what it drew before.
    for (std::uint64_t each = 0; each < kRoom; ++each) {
        SceneFrame turned = shown;
        turned.draws = {box(4, 1, {1, 1, 1, 1}, 50 + each)};
        turned.named[0].mesh = 50 + each;
        kDraw(turned);
    }
    RAWFRAME_EXPECT(kMoved()[0] == kCame[0]);
    // The same where views are to come that want more than there is room for.
    for (std::uint64_t each = 0; each < 2 * kRoom; ++each) {
        kName(shown, 60 + each, 80 + each, render_scene::NamedFor::Coming);
    }
    for (int frame = 0; frame < 60; ++frame) {
        kDraw(shown);
    }
    RAWFRAME_EXPECT(kRests());
}
