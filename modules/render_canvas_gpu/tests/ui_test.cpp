// The UI's draw list on the device on lavapipe: a tree's
// rounded box drawn over the cleared picture, its fill inside its border,
// nothing past its rounded corner, its edges smoothed; a box half clear
// blends over what is behind it; a clipping parent keeps its child
// inside it; a child is kept inside every clip above it; and an
// image is drawn stretched, or in nine slices, over its node's fill;
// a run of glyphs with no atlas is counted and left out between boxes it
// does not join, and with one, each glyph's coverage is drawn texel
// for pixel in its run's color, inside its clip; and an image on the
// device, a texture another device shares, drawn where it is.
// Skips where no adapter answers, unless RAWFRAME_REQUIRE_GPU is set.

#include "rawframe/render/device.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_canvas_gpu/loading.h"
#include "rawframe/render_canvas_gpu/ui.h"
#include "rawframe/test/device.h"
#include "rawframe/test/test.h"
#include "rawframe/ui/tree.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

using namespace rawframe;

namespace {

using test::opened;

constexpr std::uint32_t kSide = 64;

std::array<int, 4> at(const std::vector<std::byte>& pixels, std::uint32_t x, std::uint32_t y) {
    std::array<int, 4> color{};
    for (std::size_t channel = 0; channel < 4; ++channel) {
        color[channel] = std::to_integer<int>(pixels[((std::size_t{y} * kSide + x) * 4) + channel]);
    }
    return color;
}

bool near(const std::array<int, 4>& color, std::array<int, 3> expected, int within = 3) {
    for (std::size_t channel = 0; channel < 3; ++channel) {
        if (color[channel] < expected[channel] - within || color[channel] > expected[channel] + within) {
            std::printf("(%d, %d, %d), not (%d, %d, %d)\n",
                        color[0],
                        color[1],
                        color[2],
                        expected[0],
                        expected[1],
                        expected[2]);
            return false;
        }
    }
    return true;
}

/// The list drawn over a cleared picture, read back once the box pipeline
/// is made.
std::optional<std::vector<std::byte>> drawn(render::Device& device,
                                            const ui::DrawList& list,
                                            render_canvas_gpu::ImageSource images = {},
                                            render_canvas_gpu::UiStatistics* statistics = nullptr,
                                            render_canvas_gpu::DeviceImageSource deviceImages = {},
                                            float strength = 1) {
    auto framer = render::Framer::create(device);
    auto boxes = render_canvas_gpu::UiRenderer::create(device);
    RAWFRAME_EXPECT(framer.has_value() && boxes.has_value());
    if (!framer.has_value() || !boxes.has_value()) {
        return std::nullopt;
    }
    const std::array<render::FrameRecorder*, 1> kRecorders = {boxes->get()};
    for (int attempt = 0; attempt < 1000 && (**boxes).statistics().frames == 0; ++attempt) {
        (**boxes).fade(strength);
        (**boxes).prepare(&list, images, deviceImages);
        RAWFRAME_EXPECT(
            (*framer)->make(kRecorders, {.width = kSide, .height = kSide, .readBack = true}).value_or(false));
        RAWFRAME_EXPECT((*framer)->finish(test::kFrameWait).has_value());
        RAWFRAME_EXPECT((*framer)->statistics().mostUnnamedBytes == 0);
        if ((**boxes).statistics().frames != 0) {
            if (statistics != nullptr) {
                *statistics = (**boxes).statistics();
            }
            return (*framer)->pixels();
        }
        static_cast<void>((*framer)->pixels());
    }
    return std::nullopt;
}

} // namespace

RAWFRAME_TEST(ARoundedBoxIsDrawnWithItsBorder) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto tree = ui::Tree::create(4);
    RAWFRAME_EXPECT(tree.has_value());
    if (!tree.has_value()) {
        return;
    }
    ui::Tree& made = **tree;
    const ui::Node kPanel = *made.add(1);
    RAWFRAME_EXPECT(made.setLayout(kPanel, {.width = ui::pixels(48), .height = ui::pixels(32), .border = {4, 4, 4, 4}})
                        .has_value());
    RAWFRAME_EXPECT(made.setLook(kPanel, {.fill = 0xFF0000FF, .borderColor = 0xFFFFFFFF, .radius = 12}).has_value());
    RAWFRAME_EXPECT(made.layOut(kPanel, kSide, kSide).has_value());
    ui::DrawList list;
    RAWFRAME_EXPECT(made.draw(kPanel, 1, list).has_value() && list.boxes.size() == 1);
    const auto kPixels = drawn(*kDevice, list);
    RAWFRAME_EXPECT(kPixels.has_value());
    if (!kPixels.has_value()) {
        return;
    }
    // Red inside, white at its border, black past its rounded corner and
    // outside it; the corner's curve is smoothed between.
    RAWFRAME_EXPECT(near(at(*kPixels, 24, 16), {255, 0, 0}));
    RAWFRAME_EXPECT(near(at(*kPixels, 24, 1), {255, 255, 255}) && near(at(*kPixels, 1, 16), {255, 255, 255}));
    RAWFRAME_EXPECT(near(at(*kPixels, 0, 0), {0, 0, 0}) && near(at(*kPixels, 56, 40), {0, 0, 0}));
    const std::array<int, 4> kCurve = at(*kPixels, 3, 3);
    RAWFRAME_EXPECT(kCurve[0] > 20 && kCurve[0] < 250);
}

