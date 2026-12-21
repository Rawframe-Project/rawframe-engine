// The overlay on lavapipe: drawn over the finished picture, a line at its
// width in pixels and a triangle in their colors, untouched by the
// tonemapper; a line behind a box drawn whole over it, as beside it, so a
// gizmo is seen whatever stands before it. And the ground's grid: its axes red and blue where
// they pass, its lines a meter apart, nothing between them or above the
// horizon, and hidden by a box in front of it; its lines staying where
// they are as a high eye crosses a kilometer.

#include "fixture.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>

using namespace rawframe;
using namespace rawframe::scene_fixture;
using render_scene::OverlayPiece;
using render_scene::SceneFrame;

namespace {

/// A blue box five meters ahead, a meter each way; and, overlaid where
/// `overlaid`, a green line across the middle three meters ahead, in front
/// of it, a red one ten meters ahead and two below, behind it, both four
/// pixels wide, and a white triangle at the top left.
SceneFrame boxed(bool overlaid) {
    SceneFrame made = looking();
    made.dither = false;
    made.draws = {box(5, 1, {0, 0, 1, 1})};
    if (overlaid) {
        made.overlay = {
            OverlayPiece{.points = {{{-3, 0, -3}, {3, 0, -3}, {3, 0, -3}}}, .color = {0, 1, 0, 1}, .width = 4},
            OverlayPiece{.points = {{{-10, -2, -10}, {10, -2, -10}, {10, -2, -10}}}, .color = {1, 0, 0, 1}, .width = 4},
            OverlayPiece{.points = {{{-3, 3, -3}, {-2, 3, -3}, {-3, 2, -3}}}, .color = {1, 1, 1, 1}, .width = 0}};
    }
    return made;
}

} // namespace

RAWFRAME_TEST(TheOverlayIsDrawnOverThePictureAndWholeBehindTheScene) {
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
    const auto kPlain = drawn(**framer, **made, boxed(false), kMeshes);
    const auto kOverlaid =
        drawnWith(**framer, **made, boxed(true), kMeshes, &render_scene_gpu::RendererStatistics::framesOverlaid);
    RAWFRAME_EXPECT(kPlain.has_value() && kOverlaid.has_value());
    if (!kPlain.has_value() || !kOverlaid.has_value()) {
        return;
    }
    // The green line in front, over the box and beside it, its color as it
    // was given; and nothing past its edge and its last pixel.
    const std::array<int, 3> kGreenOver = at(*kOverlaid, kSide / 2, (kSide / 2) - 1);
    const std::array<int, 3> kGreenBeside = at(*kOverlaid, 5, kSide / 2);
    const std::array<int, 3> kPastIt = at(*kOverlaid, 5, (kSide / 2) + 3);
    const std::array<int, 3> kPastItPlain = at(*kPlain, 5, (kSide / 2) + 3);
    // The red line, two below at ten meters: a fifth of the view's half
    // below its middle.
    const std::uint32_t kRedRow = (kSide / 2) + (kSide / 10);
    const std::array<int, 3> kRedBeside = at(*kOverlaid, 5, kRedRow);
    const std::array<int, 3> kRedBehind = at(*kOverlaid, kSide / 2, kRedRow);
    const std::array<int, 3> kBoxThere = at(*kPlain, kSide / 2, kRedRow);
    const std::array<int, 3> kWhite = at(*kOverlaid, 2, 2);
    std::printf("green over the box %d %d %d, beside it %d %d %d; red beside %d %d %d, behind %d %d %d over the box's "
                "%d %d %d; white %d %d %d\n",
                kGreenOver[0],
                kGreenOver[1],
                kGreenOver[2],
                kGreenBeside[0],
                kGreenBeside[1],
                kGreenBeside[2],
                kRedBeside[0],
                kRedBeside[1],
                kRedBeside[2],
                kRedBehind[0],
                kRedBehind[1],
                kRedBehind[2],
                kBoxThere[0],
                kBoxThere[1],
                kBoxThere[2],
                kWhite[0],
                kWhite[1],
                kWhite[2]);
    RAWFRAME_EXPECT(kGreenOver[1] >= 250 && kGreenOver[0] <= 5 && kGreenOver[2] <= 5);
    RAWFRAME_EXPECT(kGreenBeside[1] >= 250 && kGreenBeside[0] <= 5);
    RAWFRAME_EXPECT(kPastIt == kPastItPlain);
    RAWFRAME_EXPECT(kRedBeside[0] >= 250 && kRedBeside[1] <= 5);
    // Behind the box: as red as beside it, over the box's blue.
    RAWFRAME_EXPECT(kRedBehind[0] >= 250 && kRedBehind[1] <= 5 && kRedBehind[2] <= 5 && kBoxThere[2] > 60);
    RAWFRAME_EXPECT(kWhite[0] >= 250 && kWhite[1] >= 250 && kWhite[2] >= 250);
}

