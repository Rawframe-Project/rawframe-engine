// The canvas's GPU half on lavapipe: a frame the queue stage could
// have built drawn into an offscreen target and read back. A 2 by 2 texture
// lands the right way up, each texel whole (exact textures are sampled
// nearest); a half-clear sprite drawn after it blends over it in linear
// light; a draw whose texture is not ready is left out; and a texture is
// uploaded once, and again only when a reload replaces it; and draws blend
// by their materials: added, multiplied, a sprite with no texture
// drawn white, and an emission added where nothing covers; and particles
// and ribbons drawn over the sprites through the scene's device half, each
// by its material's blend. Skips where no
// adapter answers, unless RAWFRAME_REQUIRE_GPU is set. Frames are made by
// `render`'s framer, as the frame participant makes them.

#include "rawframe/particles/particles.h"
#include "rawframe/render/device.h"
#include "rawframe/render/errors.h"
#include "rawframe/render/frame.h"
#include "rawframe/render/textures.h"
#include "rawframe/render_canvas_gpu/renderer.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

using namespace rawframe;
using render_canvas::CanvasDraw;
using render_canvas::CanvasFrame;
using render_canvas::CanvasVertex;

namespace {

bool required() {
    const char* value = std::getenv("RAWFRAME_REQUIRE_GPU");
    return value != nullptr && value[0] != '\0';
}

std::unique_ptr<render::Device> opened(render::DeviceSettings settings = {.adapters = render::Adapters::Any}) {
    auto device = render::Device::request(settings);
    if (!device.has_value()) {
        return nullptr;
    }
    for (int poll = 0; poll < 1000; ++poll) {
        const auto kOpen = (*device)->open();
        if (!kOpen.has_value()) {
            RAWFRAME_EXPECT(!required());
            std::puts("skip: no adapter");
            return nullptr;
        }
        if (*kOpen) {
            return std::move(*device);
        }
    }
    return nullptr;
}

constexpr std::uint32_t kSide = 64;
constexpr std::uint64_t kQuarters = 7;
constexpr std::uint64_t kWhite = 8;
constexpr std::uint64_t kMissing = 9;

/// A quad from (`left`, `top`) to (`right`, `bottom`) in the canvas's clip
/// space, y up, the whole texture across it.
void quad(CanvasFrame& frame,
          std::uint64_t texture,
          float left,
          float top,
          float right,
          float bottom,
          std::uint32_t color,
          std::uint32_t material = 0) {
    const auto kFirst = static_cast<std::uint32_t>(frame.vertices.size());
    frame.vertices.push_back(CanvasVertex{.x = left, .y = top, .u = 0, .v = 0, .color = color});
    frame.vertices.push_back(CanvasVertex{.x = right, .y = top, .u = 1, .v = 0, .color = color});
    frame.vertices.push_back(CanvasVertex{.x = right, .y = bottom, .u = 1, .v = 1, .color = color});
    frame.vertices.push_back(CanvasVertex{.x = left, .y = bottom, .u = 0, .v = 1, .color = color});
    const auto kIndex = static_cast<std::uint32_t>(frame.indices.size());
    for (const std::uint32_t kCorner : {0U, 1U, 2U, 0U, 2U, 3U}) {
        frame.indices.push_back(kFirst + kCorner);
    }
    frame.draws.push_back(CanvasDraw{.texture = texture, .material = material, .firstIndex = kIndex, .indexCount = 6});
}

std::shared_ptr<const texture::Texture> image(std::uint32_t side, std::initializer_list<std::uint8_t> texels) {
    auto made = std::make_shared<texture::Texture>();
    made->format = texture::Format::Rgba8Srgb;
    made->levels.push_back(texture::Level{.width = side, .height = side, .bytes = {}});
    for (const std::uint8_t kByte : texels) {
        made->levels[0].bytes.push_back(static_cast<std::byte>(kByte));
    }
    return made;
}

bool near(const std::vector<std::byte>& pixels, std::uint32_t x, std::uint32_t y, std::array<int, 4> expected) {
    for (std::size_t channel = 0; channel < 4; ++channel) {
        const int kValue = std::to_integer<int>(pixels[((std::size_t{y} * kSide + x) * 4) + channel]);
        if (kValue < expected[channel] - 3 || kValue > expected[channel] + 3) {
            std::printf("pixel (%u, %u) channel %zu: %d, not %d\n", x, y, channel, kValue, expected[channel]);
            return false;
        }
    }
    return true;
}

} // namespace