RAWFRAME_TEST(AClippingParentKeepsItsChildInside) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto tree = ui::Tree::create(4);
    if (!tree.has_value()) {
        return;
    }
    ui::Tree& made = **tree;
    const ui::Node kWindow = *made.add(1);
    const ui::Node kWide = *made.add(2);
    RAWFRAME_EXPECT(made.attach(kWindow, kWide).has_value());
    RAWFRAME_EXPECT(
        made.setLayout(kWindow, {.width = ui::pixels(32), .height = ui::pixels(32), .alignItems = ui::Align::Start})
            .has_value());
    // Wider than its parent, which shrinks it unless it may not.
    RAWFRAME_EXPECT(
        made.setLayout(kWide, {.width = ui::pixels(60), .height = ui::pixels(16), .shrink = 0}).has_value());
    RAWFRAME_EXPECT(made.setLook(kWindow, {.fill = 0x000080FF, .clip = true}).has_value());
    // Green at half alpha, over the blue.
    RAWFRAME_EXPECT(made.setLook(kWide, {.fill = 0x00FF0080}).has_value());
    RAWFRAME_EXPECT(made.layOut(kWindow, kSide, kSide).has_value());
    ui::DrawList list;
    RAWFRAME_EXPECT(made.draw(kWindow, 1, list).has_value() && list.boxes.size() == 2 && list.boxes[1].clip != 0);
    const auto kPixels = drawn(*kDevice, list);
    RAWFRAME_EXPECT(kPixels.has_value());
    if (!kPixels.has_value()) {
        return;
    }
    // Half green over the blue inside; past the window the child is kept
    // out, black; the window's lower half is its own blue.
    const std::array<int, 4> kInside = at(*kPixels, 16, 8);
    RAWFRAME_EXPECT(kInside[1] > 150 && kInside[2] > 40);
    RAWFRAME_EXPECT(near(at(*kPixels, 48, 8), {0, 0, 0}));
    RAWFRAME_EXPECT(near(at(*kPixels, 16, 24), {0, 0, 128}));
}

RAWFRAME_TEST(ANestedClipKeepsItsChildInsideEveryClipAbove) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto tree = ui::Tree::create(4);
    if (!tree.has_value()) {
        return;
    }
    ui::Tree& made = **tree;
    const ui::Node kOuter = *made.add(1);
    const ui::Node kInner = *made.add(2);
    const ui::Node kChild = *made.add(3);
    RAWFRAME_EXPECT(made.attach(kOuter, kInner).has_value());
    RAWFRAME_EXPECT(made.attach(kInner, kChild).has_value());
    // A blue window 40 square, in it a clear one 60 by 20 that clips too,
    // and in that a green one 60 by 30.
    RAWFRAME_EXPECT(
        made.setLayout(kOuter, {.width = ui::pixels(40), .height = ui::pixels(40), .alignItems = ui::Align::Start})
            .has_value());
    RAWFRAME_EXPECT(
        made.setLayout(kInner,
                       {.width = ui::pixels(60), .height = ui::pixels(20), .alignItems = ui::Align::Start, .shrink = 0})
            .has_value());
    RAWFRAME_EXPECT(
        made.setLayout(kChild, {.width = ui::pixels(60), .height = ui::pixels(30), .shrink = 0}).has_value());
    RAWFRAME_EXPECT(made.setLook(kOuter, {.fill = 0x000080FF, .clip = true}).has_value());
    RAWFRAME_EXPECT(made.setLook(kInner, {.clip = true}).has_value());
    RAWFRAME_EXPECT(made.setLook(kChild, {.fill = 0x00FF00FF}).has_value());
    RAWFRAME_EXPECT(made.layOut(kOuter, kSide, kSide).has_value());
    ui::DrawList list;
    RAWFRAME_EXPECT(made.draw(kOuter, 1, list).has_value() && list.boxes.size() == 2 && list.clips.size() == 3);
    const auto kPixels = drawn(*kDevice, list);
    RAWFRAME_EXPECT(kPixels.has_value());
    if (!kPixels.has_value()) {
        return;
    }
    // Green inside both; past the outer window though inside the inner
    // clip, black; below the inner clip though inside the green, blue.
    RAWFRAME_EXPECT(near(at(*kPixels, 20, 10), {0, 255, 0}));
    RAWFRAME_EXPECT(near(at(*kPixels, 50, 10), {0, 0, 0}));
    RAWFRAME_EXPECT(near(at(*kPixels, 20, 25), {0, 0, 128}));
}

namespace {

/// A texture `side` texels square, each texel `color(x, y)`, exact sRGB,
/// with a level below it at half its size, as a cooked texture has levels.
std::shared_ptr<const texture::Texture>
picture(std::uint32_t side, const std::function<std::array<std::uint8_t, 4>(std::uint32_t, std::uint32_t)>& color) {
    texture::Texture made{.format = texture::Format::Rgba8Srgb};
    texture::Level level{.width = side, .height = side, .bytes = {}};
    for (std::uint32_t y = 0; y < side; ++y) {
        for (std::uint32_t x = 0; x < side; ++x) {
            for (const std::uint8_t kChannel : color(x, y)) {
                level.bytes.push_back(std::byte{kChannel});
            }
        }
    }
    made.levels.push_back(std::move(level));
    made.levels.push_back(texture::Level{.width = side / 2, .height = side / 2, .bytes = {}});
    made.levels.back().bytes.resize(std::size_t{side / 2} * (side / 2) * 4, std::byte{0});
    return std::make_shared<const texture::Texture>(std::move(made));
}

} // namespace