namespace {

/// The view two meters above the ground, half a meter along X from the Z
/// axis and four and a half along Z from the X axis, looking along -Z;
/// with the box five meters ahead where `boxed`, and the grid where
/// `ground`.
SceneFrame overGround(bool boxed, bool ground) {
    SceneFrame made = looking();
    made.dither = false;
    made.eye = {0.5, 2, 4.5};
    if (boxed) {
        made.draws = {box(5, 1, {0, 0, 1, 1})};
    }
    made.ground = ground;
    return made;
}

/// The pixel `ndcX`, `ndcY` lies in, in clip space.
std::array<std::uint32_t, 2> pixelOf(double ndcX, double ndcY) {
    return {static_cast<std::uint32_t>((ndcX + 1) / 2 * kSide), static_cast<std::uint32_t>((1 - ndcY) / 2 * kSide)};
}

/// The most a channel of the pixels within a pixel of `at` gains over
/// `plain`'s, `channel` 3 for all three's difference however they change.
int mostGained(const std::vector<std::byte>& seen,
               const std::vector<std::byte>& plain,
               std::array<std::uint32_t, 2> at,
               std::size_t channel) {
    int most = 0;
    for (std::uint32_t y = at[1] - 1; y <= at[1] + 1; ++y) {
        for (std::uint32_t x = at[0] - 1; x <= at[0] + 1; ++x) {
            const std::array<int, 3> kNow = scene_fixture::at(seen, x, y);
            const std::array<int, 3> kWas = scene_fixture::at(plain, x, y);
            const int kGain =
                channel < 3 ? kNow.at(channel) - kWas.at(channel)
                            : std::abs(kNow[0] - kWas[0]) + std::abs(kNow[1] - kWas[1]) + std::abs(kNow[2] - kWas[2]);
            most = std::max(most, kGain);
        }
    }
    return most;
}

} // namespace

RAWFRAME_TEST(TheGroundsGridIsDrawnToItsLinesAndHiddenByTheScene) {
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
    const auto kPlain = drawn(**framer, **made, overGround(false, false), kMeshes);
    const auto kGround = drawnWith(
        **framer, **made, overGround(false, true), kMeshes, &render_scene_gpu::RendererStatistics::framesGrounded);
    const auto kBoxed = drawn(**framer, **made, overGround(true, false), kMeshes);
    const auto kBoxedGround = drawn(**framer, **made, overGround(true, true), kMeshes);
    RAWFRAME_EXPECT(kPlain.has_value() && kGround.has_value() && kBoxed.has_value() && kBoxedGround.has_value());
    if (!kPlain.has_value() || !kGround.has_value() || !kBoxed.has_value() || !kBoxedGround.has_value()) {
        return;
    }
    // The X axis, four and a half meters ahead and two below: red. The Z
    // axis, half a meter left, where the ground is four meters ahead: blue.
    const int kRed = mostGained(*kGround, *kPlain, pixelOf(0.5, -2.0 / 4.5), 0);
    const int kBlue = mostGained(*kGround, *kPlain, pixelOf(-0.5 / 4, -0.5), 2);
    // A line a meter apart, at X two, three meters ahead; the middle of a
    // cell, at X and Z one and a half; above the horizon.
    const int kLine = mostGained(*kGround, *kPlain, pixelOf(1.5 / 3, -2.0 / 3), 3);
    const std::array<std::uint32_t, 2> kCell = pixelOf(1.0 / 3, -2.0 / 3);
    const std::array<std::uint32_t, 2> kSkyward = pixelOf(0.3, 0.5);
    // Ten meters ahead, on the Z axis, behind the box.
    const std::array<std::uint32_t, 2> kHidden = pixelOf(-0.5 / 10, -0.2);
    std::printf("grid: red axis +%d, blue axis +%d, a line %d, a cell's middle %d %d %d over %d %d %d\n",
                kRed,
                kBlue,
                kLine,
                at(*kGround, kCell[0], kCell[1])[0],
                at(*kGround, kCell[0], kCell[1])[1],
                at(*kGround, kCell[0], kCell[1])[2],
                at(*kPlain, kCell[0], kCell[1])[0],
                at(*kPlain, kCell[0], kCell[1])[1],
                at(*kPlain, kCell[0], kCell[1])[2]);
    RAWFRAME_EXPECT(kRed > 60);
    RAWFRAME_EXPECT(kBlue > 60);
    RAWFRAME_EXPECT(kLine > 15);
    RAWFRAME_EXPECT(at(*kGround, kCell[0], kCell[1]) == at(*kPlain, kCell[0], kCell[1]));
    RAWFRAME_EXPECT(at(*kGround, kSkyward[0], kSkyward[1]) == at(*kPlain, kSkyward[0], kSkyward[1]));
    RAWFRAME_EXPECT(at(*kBoxedGround, kHidden[0], kHidden[1]) == at(*kBoxed, kHidden[0], kHidden[1]));
}

// Four hundred meters up, the widest lines are ten kilometers apart: an
// eye a tenth of a meter to either side of a kilometer's boundary sees
// them where they were, the picture changed by less than the step's
// part of a pixel.
RAWFRAME_TEST(TheGroundsGridStaysPutAsAHighEyeCrossesAKilometer) {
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
    // Looking along -Z from far behind the X axis, so only the Z axis and
    // the lines along it are ahead; the line ten kilometers out at X nought
    // lies under the Z axis, the next ten kilometers to its right.
    const auto kAt = [&](double x) {
        SceneFrame frame = overGround(false, true);
        frame.eye = {x, 400, 5000};
        return drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::framesGrounded);
    };
    const auto kBefore = kAt(999.95);
    const auto kAfter = kAt(1000.05);
    RAWFRAME_EXPECT(kBefore.has_value() && kAfter.has_value());
    if (!kBefore.has_value() || !kAfter.has_value()) {
        return;
    }
    int most = 0;
    std::size_t moved = 0;
    for (std::uint32_t y = 0; y < kSide; ++y) {
        for (std::uint32_t x = 0; x < kSide; ++x) {
            const std::array<int, 3> kWas = at(*kBefore, x, y);
            const std::array<int, 3> kNow = at(*kAfter, x, y);
            const int kChange = std::abs(kNow[0] - kWas[0]) + std::abs(kNow[1] - kWas[1]) + std::abs(kNow[2] - kWas[2]);
            most = std::max(most, kChange);
            moved += kChange > 6 ? 1 : 0;
        }
    }
    std::printf("grid across a kilometer: most change %d, pixels moved %zu\n", most, moved);
    RAWFRAME_EXPECT(moved == 0);
}
