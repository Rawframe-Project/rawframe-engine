// The overlay on lavapipe: drawn over the finished picture, a line at its
// width in pixels and a triangle in their colors, untouched by the
// tonemapper; a line behind a box kept faint where the box is nearer, and
// whole beside it.

#include "fixture.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/test/test.h"

#include <array>
#include <cstdio>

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

RAWFRAME_TEST(TheOverlayIsDrawnOverThePictureAndFaintBehindTheScene) {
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
    // Behind the box: a share of the red over the box, so both show.
    RAWFRAME_EXPECT(kRedBehind[0] > kBoxThere[0] + 60 && kRedBehind[0] + 60 < kRedBeside[0] &&
                    kRedBehind[2] > 60);
    RAWFRAME_EXPECT(kWhite[0] >= 250 && kWhite[1] >= 250 && kWhite[2] >= 250);
}