RAWFRAME_TEST(AnImageIsDrawnStretchedOrInNineSlices) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto tree = ui::Tree::create(4);
    if (!tree.has_value()) {
        return;
    }
    ui::Tree& made = **tree;
    const ui::Node kRow = *made.add(1);
    const ui::Node kQuarters = *made.add(2);
    const ui::Node kFramed = *made.add(3);
    RAWFRAME_EXPECT(made.attach(kRow, kQuarters).has_value() && made.attach(kRow, kFramed).has_value());
    RAWFRAME_EXPECT(
        made.setLayout(kRow, {.width = ui::pixels(64), .height = ui::pixels(64), .alignItems = ui::Align::Start})
            .has_value());
    RAWFRAME_EXPECT(made.setLayout(kQuarters, {.width = ui::pixels(24), .height = ui::pixels(24)}).has_value());
    RAWFRAME_EXPECT(made.setLayout(kFramed, {.width = ui::pixels(40), .height = ui::pixels(40)}).has_value());
    // Four colored texels stretched over 24 pixels; a frame one texel wide
    // in nine slices over 40, its border kept a pixel wide.
    RAWFRAME_EXPECT(made.setLook(kQuarters, {.image = 1}).has_value());
    RAWFRAME_EXPECT(made.setLook(kFramed, {.fill = 0x000080FF, .image = 2, .imageSlice = {1, 1, 1, 1}}).has_value());
    RAWFRAME_EXPECT(made.layOut(kRow, kSide, kSide).has_value());
    ui::DrawList list;
    RAWFRAME_EXPECT(made.draw(kRow, 1, list).has_value() && list.images.size() == 2);
    const auto kQuartersPicture = picture(2, [](std::uint32_t x, std::uint32_t y) {
        return y == 0 ? (x == 0 ? std::array<std::uint8_t, 4>{255, 0, 0, 255}
                                : std::array<std::uint8_t, 4>{0, 255, 0, 255})
                      : (x == 0 ? std::array<std::uint8_t, 4>{0, 0, 255, 255}
                                : std::array<std::uint8_t, 4>{255, 255, 255, 255});
    });
    // A red frame around a clear middle: the fill shows through.
    const auto kFramePicture = picture(4, [](std::uint32_t x, std::uint32_t y) {
        const bool kEdge = x == 0 || y == 0 || x == 3 || y == 3;
        return kEdge ? std::array<std::uint8_t, 4>{255, 0, 0, 255} : std::array<std::uint8_t, 4>{0, 0, 0, 0};
    });
    const auto kPixels = drawn(*kDevice, list, [&](std::uint64_t id) {
        return id == 1 ? kQuartersPicture : (id == 2 ? kFramePicture : nullptr);
    });
    RAWFRAME_EXPECT(kPixels.has_value());
    if (!kPixels.has_value()) {
        return;
    }
    RAWFRAME_EXPECT(near(at(*kPixels, 4, 4), {255, 0, 0}));
    RAWFRAME_EXPECT(near(at(*kPixels, 20, 4), {0, 255, 0}));
    RAWFRAME_EXPECT(near(at(*kPixels, 4, 20), {0, 0, 255}));
    RAWFRAME_EXPECT(near(at(*kPixels, 20, 20), {255, 255, 255}));
    // The frame at x 24 to 64: its edge a pixel of red, its middle the
    // fill's blue, however wide.
    RAWFRAME_EXPECT(near(at(*kPixels, 24, 20), {255, 0, 0}));
    RAWFRAME_EXPECT(near(at(*kPixels, 26, 20), {0, 0, 128}));
    RAWFRAME_EXPECT(near(at(*kPixels, 44, 1), {0, 0, 128}));
    RAWFRAME_EXPECT(near(at(*kPixels, 44, 0), {255, 0, 0}));
    // Kept uncompressed for its sides alone, it is filtered: red into green.
    auto smooth = std::make_shared<texture::Texture>(*kQuartersPicture);
    smooth->smooth = true;
    const auto kMixed = drawn(*kDevice, list, [&](std::uint64_t id) {
        return id == 1 ? std::shared_ptr<const texture::Texture>{smooth} : (id == 2 ? kFramePicture : nullptr);
    });
    RAWFRAME_EXPECT(kMixed.has_value() && at(*kMixed, 12, 3)[0] > 100 && at(*kMixed, 12, 3)[1] > 100);
    // One the device refuses, compressed in blocks it does not fill: white.
    texture::Texture odd{.format = texture::Format::Bc7Srgb};
    odd.levels.push_back({.width = 6, .height = 4, .bytes = std::vector<std::byte>(32)});
    const auto kOdd = std::make_shared<const texture::Texture>(std::move(odd));
    const auto kRefused = drawn(*kDevice, list, [&](std::uint64_t id) {
        return id == 1 ? kOdd : (id == 2 ? kFramePicture : nullptr);
    });
    RAWFRAME_EXPECT(kRefused.has_value() && near(at(*kRefused, 4, 4), {255, 255, 255}) &&
                    near(at(*kRefused, 24, 20), {255, 0, 0}));
}