RAWFRAME_TEST(TheCanvasDrawsItsFrameInOrder) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_canvas_gpu::CanvasRenderer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value());
    if (!made.has_value()) {
        return;
    }
    render_canvas_gpu::CanvasRenderer& renderer = **made;
    // Red, green; blue, white: rows top first.
    auto quarters = image(2, {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255});
    const auto kWhiteTexel = image(1, {255, 255, 255, 255});
    const render_canvas_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        return id == kQuarters ? quarters : id == kWhite ? kWhiteTexel : nullptr;
    };
    CanvasFrame frame;
    // The top-left quarter of the view, then a half-clear blue square over
    // its middle, then a quad whose texture never comes.
    quad(frame, kQuarters, -1, 1, 0, 0, 0xFFFFFFFF);
    quad(frame, kWhite, -0.5F, 0.5F, 0.5F, -0.5F, 0x0000FF80);
    quad(frame, kMissing, 0.5F, 1, 1, 0.5F, 0xFFFFFFFF);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(framer.has_value());
    if (!framer.has_value()) {
        return;
    }
    const std::array<render::FrameRecorder*, 1> kRecorders = {&renderer};
    const auto kDraw = [&] {
        // The pipeline is made as the device answers: a few frames at most.
        const std::uint64_t kBefore = renderer.statistics().frames;
        for (int attempt = 0; attempt < 1000 && renderer.statistics().frames == kBefore; ++attempt) {
            renderer.prepare(&frame, kTextures);
            RAWFRAME_EXPECT((*framer)->finish(10'000'000'000ULL).has_value());
            const auto kMade = (*framer)->make(kRecorders, {.width = kSide, .height = kSide, .readBack = true});
            RAWFRAME_EXPECT(kMade.has_value());
            if (!kMade.has_value()) {
                break;
            }
        }
        RAWFRAME_EXPECT((*framer)->finish(10'000'000'000ULL).has_value());
        auto pixels = (*framer)->pixels();
        RAWFRAME_EXPECT(pixels.has_value() && pixels->size() == std::size_t{kSide} * kSide * 4);
        return pixels.value_or(std::vector<std::byte>(std::size_t{kSide} * kSide * 4));
    };
    const std::vector<std::byte> kPixels = kDraw();
    // Each texel whole, the right way up, where the half-clear square is
    // not.
    RAWFRAME_EXPECT(near(kPixels, 4, 4, {255, 0, 0, 255}) && near(kPixels, 28, 4, {0, 255, 0, 255}) &&
                    near(kPixels, 4, 28, {0, 0, 255, 255}) && near(kPixels, 12, 12, {255, 0, 0, 255}));
    // Half blue over white, and over the black behind, blended in linear
    // light: sRGB 0.498 is 187, 0.502 is 188.
    RAWFRAME_EXPECT(near(kPixels, 28, 28, {187, 187, 255, 255}) && near(kPixels, 40, 40, {0, 0, 188, 255}));
    // The missing texture drew nothing; the rest is the clear color.
    RAWFRAME_EXPECT(near(kPixels, 56, 4, {0, 0, 0, 255}) && near(kPixels, 60, 60, {0, 0, 0, 255}));
    // Two textures uploaded, and the white a sprite with no texture
    // samples.
    RAWFRAME_EXPECT(renderer.statistics().draws == 2 && renderer.statistics().drawsLeftOut == 1 &&
                    renderer.statistics().texturesUploaded == 3);

    // The same textures again are not uploaded again; a reload's new one
    // is, written into the texture held, which it shows.
    static_cast<void>(kDraw());
    RAWFRAME_EXPECT(renderer.statistics().texturesUploaded == 3 && renderer.statistics().texturesReplaced == 0);
    quarters = image(2, {0, 255, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255});
    const std::vector<std::byte> kReloaded = kDraw();
    RAWFRAME_EXPECT(renderer.statistics().texturesUploaded == 4 && renderer.statistics().texturesReplaced == 0 &&
                    renderer.statistics().texturesRewritten == 1);
    RAWFRAME_EXPECT(near(kReloaded, 4, 4, {0, 255, 0, 255}));
}

RAWFRAME_TEST(AFrameOutOfCommandSpaceIsRefusedWithMaulRhisOwnOutcome) {
    // Frames of one 4 KiB chunk of commands, and a canvas whose quads
    // switch texture each time, which takes more: the frame is refused with
    // the capacity error Maul RHI answered, never a state error the canvas
    // chose, and with the limit the device named.
    const auto kDevice = opened({.adapters = render::Adapters::Any, .frameCommandBytes = 4096});
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_canvas_gpu::CanvasRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    if (!made.has_value() || !framer.has_value()) {
        return;
    }
    auto quarters = image(2, {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255});
    const auto kWhiteTexel = image(1, {255, 255, 255, 255});
    const render_canvas_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        return id == kQuarters ? quarters : kWhiteTexel;
    };
    CanvasFrame frame;
    for (int at = 0; at < 400; ++at) {
        const float kLeft = -1 + (static_cast<float>(at % 20) * 0.1F);
        const float kTop = 1 - (static_cast<float>(at / 20) * 0.1F);
        quad(frame, at % 2 == 0 ? kQuarters : kWhite, kLeft, kTop, kLeft + 0.1F, kTop - 0.1F, 0xFFFFFFFF);
    }
    const std::array<render::FrameRecorder*, 1> kRecorders = {made->get()};
    std::optional<result::Error> refused;
    for (int attempt = 0; attempt < 1000 && !refused.has_value(); ++attempt) {
        (**made).prepare(&frame, kTextures);
        RAWFRAME_EXPECT((*framer)->finish(10'000'000'000ULL).has_value());
        if (auto kMade = (*framer)->make(kRecorders, {.width = kSide, .height = kSide}); !kMade.has_value()) {
            refused = std::move(kMade).error();
        }
    }
    RAWFRAME_EXPECT(refused.has_value());
    if (refused.has_value()) {
        std::string outcome;
        std::string limit;
        for (const auto& kField : refused->context()) {
            if (kField.key == "outcome") {
                outcome = kField.value;
            } else if (kField.key == "limit") {
                limit = kField.value;
            }
        }
        std::printf("refused: %s, outcome %s, limit %s\n",
                    std::string{refused->description()}.c_str(),
                    outcome.c_str(),
                    limit.c_str());
        RAWFRAME_EXPECT(outcome == "mrhi_errorCapacity" && limit == "frameCommandBytes");
    }
}

RAWFRAME_TEST(ACanvasTimesItsDrawWhereAsked) {
    // In a frame that times its passes, on a device that writes
    // timestamps, the canvas's draw is timed as "canvas".
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_canvas_gpu::CanvasRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    if (!made.has_value() || !framer.has_value()) {
        return;
    }
    const auto kWhiteTexel = image(1, {255, 255, 255, 255});
    const render_canvas_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        return id == kWhite ? kWhiteTexel : nullptr;
    };
    CanvasFrame frame;
    quad(frame, kWhite, -0.5F, 0.5F, 0.5F, -0.5F, 0xFFFFFFFF);
    const std::array<render::FrameRecorder*, 1> kRecorders = {made->get()};
    const std::uint64_t kBefore = (*made)->statistics().frames;
    for (int attempt = 0; attempt < 1000 && (*made)->statistics().frames == kBefore; ++attempt) {
        (*made)->prepare(&frame, kTextures);
        RAWFRAME_EXPECT((*framer)->finish(10'000'000'000ULL).has_value());
        RAWFRAME_EXPECT((*framer)->make(kRecorders, {.width = kSide, .height = kSide, .timed = true}).has_value());
    }
    RAWFRAME_EXPECT((*framer)->finish(10'000'000'000ULL).has_value() && (*framer)->done().value_or(false));
    if (!kDevice->adapter().has_value() || !kDevice->adapter()->timestamps) {
        return;
    }
    const std::span<const render::PassTime> kTimes = (*framer)->passTimes();
    RAWFRAME_EXPECT(std::ranges::contains(kTimes, std::string_view{"canvas"}, &render::PassTime::pass));
}

RAWFRAME_TEST(ACanvasWithNothingQueuedDrawsNothing) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_canvas_gpu::CanvasRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    if (!made.has_value() || !framer.has_value()) {
        return;
    }
    (*made)->prepare(nullptr, {});
    const std::array<render::FrameRecorder*, 1> kRecorders = {made->get()};
    RAWFRAME_EXPECT((*framer)->make(kRecorders, {.width = 8, .height = 8, .readBack = true}).value_or(false));
    RAWFRAME_EXPECT((*framer)->finish(10'000'000'000ULL).has_value());
    const auto kPixels = (*framer)->pixels();
    RAWFRAME_EXPECT(kPixels.has_value() && (*made)->statistics().frames == 0);
}

RAWFRAME_TEST(TheCanvasDrawsByItsMaterials) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_canvas_gpu::CanvasRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    if (!made.has_value() || !framer.has_value()) {
        return;
    }
    const auto kWhiteTexel = image(1, {255, 255, 255, 255});
    const render_canvas_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        return id == kWhite ? kWhiteTexel : nullptr;
    };
    // None; blue added; red multiplied; green; and a red glow over nothing.
    const std::array<material::CanvasMaterial, 5> kMaterials = {
        material::CanvasMaterial{.shading = material::Shading::Unlit},
        material::CanvasMaterial{.blend = material::CanvasBlend::Additive, .color = {0, 0, 1, 1}},
        material::CanvasMaterial{.blend = material::CanvasBlend::Multiply, .color = {1, 0, 0, 1}},
        material::CanvasMaterial{.color = {0, 1, 0, 1}},
        material::CanvasMaterial{.color = {0, 0, 0, 0}, .emission = {0.5F, 0, 0}}};
    CanvasFrame frame;
    frame.materials = kMaterials;
    // Grey over the view, then a quadrant of each.
    quad(frame, kWhite, -1, 1, 1, -1, 0x808080FF);
    quad(frame, kWhite, -1, 1, 0, 0, 0xFFFFFFFF, 1);
    quad(frame, kWhite, 0, 1, 1, 0, 0xFFFFFFFF, 2);
    quad(frame, 0, -1, 0, 0, -1, 0xFFFFFFFF, 3);
    quad(frame, kWhite, 0, 0, 1, -1, 0xFFFFFFFF, 4);
    const std::array<render::FrameRecorder*, 1> kRecorders = {&**made};
    for (int attempt = 0; attempt < 1000 && (*made)->statistics().frames == 0; ++attempt) {
        (*made)->prepare(&frame, kTextures);
        RAWFRAME_EXPECT((*framer)->finish(10'000'000'000ULL).has_value());
        RAWFRAME_EXPECT((*framer)->make(kRecorders, {.width = kSide, .height = kSide, .readBack = true}).has_value());
    }
    RAWFRAME_EXPECT((*framer)->finish(10'000'000'000ULL).has_value());
    const auto kPixels = (*framer)->pixels();
    RAWFRAME_EXPECT(kPixels.has_value() && (*made)->statistics().draws == 5);
    if (kPixels.has_value()) {
        // Grey is 0.216 in linear light: 0.716 with the glow is 218.
        RAWFRAME_EXPECT(near(*kPixels, 16, 16, {128, 128, 255, 255}) && near(*kPixels, 48, 16, {128, 0, 0, 255}) &&
                        near(*kPixels, 16, 48, {0, 255, 0, 255}) && near(*kPixels, 48, 48, {218, 128, 128, 255}));
    }
}

RAWFRAME_TEST(TheCanvasDrawsParticlesAndRibbons) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_canvas_gpu::CanvasRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    if (!made.has_value() || !framer.has_value()) {
        return;
    }
    // None; and blue, added.
    const std::array<material::CanvasMaterial, 2> kMaterials = {
        material::CanvasMaterial{.shading = material::Shading::Unlit},
        material::CanvasMaterial{.blend = material::CanvasBlend::Additive, .color = {0, 0, 1, 1}}};
    CanvasFrame frame;
    frame.materials = kMaterials;
    // Sixteen meters across: four pixels a meter.
    frame.extent = {8, 8};
    // White particles four meters wide, standing still at the top left
    // quarter's middle; and a blue ribbon two meters wide along the bottom.
    frame.particles.clock = 1;
    frame.particles.emitters.push_back(particles::EmitterDraw{.key = 1,
                                                              .anchor = {-4, 4, 0},
                                                              .lifetime = 10,
                                                              .sizeStart = 4,
                                                              .sizeEnd = 4,
                                                              .capacity = 4,
                                                              .spawned = 4,
                                                              .seed = 7,
                                                              .ring = 1});
    frame.particles.ribbonPoints = {particles::RibbonPoint{.place = {-4, -4, 0}, .width = 2},
                                    particles::RibbonPoint{.place = {4, -4, 0}, .width = 2, .along = 1}};
    frame.particles.ribbons = {particles::Ribbon{.material = 1, .first = 0, .count = 2}};
    const std::array<render::FrameRecorder*, 1> kRecorders = {&**made};
    // The particles' pipelines are asked for by the first frame with any.
    for (int attempt = 0; attempt < 1000 && (*made)->statistics().ribbonsDrawn == 0; ++attempt) {
        (*made)->prepare(&frame, {});
        RAWFRAME_EXPECT((*framer)->finish(10'000'000'000ULL).has_value());
        RAWFRAME_EXPECT((*framer)->make(kRecorders, {.width = kSide, .height = kSide, .readBack = true}).has_value());
    }
    RAWFRAME_EXPECT((*framer)->finish(10'000'000'000ULL).has_value());
    const auto kPixels = (*framer)->pixels();
    const render_canvas_gpu::RendererStatistics& kCounted = (*made)->statistics();
    RAWFRAME_EXPECT(kPixels.has_value() && kCounted.emittersDrawn >= 1 && kCounted.ribbonsDrawn >= 1 &&
                    kCounted.particlesSpawned >= 4 && kCounted.emittersLeftOut == 0);
    if (kPixels.has_value()) {
        // White at the particles' middle, soft toward their edge; blue
        // along the ribbon; the clear color elsewhere.
        RAWFRAME_EXPECT(near(*kPixels, 16, 16, {255, 255, 255, 255}) && near(*kPixels, 32, 48, {0, 0, 255, 255}));
        RAWFRAME_EXPECT(near(*kPixels, 48, 16, {0, 0, 0, 255}) && near(*kPixels, 32, 32, {0, 0, 0, 255}));
    }
}

RAWFRAME_TEST(AParticleShowsItsFlipbooksCell) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_canvas_gpu::CanvasRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    if (!made.has_value() || !framer.has_value()) {
        return;
    }
    // Two cells, red then green, sampled exactly; the material its texture
    // alone, shaped by its alpha.
    constexpr std::uint64_t kCells = 0xc5;
    const auto kSheet = image(2, {255, 0, 0, 255, 0, 255, 0, 255, 255, 0, 0, 255, 0, 255, 0, 255});
    const render_canvas_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        return id == kCells ? kSheet : nullptr;
    };
    const std::array<material::CanvasMaterial, 2> kMaterials = {
        material::CanvasMaterial{.shading = material::Shading::Unlit},
        material::CanvasMaterial{
            .shading = material::Shading::Unlit,
            .color = {0, 0, 0, 0},
            .colorTexture = {1, 1, 1, 1},
            .sampled = {.id = kCells, .filter = material::Filter::Nearest, .address = material::Address::Clamp}}};
    CanvasFrame frame;
    frame.materials = kMaterials;
    frame.extent = {8, 8};
    frame.particles.clock = 1;
    // Newly born: its first cell, the red, where the whole sheet would show
    // green at its middle.
    frame.particles.emitters.push_back(particles::EmitterDraw{.key = 1,
                                                              .material = 1,
                                                              .lifetime = 10,
                                                              .sizeStart = 4,
                                                              .sizeEnd = 4,
                                                              .capacity = 1,
                                                              .spawned = 1,
                                                              .seed = 7,
                                                              .ring = 1,
                                                              .columns = 2,
                                                              .rows = 1});
    const std::array<render::FrameRecorder*, 1> kRecorders = {&**made};
    for (int attempt = 0; attempt < 1000 && (*made)->statistics().emittersDrawn == 0; ++attempt) {
        (*made)->prepare(&frame, kTextures);
        RAWFRAME_EXPECT((*framer)->finish(10'000'000'000ULL).has_value());
        RAWFRAME_EXPECT((*framer)->make(kRecorders, {.width = kSide, .height = kSide, .readBack = true}).has_value());
    }
    RAWFRAME_EXPECT((*framer)->finish(10'000'000'000ULL).has_value());
    const auto kPixels = (*framer)->pixels();
    RAWFRAME_EXPECT(kPixels.has_value() && (*made)->statistics().emittersDrawn >= 1);
    if (kPixels.has_value()) {
        RAWFRAME_EXPECT(near(*kPixels, 32, 32, {255, 0, 0, 255}) && near(*kPixels, 26, 32, {255, 0, 0, 255}) &&
                        near(*kPixels, 38, 32, {255, 0, 0, 255}));
    }
}

RAWFRAME_TEST(AStreakedParticleTrailsWhereItWas) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_canvas_gpu::CanvasRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    if (!made.has_value() || !framer.has_value()) {
        return;
    }
    CanvasFrame frame;
    frame.extent = {8, 8};
    frame.particles.clock = 1;
    // One white particle a meter across, leaving six meters left of the
    // middle at four meters a second, straight right, streaked over its
    // last half second.
    frame.particles.emitters.push_back(particles::EmitterDraw{.key = 1,
                                                              .anchor = {-6, 0, 0},
                                                              .direction = {1, 0, 0},
                                                              .lifetime = 10,
                                                              .speed = 4,
                                                              .sizeStart = 1,
                                                              .sizeEnd = 1,
                                                              .capacity = 1,
                                                              .spawned = 1,
                                                              .seed = 7,
                                                              .ring = 1,
                                                              .streak = 0.5F});
    const std::array<render::FrameRecorder*, 1> kRecorders = {&**made};
    const auto kDraw = [&] {
        RAWFRAME_EXPECT((*framer)->finish(10'000'000'000ULL).has_value());
        RAWFRAME_EXPECT((*framer)->make(kRecorders, {.width = kSide, .height = kSide, .readBack = true}).has_value());
    };
    for (int attempt = 0; attempt < 1000 && (*made)->statistics().emittersDrawn == 0; ++attempt) {
        (*made)->prepare(&frame, {});
        kDraw();
    }
    // A second later, born no more: its head two meters left of the
    // middle, its streak back to four.
    frame.particles.clock = 2;
    frame.particles.emitters[0].spawned = 0;
    (*made)->prepare(&frame, {});
    kDraw();
    RAWFRAME_EXPECT((*framer)->finish(10'000'000'000ULL).has_value());
    const auto kPixels = (*framer)->pixels();
    RAWFRAME_EXPECT(kPixels.has_value());
    if (kPixels.has_value()) {
        const auto kRed = [&](std::uint32_t x, std::uint32_t y) {
            return std::to_integer<int>((*kPixels)[((std::size_t{y} * kSide + x) * 4)]);
        };
        // Lit along the streak, where a quad would not be; dark behind its
        // tail and ahead of its head.
        RAWFRAME_EXPECT(kRed(19, 31) > 100 && kRed(23, 31) > 100);
        RAWFRAME_EXPECT(kRed(12, 31) == 0 && kRed(30, 31) == 0);
    }
}

RAWFRAME_TEST(SplitScreenCanvasesDrawInTheirRegions) {
    // Two local players' canvases, each its whole view filled, each
    // landing in its half of the picture and nowhere else.
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto left = render_canvas_gpu::CanvasRenderer::create(*kDevice);
    auto right = render_canvas_gpu::CanvasRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(left.has_value() && right.has_value() && framer.has_value());
    if (!left.has_value() || !right.has_value() || !framer.has_value()) {
        return;
    }
    const auto kWhiteTexel = image(1, {255, 255, 255, 255});
    const render_canvas_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        return id == kWhite ? kWhiteTexel : nullptr;
    };
    CanvasFrame red;
    quad(red, kWhite, -1, 1, 1, -1, 0xFF0000FF);
    CanvasFrame green;
    quad(green, kWhite, -1, 1, 1, -1, 0x00FF00FF);
    const std::array<render::FrameRecorder*, 2> kRecorders = {left->get(), right->get()};
    for (int attempt = 0; attempt < 1000 && ((**left).statistics().frames == 0 || (**right).statistics().frames == 0);
         ++attempt) {
        (**left).prepare(&red, kTextures, std::array<std::uint32_t, 4>{0, 0, kSide / 2, kSide});
        (**right).prepare(&green, kTextures, std::array<std::uint32_t, 4>{kSide / 2, 0, kSide / 2, kSide});
        RAWFRAME_EXPECT((*framer)->finish(10'000'000'000ULL).has_value());
        RAWFRAME_EXPECT((*framer)->make(kRecorders, {.width = kSide, .height = kSide, .readBack = true}).has_value());
    }
    RAWFRAME_EXPECT((*framer)->finish(10'000'000'000ULL).has_value());
    const auto kPixels = (*framer)->pixels();
    RAWFRAME_EXPECT(kPixels.has_value());
    if (kPixels.has_value()) {
        RAWFRAME_EXPECT(near(*kPixels, 4, 4, {255, 0, 0, 255}) && near(*kPixels, kSide / 2 - 2, 60, {255, 0, 0, 255}) &&
                        near(*kPixels, kSide / 2 + 2, 4, {0, 255, 0, 255}) && near(*kPixels, 60, 60, {0, 255, 0, 255}));
    }
}

// A phone's block forms where the device samples them: a texture of one
// constant-color block, an ASTC void-extent block and an ETC2 block of one
// color, is uploaded, sampled and read back as that color. Where the
// device does not sample the form, as on lavapipe and a desktop GPU, the
// draw is left out, never drawn as garbage. Metal on Apple GPUs grants
// both, where this test draws them.
RAWFRAME_TEST(APhoneBlockOfOneColorIsSampledWhereTheDeviceTakesIt) {
    const auto kDevice = opened();
    if (kDevice == nullptr || !kDevice->adapter().has_value()) {
        return;
    }
    // Red, opaque. ASTC's void-extent block: its marker, every extent bit
    // set (the whole block one color), then four 16-bit channels.
    const std::array<std::uint8_t, 16> kAstc = {
        0xFC, 0xFD, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF};
    // ETC2 RGBA8: EAC alpha at 255 with no spread, then a differential
    // block of red 31 in five bits on both halves, table 0, every texel
    // index 0, which adds 2 to each channel.
    const std::array<std::uint8_t, 16> kEtc2 = {
        0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xF8, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00};
    struct Case {
        texture::Format format;
        std::span<const std::uint8_t> block;
        std::array<int, 4> red;
    };
    for (const Case& kCase : {Case{texture::Format::Astc4x4Srgb, kAstc, {255, 0, 0, 255}},
                              Case{texture::Format::Etc2Rgba8Srgb, kEtc2, {255, 2, 2, 255}}}) {
        auto made = render_canvas_gpu::CanvasRenderer::create(*kDevice);
        RAWFRAME_EXPECT(made.has_value());
        if (!made.has_value()) {
            return;
        }
        render_canvas_gpu::CanvasRenderer& renderer = **made;
        auto block = std::make_shared<texture::Texture>();
        block->format = kCase.format;
        block->levels.push_back(texture::Level{.width = 4, .height = 4, .bytes = {}});
        for (const std::uint8_t kByte : kCase.block) {
            block->levels[0].bytes.push_back(static_cast<std::byte>(kByte));
        }
        const std::shared_ptr<const texture::Texture> kBlock = block;
        const render_canvas_gpu::TextureSource kTextures = [&](std::uint64_t id) {
            return id == kQuarters ? kBlock : nullptr;
        };
        CanvasFrame frame;
        quad(frame, kQuarters, -1, 1, 1, -1, 0xFFFFFFFF);
        auto framer = render::Framer::create(*kDevice);
        RAWFRAME_EXPECT(framer.has_value());
        if (!framer.has_value()) {
            return;
        }
        const std::array<render::FrameRecorder*, 1> kRecorders = {&renderer};
        const std::uint64_t kBefore = renderer.statistics().frames;
        for (int attempt = 0; attempt < 1000 && renderer.statistics().frames == kBefore; ++attempt) {
            renderer.prepare(&frame, kTextures);
            RAWFRAME_EXPECT((*framer)->finish(10'000'000'000ULL).has_value());
            const auto kMade = (*framer)->make(kRecorders, {.width = kSide, .height = kSide, .readBack = true});
            RAWFRAME_EXPECT(kMade.has_value());
            if (!kMade.has_value()) {
                break;
            }
        }
        RAWFRAME_EXPECT((*framer)->finish(10'000'000'000ULL).has_value());
        const auto kPixels = (*framer)->pixels();
        RAWFRAME_EXPECT(kPixels.has_value());
        if (!kPixels.has_value()) {
            continue;
        }
        if (render::samples(*kDevice->adapter(), kCase.format)) {
            RAWFRAME_EXPECT(near(*kPixels, 32, 32, kCase.red) && near(*kPixels, 2, 61, kCase.red));
            std::printf("%s sampled\n", std::string{texture::nameOf(kCase.format)}.c_str());
        } else {
            RAWFRAME_EXPECT(renderer.statistics().drawsLeftOut == 1 && near(*kPixels, 32, 32, {0, 0, 0, 255}));
            std::printf("%s not sampled here: left out\n", std::string{texture::nameOf(kCase.format)}.c_str());
        }
    }
}