RAWFRAME_TEST(AShadowFadesOutsideItsBoxAndInsideAnInsetOne) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto tree = ui::Tree::create(4);
    if (!tree.has_value()) {
        return;
    }
    ui::Tree& made = **tree;
    const ui::Node kWindow = *made.add(1);
    const ui::Node kCard = *made.add(2);
    const ui::Node kWell = *made.add(3);
    RAWFRAME_EXPECT(made.attach(kWindow, kCard).has_value() && made.attach(kWindow, kWell).has_value());
    RAWFRAME_EXPECT(made.setLayout(kWindow,
                                   {.width = ui::pixels(64),
                                    .height = ui::pixels(64),
                                    .direction = ui::Direction::Column,
                                    .alignItems = ui::Align::Start,
                                    .gap = 12,
                                    .padding = {12, 12, 4, 4}})
                        .has_value());
    RAWFRAME_EXPECT(made.setLayout(kCard, {.width = ui::pixels(20), .height = ui::pixels(20)}).has_value());
    RAWFRAME_EXPECT(made.setLayout(kWell, {.width = ui::pixels(40), .height = ui::pixels(20)}).has_value());
    // A white card casting red over 8 pixels; a blue well darkened green
    // inside its edge over 4.
    RAWFRAME_EXPECT(
        made.setLook(kCard, {.fill = 0xFFFFFFFF, .outerShadow = {.color = 0xFF0000FF, .blur = 8}}).has_value());
    RAWFRAME_EXPECT(
        made.setLook(kWell, {.fill = 0x0000FFFF, .innerShadow = {.color = 0x00FF00FF, .blur = 4}}).has_value());
    RAWFRAME_EXPECT(made.layOut(kWindow, kSide, kSide).has_value());
    ui::DrawList list;
    RAWFRAME_EXPECT(made.draw(kWindow, 1, list).has_value() && list.shadows.size() == 2);
    const auto kPixels = drawn(*kDevice, list);
    RAWFRAME_EXPECT(kPixels.has_value());
    if (!kPixels.has_value()) {
        return;
    }
    // The card from (12, 4) to (32, 24): white inside, untouched by its
    // shadow; red just past its edge, fading with distance, none far off.
    RAWFRAME_EXPECT(near(at(*kPixels, 22, 14), {255, 255, 255}));
    const int kNear = at(*kPixels, 33, 14)[0];
    const int kFar = at(*kPixels, 39, 14)[0];
    RAWFRAME_EXPECT(kNear > 120 && kFar > 10 && kFar < kNear && at(*kPixels, 33, 14)[1] < 10);
    RAWFRAME_EXPECT(at(*kPixels, 52, 14)[0] < 8);
    // The well from (12, 36) to (52, 56): green over its blue at its edge,
    // its own blue at its middle.
    const std::array<int, 4> kEdge = at(*kPixels, 32, 36);
    RAWFRAME_EXPECT(kEdge[1] > 120 && kEdge[2] < 230);
    RAWFRAME_EXPECT(near(at(*kPixels, 32, 46), {0, 0, 255}, 12));
}

RAWFRAME_TEST(AGradientMovesThroughOklabOverItsFill) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto tree = ui::Tree::create(4);
    if (!tree.has_value()) {
        return;
    }
    ui::Tree& made = **tree;
    const ui::Node kWindow = *made.add(1);
    const ui::Node kBar = *made.add(2);
    const ui::Node kSpot = *made.add(3);
    RAWFRAME_EXPECT(made.attach(kWindow, kBar).has_value() && made.attach(kWindow, kSpot).has_value());
    RAWFRAME_EXPECT(made.setLayout(kWindow,
                                   {.width = ui::pixels(64),
                                    .height = ui::pixels(64),
                                    .direction = ui::Direction::Column,
                                    .alignItems = ui::Align::Start})
                        .has_value());
    RAWFRAME_EXPECT(made.setLayout(kBar, {.width = ui::pixels(64), .height = ui::pixels(16)}).has_value());
    RAWFRAME_EXPECT(made.setLayout(kSpot, {.width = ui::pixels(32), .height = ui::pixels(32)}).has_value());
    // Red to blue left to right; a radial white to clear over green.
    RAWFRAME_EXPECT(made.setLook(kBar,
                                 {.fill = 0x000000FF,
                                  .gradient = {.kind = ui::GradientLook::Kind::Linear,
                                               .angle = 90,
                                               .colors = {0xFF0000FF, 0x0000FFFF},
                                               .positions = {0, 1},
                                               .stops = 2}})
                        .has_value());
    RAWFRAME_EXPECT(made.setLook(kSpot,
                                 {.fill = 0x00FF00FF,
                                  .gradient = {.kind = ui::GradientLook::Kind::Radial,
                                               .colors = {0xFFFFFFFF, 0xFFFFFF00},
                                               .positions = {0, 1},
                                               .stops = 2}})
                        .has_value());
    RAWFRAME_EXPECT(made.layOut(kWindow, kSide, kSide).has_value());
    ui::DrawList list;
    RAWFRAME_EXPECT(made.draw(kWindow, 1, list).has_value() && list.gradients.size() == 3);
    const auto kPixels = drawn(*kDevice, list);
    RAWFRAME_EXPECT(kPixels.has_value());
    if (!kPixels.has_value()) {
        return;
    }
    // At each end, a pixel's center is a little way toward the other stop.
    RAWFRAME_EXPECT(near(at(*kPixels, 0, 8), {255, 0, 0}, 16));
    RAWFRAME_EXPECT(near(at(*kPixels, 63, 8), {0, 0, 255}, 16));
    // Halfway, Oklab's purple: green in it, as a mix in linear light has
    // none (that would be 188, 0, 186).
    RAWFRAME_EXPECT(near(at(*kPixels, 32, 8), {140, 83, 162}, 8));
    // The spot white at its center, its fill's green at its corner.
    RAWFRAME_EXPECT(near(at(*kPixels, 16, 32), {255, 255, 255}, 8));
    const std::array<int, 4> kCorner = at(*kPixels, 1, 17);
    RAWFRAME_EXPECT(kCorner[1] > 200 && kCorner[0] < 120);
}

RAWFRAME_TEST(AGlyphRunWaitsBetweenBoxesItDoesNotJoin) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    ui::DrawList list;
    list.clips.push_back({});
    list.gradients.push_back({});
    list.boxes.push_back({.rect = {.x = 0, .y = 0, .width = 32, .height = 64}, .fill = {1, 0, 0, 1}});
    list.boxes.push_back({.rect = {.x = 32, .y = 0, .width = 32, .height = 64}, .fill = {0, 0, 1, 1}});
    list.glyphRuns.push_back({.size = 16, .color = {1, 1, 1, 1}, .x = 8, .y = 40, .first = 0, .count = 1});
    // A glyph with an image, which waits for the atlas the list lacks (a
    // run of spaces alone waits for nothing).
    list.glyphs.push_back({.id = 1,
                           .image = {.x = 8, .y = 28, .width = 12, .height = 12},
                           .atlas = {.x = 0, .y = 0, .width = 12, .height = 12}});
    list.commands = {{.kind = ui::DrawCommand::Kind::Box, .index = 0},
                     {.kind = ui::DrawCommand::Kind::Glyphs, .index = 0},
                     {.kind = ui::DrawCommand::Kind::Box, .index = 1}};
    render_canvas_gpu::UiStatistics statistics;
    const auto kPixels = drawn(*kDevice, list, {}, &statistics);
    RAWFRAME_EXPECT(kPixels.has_value());
    if (!kPixels.has_value()) {
        return;
    }
    RAWFRAME_EXPECT(near(at(*kPixels, 8, 36), {255, 0, 0}) && near(at(*kPixels, 48, 36), {0, 0, 255}));
    RAWFRAME_EXPECT(statistics.boxes == 2 && statistics.shadows == 0 && statistics.glyphRunsWaiting == 1);
}

RAWFRAME_TEST(AGlyphsCoverageIsDrawnFromTheAtlasInItsRunsColor) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    // An atlas of two glyphs: a block four texels square covered whole but
    // for one texel half covered, and a bar a texel wide.
    ui::GlyphAtlas atlas{.side = 16, .coverage = std::vector<std::uint8_t>(16 * 16, 0), .revision = 1};
    for (std::uint32_t y = 2; y < 6; ++y) {
        for (std::uint32_t x = 2; x < 6; ++x) {
            atlas.coverage[(y * 16) + x] = 255;
        }
    }
    atlas.coverage[(5 * 16) + 5] = 128;
    for (std::uint32_t y = 8; y < 16; ++y) {
        atlas.coverage[(y * 16) + 10] = 255;
    }
    ui::DrawList list;
    list.clips.push_back({});
    // The second run is clipped to the picture's left half.
    list.clips.push_back({.rect = {.x = 0, .y = 0, .width = 32, .height = 64}});
    list.gradients.push_back({});
    list.atlas = &atlas;
    list.glyphRuns.push_back({.size = 4, .color = {1, 1, 1, 1}, .x = 10, .y = 24, .first = 0, .count = 2});
    list.glyphRuns.push_back(
        {.size = 8, .color = {0, 0.5F, 0, 0.5F}, .x = 28, .y = 48, .first = 2, .count = 2, .clip = 1});
    list.glyphs.push_back({.id = 1,
                           .image = {.x = 10, .y = 20, .width = 4, .height = 4},
                           .atlas = {.x = 2, .y = 2, .width = 4, .height = 4}});
    // A space: no image.
    list.glyphs.push_back({.id = 2, .x = 4});
    list.glyphs.push_back({.id = 3,
                           .image = {.x = 30, .y = 40, .width = 1, .height = 8},
                           .atlas = {.x = 10, .y = 8, .width = 1, .height = 8}});
    list.glyphs.push_back({.id = 3,
                           .x = 6,
                           .image = {.x = 34, .y = 40, .width = 1, .height = 8},
                           .atlas = {.x = 10, .y = 8, .width = 1, .height = 8}});
    list.commands = {{.kind = ui::DrawCommand::Kind::Glyphs, .index = 0},
                     {.kind = ui::DrawCommand::Kind::Glyphs, .index = 1}};
    render_canvas_gpu::UiStatistics statistics;
    const auto kPixels = drawn(*kDevice, list, {}, &statistics);
    RAWFRAME_EXPECT(kPixels.has_value());
    if (!kPixels.has_value()) {
        return;
    }
    RAWFRAME_EXPECT(near(at(*kPixels, 10, 20), {255, 255, 255}) && near(at(*kPixels, 12, 22), {255, 255, 255}));
    // Half covered, half the light: 188 in sRGB.
    RAWFRAME_EXPECT(near(at(*kPixels, 13, 23), {188, 188, 188}, 4));
    RAWFRAME_EXPECT(near(at(*kPixels, 9, 20), {0, 0, 0}) && near(at(*kPixels, 14, 22), {0, 0, 0}));
    // Half-transparent green inside the clip, nothing past it.
    RAWFRAME_EXPECT(near(at(*kPixels, 30, 44), {0, 188, 0}, 4) && near(at(*kPixels, 31, 44), {0, 0, 0}));
    RAWFRAME_EXPECT(near(at(*kPixels, 34, 44), {0, 0, 0}));
    RAWFRAME_EXPECT(statistics.glyphRuns == 2 && statistics.glyphs == 4 && statistics.glyphRunsWaiting == 0);
}

RAWFRAME_TEST(AGlyphsFieldIsDrawnScaledWithAPixelWideEdge) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    // A field of eight texels square with two of spread: a square
    // from texel 2 to texel 6 on both axes, every channel its distance,
    // drawn four times its size from half a pixel past 8, so its left edge
    // falls on the middle of pixel 16.
    constexpr std::uint32_t kSpread = 2;
    ui::FieldAtlas fields{.side = 16,
                          .pixels = std::vector<std::uint8_t>(16 * 16 * 4, 0),
                          .revision = 1,
                          .pixelSize = 8,
                          .spread = kSpread};
    for (std::uint32_t y = 0; y < 8; ++y) {
        for (std::uint32_t x = 0; x < 8; ++x) {
            const float kX = static_cast<float>(x) + 0.5F;
            const float kY = static_cast<float>(y) + 0.5F;
            // Inside positive, by the nearer edge's axis.
            const float kInside = std::min(std::min(kX - 2, 6 - kX), std::min(kY - 2, 6 - kY));
            const float kByte = std::clamp(128.0F + (128.0F * kInside / kSpread), 0.0F, 255.0F);
            for (std::uint32_t channel = 0; channel < 4; ++channel) {
                fields.pixels[(((y * 16) + x) * 4) + channel] = static_cast<std::uint8_t>(std::lround(kByte));
            }
        }
    }
    ui::DrawList list;
    list.clips.push_back({});
    list.gradients.push_back({});
    list.fields = &fields;
    list.glyphRuns.push_back(
        {.size = 32, .color = {1, 1, 1, 1}, .x = 8.5F, .y = 32, .first = 0, .count = 1, .field = true});
    list.glyphs.push_back({.id = 1,
                           .image = {.x = 8.5F, .y = 8, .width = 32, .height = 32},
                           .atlas = {.x = 0, .y = 0, .width = 8, .height = 8}});
    list.commands = {{.kind = ui::DrawCommand::Kind::Glyphs, .index = 0}};
    render_canvas_gpu::UiStatistics statistics;
    const auto kPixels = drawn(*kDevice, list, {}, &statistics);
    RAWFRAME_EXPECT(kPixels.has_value());
    if (!kPixels.has_value()) {
        return;
    }
    // Inside whole, outside nothing, and the edge's pixel half covered:
    // 188 in sRGB; a pixel past it, the next before it, whole and none.
    RAWFRAME_EXPECT(near(at(*kPixels, 24, 24), {255, 255, 255}) && near(at(*kPixels, 10, 24), {0, 0, 0}));
    RAWFRAME_EXPECT(near(at(*kPixels, 16, 24), {188, 188, 188}, 8));
    RAWFRAME_EXPECT(near(at(*kPixels, 17, 24), {255, 255, 255}, 4) && near(at(*kPixels, 15, 24), {0, 0, 0}, 4));
    RAWFRAME_EXPECT(statistics.glyphRuns == 1 && statistics.fieldRuns == 1 && statistics.glyphRunsWaiting == 0);
}

RAWFRAME_TEST(AColorGlyphIsDrawnInItsOwnColorsBesideCoverage) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    // One run, half transparent: a color glyph of four texels
    // square, red on its left half and half-transparent blue over red on
    // its right (sRGB 188, 0, 188 premultiplied), and a coverage block.
    ui::ColorAtlas colors{.side = 16, .pixels = std::vector<std::uint8_t>(16 * 16 * 4, 0), .revision = 1};
    for (std::uint32_t y = 0; y < 4; ++y) {
        for (std::uint32_t x = 0; x < 4; ++x) {
            const std::array<std::uint8_t, 4> kTexel =
                x < 2 ? std::array<std::uint8_t, 4>{255, 0, 0, 255} : std::array<std::uint8_t, 4>{188, 0, 188, 255};
            std::ranges::copy(kTexel, colors.pixels.begin() + static_cast<std::ptrdiff_t>(((y * 16) + x) * 4));
        }
    }
    ui::GlyphAtlas atlas{.side = 16, .coverage = std::vector<std::uint8_t>(16 * 16, 255), .revision = 1};
    ui::DrawList list;
    list.clips.push_back({});
    list.gradients.push_back({});
    list.atlas = &atlas;
    list.colors = &colors;
    list.glyphRuns.push_back({.size = 4, .color = {0, 0.5F, 0, 0.5F}, .x = 8, .y = 12, .first = 0, .count = 2});
    list.glyphs.push_back({.id = 1,
                           .image = {.x = 8, .y = 8, .width = 4, .height = 4},
                           .atlas = {.x = 0, .y = 0, .width = 4, .height = 4},
                           .color = true});
    list.glyphs.push_back({.id = 2,
                           .x = 8,
                           .image = {.x = 16, .y = 8, .width = 4, .height = 4},
                           .atlas = {.x = 0, .y = 0, .width = 4, .height = 4}});
    list.commands = {{.kind = ui::DrawCommand::Kind::Glyphs, .index = 0}};
    render_canvas_gpu::UiStatistics statistics;
    const auto kPixels = drawn(*kDevice, list, {}, &statistics);
    RAWFRAME_EXPECT(kPixels.has_value());
    if (!kPixels.has_value()) {
        return;
    }
    // Its own colors at the run's half alpha over black: linear 0.5 red,
    // 188 in sRGB; 0.25 red and blue, 137; the coverage glyph in the run's
    // half-transparent green, 188.
    RAWFRAME_EXPECT(near(at(*kPixels, 9, 9), {188, 0, 0}, 4) && near(at(*kPixels, 11, 9), {137, 0, 137}, 4));
    RAWFRAME_EXPECT(near(at(*kPixels, 17, 9), {0, 188, 0}, 4) && near(at(*kPixels, 13, 9), {0, 0, 0}));
    RAWFRAME_EXPECT(statistics.glyphRuns == 1 && statistics.colorRuns == 1 && statistics.glyphRunsWaiting == 0);
}

// An image on the device: a texture another device shares, its picture a
// red box placed there by that device's frame, opened here and drawn
// stretched where the image is, never uploaded. Runs where the adapter
// shares textures.
RAWFRAME_TEST(AnImageOnTheDeviceIsDrawnWhereItIs) {
    const auto kMaker = opened();
    const auto kDevice = opened();
    if (kMaker == nullptr || kDevice == nullptr) {
        return;
    }
    if (!kMaker->adapter()->sharedTextures) {
        std::puts("skip: the adapter shares no textures");
        return;
    }
    const auto kMade = kMaker->share(8, 8);
    RAWFRAME_EXPECT(kMade.has_value());
    if (!kMade.has_value()) {
        return;
    }
    const auto kDescribed = kMaker->describe(*kMade);
    RAWFRAME_EXPECT(kDescribed.has_value());
    if (!kDescribed.has_value()) {
        return;
    }
    const auto kOpened = kDevice->openShared(*kDescribed);
    render::closeHandles(*kDescribed);
    RAWFRAME_EXPECT(kOpened.has_value());
    if (!kOpened.has_value()) {
        return;
    }
    // The maker's picture: a red box over all of it, placed into the
    // texture and handed over.
    auto redTree = ui::Tree::create(1);
    if (!redTree.has_value()) {
        return;
    }
    const ui::Node kRed = *(**redTree).add(1);
    RAWFRAME_EXPECT((**redTree).setLayout(kRed, {.width = ui::pixels(64), .height = ui::pixels(64)}).has_value());
    RAWFRAME_EXPECT((**redTree).setLook(kRed, {.fill = 0xFF0000FF}).has_value());
    RAWFRAME_EXPECT((**redTree).layOut(kRed, kSide, kSide).has_value());
    ui::DrawList redList;
    RAWFRAME_EXPECT((**redTree).draw(kRed, 1, redList).has_value());
    auto framer = render::Framer::create(*kMaker);
    auto boxes = render_canvas_gpu::UiRenderer::create(*kMaker);
    RAWFRAME_EXPECT(framer.has_value() && boxes.has_value());
    if (!framer.has_value() || !boxes.has_value()) {
        return;
    }
    const std::array<render::FrameRecorder*, 1> kRecorders = {boxes->get()};
    for (int frame = 0; frame < 1000 && (*framer)->statistics().imagesPlaced == 0; ++frame) {
        (**boxes).prepare(&redList);
        RAWFRAME_EXPECT(
            (*framer)->make(kRecorders, {.width = kSide, .height = kSide, .images = {*kMade}}).value_or(false));
        RAWFRAME_EXPECT((*framer)->finish(test::kFrameWait).has_value());
    }
    RAWFRAME_EXPECT((*framer)->statistics().imagesPlaced == 1 && kDevice->sharedReady(*kOpened));
    // Here, a 24 pixel node showing it, the rest of the picture cleared.
    auto tree = ui::Tree::create(2);
    if (!tree.has_value()) {
        return;
    }
    const ui::Node kRow = *(**tree).add(1);
    const ui::Node kShown = *(**tree).add(2);
    RAWFRAME_EXPECT((**tree).attach(kRow, kShown).has_value());
    RAWFRAME_EXPECT(
        (**tree)
            .setLayout(kRow, {.width = ui::pixels(64), .height = ui::pixels(64), .alignItems = ui::Align::Start})
            .has_value());
    RAWFRAME_EXPECT((**tree).setLayout(kShown, {.width = ui::pixels(24), .height = ui::pixels(24)}).has_value());
    RAWFRAME_EXPECT((**tree).setLook(kShown, {.image = 7}).has_value());
    RAWFRAME_EXPECT((**tree).layOut(kRow, kSide, kSide).has_value());
    ui::DrawList list;
    RAWFRAME_EXPECT((**tree).draw(kRow, 1, list).has_value() && list.images.size() == 1);
    render_canvas_gpu::UiStatistics statistics;
    const auto kPixels =
        drawn(*kDevice, list, {}, &statistics, [&](std::uint64_t id) -> std::optional<ui::UiFrames::DeviceImage> {
            if (id != 7) {
                return std::nullopt;
            }
            return ui::UiFrames::DeviceImage{.texture = *kOpened, .width = 8, .height = 8};
        });
    RAWFRAME_EXPECT(kPixels.has_value());
    if (!kPixels.has_value()) {
        return;
    }
    RAWFRAME_EXPECT(near(at(*kPixels, 4, 4), {255, 0, 0}) && near(at(*kPixels, 20, 20), {255, 0, 0}));
    RAWFRAME_EXPECT(near(at(*kPixels, 40, 40), {0, 0, 0}));
    RAWFRAME_EXPECT(statistics.images == 1 && statistics.imagesWaiting == 0);
}

RAWFRAME_TEST(AListThatFadesHidesWhatItHid) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    // White over all, and a red box on it, half as strong over black.
    ui::DrawList list;
    list.clips.emplace_back();
    list.gradients.emplace_back();
    list.commands = {{.kind = ui::DrawCommand::Kind::Box, .index = 0},
                     {.kind = ui::DrawCommand::Kind::Box, .index = 1}};
    list.boxes.push_back({.rect = {0, 0, kSide, kSide}, .fill = {1, 1, 1, 1}});
    list.boxes.push_back({.rect = {8, 8, 16, 16}, .fill = {1, 0, 0, 1}});
    const auto kPixels = drawn(*kDevice, list, {}, nullptr, {}, 0.5F);
    RAWFRAME_EXPECT(kPixels.has_value());
    if (!kPixels.has_value()) {
        return;
    }
    RAWFRAME_EXPECT(near(at(*kPixels, 40, 40), {188, 188, 188}) && near(at(*kPixels, 16, 16), {188, 0, 0}));
}

RAWFRAME_TEST(ALoadingNeverGoesBackAndGivesWayToThePicture) {
    render_canvas_gpu::LoadingScreen screen;
    screen.shows(nullptr);
    const auto kAt = [&screen](std::int64_t milliseconds, std::uint32_t left, bool over = false) {
        const ui::DrawList* list = screen.at({.nanoseconds = milliseconds * 1'000'000}, left, over, 1280, 720, 1);
        return list != nullptr ? std::optional{list->boxes.size()} : std::nullopt;
    };
    // The ground alone at first; then more is found than was done, twice.
    RAWFRAME_EXPECT(kAt(0, 4) == 1);
    float before = 0;
    for (std::int64_t step = 1; const std::uint32_t kLeft : {3U, 60U, 40U, 90U, 45U, 1U}) {
        RAWFRAME_EXPECT(kAt(step * 200, kLeft) == (step < 3 ? 1 : 4));
        RAWFRAME_EXPECT(screen.share() >= before && screen.share() < 1);
        before = screen.share();
        ++step;
    }
    // One that nothing is left of as it is first asked for never shows.
    RAWFRAME_EXPECT(render_canvas_gpu::LoadingScreen{}.at({}, 0, true, 1280, 720, 1) == nullptr);
    // Whole: it fades over the picture and is gone, whatever loads later.
    RAWFRAME_EXPECT(kAt(1'300, 0, true) == 4 && screen.share() == 1);
    RAWFRAME_EXPECT(!kAt(1'600, 0, true).has_value() && !kAt(1'700, 9).has_value());
    // One whose bar never showed has nothing to fill, nor has one that is over
    // with something left: each fades at once.
    for (const std::uint32_t kLeft : {0U, 2U}) {
        render_canvas_gpu::LoadingScreen other;
        other.shows(nullptr);
        const std::int64_t kOver = kLeft == 0 ? 400'000'000 : 2'000'000'000;
        static_cast<void>(other.at({}, 4, false, 1280, 720, 1));
        static_cast<void>(other.at({.nanoseconds = kOver}, kLeft, true, 1280, 720, 1));
        RAWFRAME_EXPECT(other.fades());
    }
}

RAWFRAME_TEST(AGamesOwnLoadingMovesByHowFarItIs) {
    render_canvas_gpu::LoadingScreen screen;
    // A view wider than the picture of its ground, which is twice as wide as high.
    const auto kAt = [&screen](std::int64_t milliseconds, std::uint32_t left, bool over = false) {
        return screen.at({.nanoseconds = milliseconds * 1'000'000}, left, over, 3000, 1080, 1);
    };
    // Not known yet whether the game has a picture: no bar, though it is time.
    static_cast<void>(kAt(0, 4));
    RAWFRAME_EXPECT(kAt(1'000, 4)->boxes.size() == 1);
    // Over that ground a line from its left edge to its right, half way down it,
    // and a picture at the line's head.
    world_kest::LoadingLayers picture;
    picture.ground = 0xFFFFFFFF;
    picture.layers = {
        {.name = "ground", .image = 5, .fit = world_kest::LoadingFit::Cover},
        {.name = "line",
         .on = 0,
         .color = 0xFF0000FF,
         .y = {{0.5F, 0}, {0.5F, 0}},
         .width = {.to = {.share = 1}},
         .height = {{0, 4}, {0, 4}}},
        {.name = "head", .on = 1, .image = 7, .x = {{1, -100}, {1, -100}}, .width = {{0, 100}, {0, 100}}}};
    screen.shows(std::make_shared<const world_kest::LoadingLayers>(picture), {{5, 2.0F}, {7, 1.0F}});
    const ui::DrawList* list = kAt(1'010, 4);
    // Nothing is done: the line has no length and is not drawn. The ground's
    // picture fills the view, 210 of its 1500 pixels cut above and below.
    RAWFRAME_EXPECT(list->boxes.size() == 1 && list->boxes[0].fill[0] == 1 && list->images.size() == 2 &&
                    list->images[1].image == 7 && list->images[1].rect.x == -100);
    const ui::Rect kGround = list->images[0].rect;
    const ui::Rect kUv = list->images[0].uv;
    RAWFRAME_EXPECT(kGround.x == 0 && kGround.y == 0 && kGround.width == 3000 && kGround.height == 1080 && kUv.x == 0 &&
                    kUv.width == 1 && std::abs(kUv.y - 0.14F) < 1e-4F && std::abs(kUv.height - 0.72F) < 1e-4F);
    // Half is done, and long enough for the drawn share to be there.
    static_cast<void>(kAt(1'020, 2));
    list = kAt(9'000, 2);
    RAWFRAME_EXPECT(list->boxes.size() == 2 && std::abs(list->boxes[1].rect.width - 1500) < 1 &&
                    std::abs(list->boxes[1].rect.y - 540) < 0.01F && std::abs(list->images[1].rect.x - 1400) < 1);
    // Over half way, the line goes the rest of it in half the time of the whole,
    // the game still covered.
    static_cast<void>(kAt(9'010, 0, true));
    list = kAt(9'110, 0, true);
    RAWFRAME_EXPECT(!screen.fades() && screen.strength() == 1 && list->boxes[1].rect.width > 2300 &&
                    list->boxes[1].rect.width < 2400);
    list = kAt(9'210, 0, true);
    RAWFRAME_EXPECT(screen.fades() && screen.strength() == 1 && list->boxes[1].rect.width == 3000);
    // It fades as a whole: none of it by itself.
    list = kAt(9'335, 0, true);
    RAWFRAME_EXPECT(std::abs(screen.strength() - 0.5F) < 0.01F && list->boxes[0].fill[3] == 1 &&
                    list->images[1].tint[3] == 1);
    // One that takes no time goes at once.
    picture.fade = 0;
    screen.shows(std::make_shared<const world_kest::LoadingLayers>(picture));
    RAWFRAME_EXPECT(kAt(9'340, 0, true) == nullptr && screen.gone());
}
