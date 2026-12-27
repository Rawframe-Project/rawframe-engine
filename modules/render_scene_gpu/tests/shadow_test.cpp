// The shadow filters on lavapipe: on a coarse map, the soft class
// draws a shadow's edge through more shades than the hardware's blend of
// four, the shadow as dark within and the floor as lit without; and the
// top class draws it as sharp as the soft class near its caster
// and wider away from it. The lamps' shadows through their atlas, hard, and
// soft for a lamp with a size. And the far land's shadow, past the cascades.

#include "fixture.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <numbers>
#include <optional>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::scene_fixture;
using render_scene::SceneDraw;
using render_scene::SceneFrame;

namespace {

/// The sun's shadows' test (renderer_test.cpp), its box twice as large, on a
/// map of 128 texels a cascade, filtered `filter`.
SceneFrame yard(render_scene::ShadowFilter filter) {
    const auto kSchema = *schema::RegistryBuilder{}.freeze();
    auto scene = *render_scene::Scene::create(*kSchema, {.shadows = {.side = 128, .filter = filter}});
    SceneFrame made = scene->queue({.fovY = 1.5707964F, .near = 0.1F, .exposure = 15, .aspect = 1});
    made.temporal.enabled = false;
    SceneDraw floor = box(8, 1, {1, 1, 1, 1});
    floor.model[0] = 10;
    floor.model[5] = 0.1F;
    floor.model[10] = 10;
    floor.model[13] = -2;
    made.draws = {floor, box(8, 1, {1, 1, 1, 1})};
    made.shadows.casters = made.draws;
    for (std::size_t at = 0; at < made.shadows.count; ++at) {
        made.shadows.cascades[at].firstCaster = 0;
        made.shadows.cascades[at].casterCount = 2;
    }
    return made;
}

/// A wall facing the eye six meters ahead, and a rod 30 cm square and a
/// meter and a half long standing out of it toward the eye, its shadow on
/// the wall falling below it, filtered `filter`, under a sun spanning
/// about seventeen degrees, lit by little else.
SceneFrame wall(render_scene::ShadowFilter filter) {
    const auto kSchema = *schema::RegistryBuilder{}.freeze();
    auto scene = *render_scene::Scene::create(*kSchema, {.shadows = {.side = 1024, .filter = filter}});
    SceneFrame made = scene->queue({.fovY = 1.5707964F, .near = 0.1F, .exposure = 15, .aspect = 1});
    made.temporal.enabled = false;
    made.lights.sunWidth = 0.1F;
    made.lights.sky = {500, 500, 500};
    made.lights.ground = {0, 0, 0};
    SceneDraw back = box(6.5F, 8, {1, 1, 1, 1});
    back.model[10] = 0.5F;
    SceneDraw rod = box(5.25F, 0.15F, {1, 1, 1, 1});
    rod.model[10] = 0.75F;
    made.draws = {back, rod};
    made.shadows.casters = made.draws;
    for (std::size_t at = 0; at < made.shadows.count; ++at) {
        made.shadows.cascades[at].firstCaster = 0;
        made.shadows.cascades[at].casterCount = 2;
    }
    return made;
}

/// How much of `lamp`, a ball, `lamplit`'s box leaves to see from `place`.
float seenOf(const render_scene::SceneLight& lamp, const std::array<float, 3>& place) {
    const std::array<float, 3> kWay = {
        lamp.position[0] - place[0], lamp.position[1] - place[1], lamp.position[2] - place[2]};
    const float kAway = std::hypot(kWay[0], kWay[1], kWay[2]);
    // Across the way, level, and over both.
    const float kLevel = std::hypot(kWay[0], kWay[2]);
    const std::array<float, 3> kAcross = {kWay[2] / kLevel, 0, -kWay[0] / kLevel};
    const std::array<float, 3> kOver = {
        -kWay[1] * kWay[0] / (kLevel * kAway), kLevel / kAway, -kWay[1] * kWay[2] / (kLevel * kAway)};
    constexpr int kSteps = 64;
    int all = 0;
    int seen = 0;
    for (int at = 0; at < kSteps * kSteps; ++at) {
        const float kX = ((static_cast<float>(at % kSteps) + 0.5F) * 2 / kSteps) - 1;
        const float kY = ((static_cast<float>(at / kSteps) + 0.5F) * 2 / kSteps) - 1;
        if ((kX * kX) + (kY * kY) > 1) {
            continue;
        }
        float enters = 0;
        float leaves = 1;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const float kGoes = kWay[axis] + (lamp.radius * ((kX * kAcross[axis]) + (kY * kOver[axis])));
            const float kMiddle = std::array<float, 3>{0, -1.4F, -8}[axis];
            const float kOne = (kMiddle - 0.5F - place[axis]) / kGoes;
            const float kTwo = (kMiddle + 0.5F - place[axis]) / kGoes;
            enters = std::max(enters, std::min(kOne, kTwo));
            leaves = std::min(leaves, std::max(kOne, kTwo));
        }
        ++all;
        seen += enters < leaves ? 0 : 1;
    }
    return static_cast<float>(seen) / static_cast<float>(all);
}

} // namespace

RAWFRAME_TEST(TheSoftFilterDrawsAShadowsEdgeThroughMoreShades) {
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
    // Along the row through the box's shadow on the floor: how many
    // pixels lie between the shadow's darkest and the floor's lit, well
    // clear of both.
    std::array<std::size_t, 2> between{};
    std::array<std::array<int, 2>, 2> ends{};
    for (const render_scene::ShadowFilter kFilter :
         {render_scene::ShadowFilter::Hardware, render_scene::ShadowFilter::Soft}) {
        const auto kPixels = drawn(**framer, **made, yard(kFilter), kMeshes);
        RAWFRAME_EXPECT(kPixels.has_value());
        if (!kPixels.has_value()) {
            return;
        }
        std::vector<int> row;
        for (std::uint32_t x = 16; x < 48; ++x) {
            row.push_back(at(*kPixels, x, 39)[0]);
        }
        const auto [kDarkest, kLitmost] = std::ranges::minmax(row);
        const auto kClass = static_cast<std::size_t>(kFilter);
        ends[kClass] = {kDarkest, kLitmost};
        between[kClass] = static_cast<std::size_t>(std::ranges::count_if(row, [&](int red) {
            return red > kDarkest + 8 && red < kLitmost - 8;
        }));
        std::printf("%s: shadow %d, lit %d, %zu between\n",
                    kFilter == render_scene::ShadowFilter::Soft ? "soft" : "hardware",
                    kDarkest,
                    kLitmost,
                    between[kClass]);
    }
    RAWFRAME_EXPECT(between[1] > between[0]);
    RAWFRAME_EXPECT(ends[0][1] > ends[0][0] + 30 && ends[1][1] > ends[1][0] + 30);
    RAWFRAME_EXPECT(std::abs(ends[0][1] - ends[1][1]) < 6);
}

RAWFRAME_TEST(TheTopFilterHardensShadowsAtContact) {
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
    // Across the rod's shadow, near where it meets the wall and a few
    // meters down: how dark it is and how many pixels it shades, by filter.
    std::array<std::array<std::size_t, 2>, 2> shaded{};
    std::array<std::array<int, 2>, 2> darkest{};
    for (const render_scene::ShadowFilter kFilter :
         {render_scene::ShadowFilter::Soft, render_scene::ShadowFilter::ContactHardening}) {
        const auto kPixels = drawn(**framer, **made, wall(kFilter), kMeshes);
        RAWFRAME_EXPECT(kPixels.has_value());
        if (!kPixels.has_value()) {
            return;
        }
        const std::size_t kClass = kFilter == render_scene::ShadowFilter::Soft ? 0 : 1;
        for (const std::uint32_t kRow : {34U, 48U}) {
            std::vector<int> row;
            for (std::uint32_t x = 8; x < 40; ++x) {
                row.push_back(at(*kPixels, x, kRow)[0]);
            }
            const auto [kDarkest, kLitmost] = std::ranges::minmax(row);
            const std::size_t kFar = kRow == 48 ? 1 : 0;
            darkest[kClass][kFar] = kDarkest;
            shaded[kClass][kFar] = static_cast<std::size_t>(std::ranges::count_if(row, [&](int red) {
                return red < kLitmost - 8;
            }));
            std::printf("%s %s: shadow %d, lit %d, %zu shaded\n",
                        kClass == 0 ? "soft" : "hardening",
                        kFar == 0 ? "near" : "far",
                        kDarkest,
                        kLitmost,
                        shaded[kClass][kFar]);
        }
    }
    // Near the wall, as dark and narrow as the soft class draws it; away,
    // wider and lighter, the penumbra wider than the rod.
    RAWFRAME_EXPECT(std::abs(darkest[1][0] - darkest[0][0]) < 10 && shaded[1][0] <= shaded[0][0] + 1);
    RAWFRAME_EXPECT(shaded[1][1] > shaded[0][1] + 1 && darkest[1][1] > darkest[0][1] + 30);
}

RAWFRAME_TEST(PunctualLightsCastShadowsThroughTheirAtlas) {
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
    for (const bool kSpot : {true, false}) {
        // The floor a meter left of the box, in its shadow, and two and a
        // half right, lit; then the same light without shadows.
        SceneFrame frame = lamplit(kSpot);
        RAWFRAME_EXPECT(frame.lights3d.size() == 1 && frame.lightShadows.slots.size() == (kSpot ? 1U : 6U));
        const auto kShadowed = drawn(**framer, **made, frame, kMeshes);
        frame.lights3d[0].shadowSlots = 0;
        const auto kUnshadowed = drawn(**framer, **made, frame, kMeshes);
        RAWFRAME_EXPECT(kShadowed.has_value() && kUnshadowed.has_value());
        if (!kShadowed.has_value() || !kUnshadowed.has_value()) {
            return;
        }
        const int kInShadow = at(*kShadowed, 27, 39)[0];
        const int kWithout = at(*kUnshadowed, 27, 39)[0];
        const int kLit = at(*kShadowed, 42, 39)[0];
        std::printf("%s: in its shadow %d, without shadows %d; lit %d and %d\n",
                    kSpot ? "spot" : "lamp",
                    kInShadow,
                    kWithout,
                    kLit,
                    at(*kUnshadowed, 42, 39)[0]);
        RAWFRAME_EXPECT(kWithout > 60 && kInShadow < kWithout / 3 && kLit > 60 &&
                        std::abs(kLit - at(*kUnshadowed, 42, 39)[0]) < 4);

        // The same lamp as a ball: each place on the floor gets as much of its
        // light as the box leaves of it to see from there.
        frame = lamplit(kSpot);
        frame.temporal.enabled = true;
        frame.lights3d[0].radius = 0.4F;
        for (SceneDraw& each : frame.draws) {
            each.previous = each.model;
        }
        // The shade is smoothed over some pixels: fine ones, against its edge.
        constexpr std::uint32_t kLines = 512;
        const std::uint64_t kUntil = (*made)->statistics().framesSoftlyLit + 60;
        std::optional<std::vector<std::byte>> soft;
        for (int each = 0; each < 1000 && (*made)->statistics().framesSoftlyLit < kUntil; ++each) {
            soft = drawn(**framer, **made, frame, kMeshes, {}, kLines);
        }
        // The box on its way there: its shade goes with it, neither behind nor torn.
        SceneFrame going = frame;
        going.temporal.history = true;
        std::optional<std::vector<std::byte>> passing;
        for (int left = 20; left >= 0; --left) {
            SceneDraw& box = going.draws.back();
            box.previous = box.model;
            box.model = frame.draws.back().model;
            box.model[12] -= 0.1F * static_cast<float>(left);
            passing = drawn(**framer, **made, going, kMeshes, {}, kLines);
        }
        // The box gone, and the shadows with it.
        SceneFrame gone = frame;
        gone.draws.pop_back();
        for (render_scene::ShadowSlot& slot : gone.lightShadows.slots) {
            slot.casterCount = 1;
        }
        const auto kGone = drawn(**framer, **made, gone, kMeshes, {}, kLines);
        frame.lights3d[0].shadowSlots = 0;
        const auto kOpen = drawn(**framer, **made, frame, kMeshes, {}, kLines);
        RAWFRAME_EXPECT(soft.has_value() && passing.has_value() && kGone.has_value() && kOpen.has_value());
        if (!soft.has_value() || !passing.has_value() || !kGone.has_value() || !kOpen.has_value()) {
            return;
        }
        const auto kLightAt = [](const std::vector<std::byte>& pixels, std::uint32_t x, std::uint32_t y) {
            const float kCode = static_cast<float>(std::to_integer<int>(pixels[((y * kLines) + x) * 4])) / 255;
            return std::pow((kCode + 0.055F) / 1.055F, 2.4F);
        };
        float off = 0;
        float farthest = 0;
        float behind = 0;
        float brightest = 0;
        int places = 0;
        int half = 0;
        // Along the floor through the box's middle, but for the box itself.
        constexpr std::uint32_t kRow = 316;
        for (std::uint32_t x = 120; x < 400; x += 4) {
            const float kDown = 1.9F / (((kRow + 0.5F) / (kLines / 2)) - 1);
            const std::array<float, 3> kPlace = {
                (((static_cast<float>(x) + 0.5F) / (kLines / 2)) - 1) * kDown, -1.9F, -kDown};
            if (std::abs(kPlace[0]) < 0.6F) {
                continue;
            }
            const float kWanted = seenOf(frame.lights3d[0], kPlace);
            const float kGot = kLightAt(*soft, x, kRow) / kLightAt(*kOpen, x, kRow);
            off += std::abs(kGot - kWanted);
            farthest = std::max(farthest, std::abs(kGot - kWanted));
            const float kPassing = kLightAt(*passing, x, kRow) / kLightAt(*kOpen, x, kRow);
            behind = std::max(behind, std::abs(kPassing - kGot));
            brightest = std::max(brightest, kPassing);
            half += kWanted > 0.2F && kWanted < 0.8F ? 1 : 0;
            ++places;
        }
        off /= static_cast<float>(places);
        std::printf("%s with a size: %.3f off the light it should have, %.3f at the most; half lit %d places\n",
                    kSpot ? "spot" : "lamp",
                    static_cast<double>(off),
                    static_cast<double>(farthest),
                    half);
        std::printf("%s: %.3f at the most between the shade that goes and the one that stands, %.3f of the light\n",
                    kSpot ? "spot" : "lamp",
                    static_cast<double>(behind),
                    static_cast<double>(brightest));
        RAWFRAME_EXPECT(half > 2 && off < 0.02F && farthest < 0.15F && behind < 0.1F);
        // Where it left there is no more light than without it.
        RAWFRAME_EXPECT(brightest < 1.02F);
        // Where it was dark, all is light in the first picture without the box.
        const float kAfter = kLightAt(*kGone, 224, kRow) / kLightAt(*kOpen, 224, kRow);
        std::printf("%s: %.2f of the light in the first picture without the box\n",
                    kSpot ? "spot" : "lamp",
                    static_cast<double>(kAfter));
        RAWFRAME_EXPECT(kLightAt(*soft, 224, kRow) < 0.05F * kLightAt(*kOpen, 224, kRow) && kAfter > 0.9F);
    }
}

RAWFRAME_TEST(AMaskedCasterCastsOnlyWhatIsLeftOfIt) {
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
    // The spot's room with its box masked by a texture opaque or clear:
    // opaque, the floor left of the box is in its shadow; clear, the box is
    // cut away from the light, and the floor is lit.
    const auto kFloor = [&](std::byte alpha) {
        texture::Texture one{.format = texture::Format::Rgba8Srgb};
        one.levels.push_back(
            {.width = 1, .height = 1, .bytes = {std::byte{255}, std::byte{255}, std::byte{255}, alpha}});
        const auto kOne = std::make_shared<const texture::Texture>(std::move(one));
        const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) {
            return id == 0x77 ? kOne : nullptr;
        };
        SceneFrame frame = lamplit(true);
        frame.draws[1].material = 1;
        frame.lightShadows.casters[1].material = 1;
        render_scene::MaterialBlob masked = render_scene::noMaterial();
        masked[14] = 0.5F;
        masked[15] = 4;
        frame.materials = {render_scene::noMaterial(), masked};
        frame.textures = {{}, {.base = {.id = 0x77}}};
        const auto kPixels = drawn(**framer, **made, frame, kMeshes, kTextures);
        RAWFRAME_EXPECT(kPixels.has_value());
        return kPixels.has_value() ? at(*kPixels, 27, 39)[0] : -1;
    };
    const int kShadowed = kFloor(std::byte{255});
    const int kLit = kFloor(std::byte{0});
    std::printf("left of the box: opaque %d, clear %d\n", kShadowed, kLit);
    RAWFRAME_EXPECT(kLit > 60 && kShadowed < kLit / 3);
}

RAWFRAME_TEST(AFarRidgeShadesTheLandPastTheCascades) {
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
    // Two terrains side by side, 320 meters wide each, a sample every ten:
    // flat but for a ridge 40 meters high across the first.
    constexpr std::uint64_t kRidge = 0xf00d1;
    constexpr std::uint64_t kFlat = 0xf00d2;
    constexpr std::uint64_t kPit = 0xf00d3;
    constexpr std::uint64_t kComing = 0xf00d4;
    constexpr std::uint32_t kColumns = 33;
    constexpr std::uint32_t kRows = 65;
    const auto kHeights = [](std::uint32_t ridge) {
        texture::Texture heights{.format = texture::Format::R32Float};
        texture::Level level{.width = kColumns, .height = kRows};
        for (std::uint32_t at = 0; at < kColumns * kRows; ++at) {
            const float kHeight = at % kColumns == ridge ? 40.0F : 0.0F;
            for (const std::byte kByte : std::bit_cast<std::array<std::byte, 4>>(kHeight)) {
                level.bytes.push_back(kByte);
            }
        }
        heights.levels.push_back(std::move(level));
        return std::make_shared<const texture::Texture>(std::move(heights));
    };
    const auto kRidged = kHeights(12);
    const auto kLevel = kHeights(kColumns);
    // A pit from 200 meters to 120 left of the middle.
    const auto kHoles = [] {
        texture::Texture holes{.format = texture::Format::R8};
        texture::Level level{.width = kColumns, .height = kRows};
        for (std::uint32_t at = 0; at < kColumns * kRows; ++at) {
            const std::uint32_t kColumn = at % kColumns;
            const std::uint32_t kRow = at / kColumns;
            level.bytes.push_back(std::byte{
                static_cast<std::uint8_t>(kColumn >= 12 && kColumn < 20 && kRow >= 10 && kRow < 54 ? 255 : 0)});
        }
        holes.levels.push_back(std::move(level));
        return std::make_shared<const texture::Texture>(std::move(holes));
    }();
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) -> std::shared_ptr<const texture::Texture> {
        return id == kRidge ? kRidged : id == kFlat ? kLevel : id == kPit ? kHoles : nullptr;
    };
    // From 300 meters up straight down, far from the World's origin: a
    // floor, and a tower 30 meters high 100 meters behind the ridge.
    const auto kSchema = *schema::RegistryBuilder{}.freeze();
    auto scene = *render_scene::Scene::create(*kSchema, {});
    SceneFrame frame = scene->queue({.eye = {50000, 300, -70000},
                                     .pitch = -1.5707964F,
                                     .fovY = 1.5707964F,
                                     .near = 0.1F,
                                     .exposure = 14,
                                     .aspect = 1});
    frame.temporal.enabled = false;
    frame.tonemapper = render_scene::Tonemapper::Linear;
    frame.dither = false;
    frame.lights.sky = {0, 0, 0};
    frame.lights.ground = {0, 0, 0};
    const auto kPlaced = [](float x, float top, float half) {
        SceneDraw draw = box(0, half, {1, 1, 1, 1});
        draw.model[5] = 1;
        draw.model[12] = x;
        draw.model[13] = top - 1 - 300;
        draw.previous = draw.model;
        return draw;
    };
    frame.draws = {kPlaced(0, 0, 320), kPlaced(-100, 30, 20)};
    for (const auto& [kX, kId] : {std::pair{-320.0, kRidge}, std::pair{0.0, kFlat}}) {
        frame.grounds.push_back({.position = {50000 + kX, 0, -70000 - 320.0},
                                 .columns = kColumns,
                                 .rows = kRows,
                                 .cell = 10,
                                 .height = kId});
    }
    // The sun over the ridge, climbing one in five: its shadow is 200
    // meters long, from -200 to nought.
    const auto kLook = [&](float climbs, std::uint32_t line = 20) {
        const float kLong = std::hypot(1.0F, climbs);
        frame.lights.toSun = {-1 / kLong, climbs / kLong, 0};
        frame.lights.sun = {60000, 60000, 60000};
        const auto kPixels = drawnWith(
            **framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::framesLandShadowed, kTextures);
        RAWFRAME_EXPECT(kPixels.has_value());
        std::vector<float> row(kSide);
        for (std::uint32_t x = 0; x < kSide && kPixels.has_value(); ++x) {
            row[x] = lightAt(*kPixels, x, line)[1];
        }
        std::printf("a sun one in %.1f:", 1 / climbs);
        for (std::uint32_t x = 0; x < kSide; x += 4) {
            std::printf(" %.2f", row[x]);
        }
        std::printf(" and the tower's top %.2f\n", kPixels.has_value() ? lightAt(*kPixels, 21, 32)[1] : 0);
        return std::pair{row, kPixels.has_value() ? lightAt(*kPixels, 21, 32)[1] : 0};
    };
    // A pixel is 300 / 32 meters of the floor.
    const auto kAt = [](float x) {
        return static_cast<std::size_t>((x / 300 * 32) + 32);
    };
    const auto [kLow, kTower] = kLook(0.2F);
    const float kOpen = kLow[kAt(150)];
    RAWFRAME_EXPECT(kOpen > 0.05F && std::abs(kLow[kAt(-250)] - kOpen) < 0.02F &&
                    std::abs(kLow[kAt(30)] - kOpen) < 0.02F);
    RAWFRAME_EXPECT(kLow[kAt(-180)] == 0 && kLow[kAt(-100)] == 0 && kLow[kAt(-25)] < kOpen * 0.1F);
    // The tower stands in the shadow and its top is out of it.
    RAWFRAME_EXPECT(kTower > kOpen * 0.9F);
    // What drifts over the land is dark in the shadow, which reaches 36 meters up
    // there, and bright over it and in the open.
    const auto kDrifting = [&](float x, float up) {
        SceneFrame blown = frame;
        blown.particles.records = {particles::ParticleRecord{.place = {x, up - 300, -112}, .size = 24}};
        blown.particles.emitters = {particles::EmitterDraw{.first = 0, .count = 1, .lifetime = 2, .lit = true}};
        const auto kPixels = drawnWith(
            **framer, **made, blown, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn, kTextures);
        const auto kPlaceOf = [up](float along) {
            return static_cast<std::uint32_t>((along / (300 - up) * 32) + 32);
        };
        return kPixels.has_value() ? lightAt(*kPixels, kPlaceOf(x), kPlaceOf(-112))[1] : -1;
    };
    const std::array<float, 2> kDriftLow = {kDrifting(-180, 16), kDrifting(150, 16)};
    const std::array<float, 2> kDriftHigh = {kDrifting(-180, 80), kDrifting(150, 80)};
    std::printf("a lit particle over the hill's shadow and in the open: low %.3f and %.3f, high %.3f and %.3f\n",
                static_cast<double>(kDriftLow[0]),
                static_cast<double>(kDriftLow[1]),
                static_cast<double>(kDriftHigh[0]),
                static_cast<double>(kDriftHigh[1]));
    RAWFRAME_EXPECT(kDriftLow[1] > 0.02F && kDriftLow[0] < 0.1F * kDriftLow[1]);
    RAWFRAME_EXPECT(std::min(kDriftHigh[0], kDriftHigh[1]) > 0.5F * kDriftLow[1]);
    // What dips into sunlit ground is as bright as with no hill in sight, down to its
    // lowest: seen from beside, a particle 24 meters across, a meter over the ground.
    SceneFrame dipping = scene->queue({.eye = {50150, 1, -70000}, .fovY = 1.5707964F, .near = 0.1F, .aspect = 1});
    dipping.exposure = frame.exposure;
    dipping.temporal.enabled = false;
    dipping.tonemapper = frame.tonemapper;
    dipping.dither = false;
    dipping.lights = frame.lights;
    dipping.particles.records = {particles::ParticleRecord{.place = {0, 0, -40}, .size = 24}};
    dipping.particles.emitters = {particles::EmitterDraw{.first = 0, .count = 1, .lifetime = 2, .lit = true}};
    std::array<std::array<float, 2>, 2> dips{};
    for (const bool kHills : {false, true}) {
        dipping.grounds = kHills ? frame.grounds : std::vector<render_scene::SceneGround>{};
        const auto kPixels = drawnWith(
            **framer, **made, dipping, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn, kTextures);
        RAWFRAME_EXPECT(kPixels.has_value());
        if (kPixels.has_value()) {
            dips.at(kHills ? 1 : 0) = {lightAt(*kPixels, 32, 27)[1], lightAt(*kPixels, 32, 37)[1]};
        }
    }
    std::printf(
        "a lit particle that dips into open ground: above it %.3f, under it %.3f, and without land %.3f, %.3f\n",
        static_cast<double>(dips[1][0]),
        static_cast<double>(dips[1][1]),
        static_cast<double>(dips[0][0]),
        static_cast<double>(dips[0][1]));
    RAWFRAME_EXPECT(dips[0][1] > 0.02F && std::abs(dips[1][1] - dips[0][1]) < 0.05F * dips[0][1] &&
                    std::abs(dips[1][0] - dips[0][0]) < 0.05F * dips[0][0]);
    // The map is kept while the sun stands, and made again when it moves:
    // twice as high, its shadow is half as long.
    const std::uint64_t kMade = (*made)->statistics().landShadowsMade;
    static_cast<void>(kLook(0.2F));
    RAWFRAME_EXPECT(kMade == 1 && (*made)->statistics().landShadowsMade == kMade);
    const auto [kHigh, kSame] = kLook(0.4F);
    RAWFRAME_EXPECT((*made)->statistics().landShadowsMade == kMade + 1);
    RAWFRAME_EXPECT(kHigh[kAt(-180)] == 0 && kHigh[kAt(-125)] < 0.02F && kHigh[kAt(-70)] > kOpen);
    // While another terrain's heights are on their way the map before is shown.
    frame.grounds[1].height = kComing;
    RAWFRAME_EXPECT(kLook(0.4F).first == kHigh && (*made)->statistics().landShadowsMade == kMade + 1);
    frame.grounds[1].height = kFlat;
    // A ridge that casts nothing shades nothing.
    frame.grounds[0].casts = false;
    RAWFRAME_EXPECT(std::abs(kLook(0.2F).first[kAt(-180)] - kOpen) < 0.02F);
    frame.grounds[0].casts = true;
    // Land that casts nothing is shaded by its neighbor all the same: twice as
    // low, the sun leaves the ridge a shadow of 400 meters, half of it there.
    frame.grounds[1].casts = false;
    RAWFRAME_EXPECT(kLook(0.1F).first[kAt(100)] == 0);
    frame.grounds[1].casts = true;
    // A coarse terrain over the same place, listed after it, does not
    // flatten the finer ridge.
    render_scene::SceneGround coarse = frame.grounds[1];
    coarse.position = frame.grounds[0].position;
    coarse.cell = 20;
    frame.grounds.push_back(coarse);
    RAWFRAME_EXPECT(kLook(0.2F).first[kAt(-100)] == 0);
    frame.grounds.pop_back();

    // A slab high over the ridge that leans back from the sun, whose disc goes
    // under the horizon: it has half of its light, then none.
    SceneDraw slab = kPlaced(-100, 81, 20);
    slab.model[0] = slab.model[5] = slab.model[1] = 20 * std::sqrt(0.5F);
    slab.model[4] = -slab.model[1];
    slab.previous = slab.model;
    frame.draws[1] = slab;
    const auto kSlab = [&](float climbs) {
        frame.lights.toSun = {-std::sqrt(1 - (climbs * climbs)), climbs, 0};
        const auto kPixels = drawnWith(
            **framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::framesLandShadowed, kTextures);
        return kPixels.has_value() ? lightAt(*kPixels, 14, 32)[1] : -1;
    };
    const float kOver = kSlab(0.02F);
    const float kOn = kSlab(0);
    const float kUnder = kSlab(-0.02F);
    std::printf("a slab under a sun over the horizon %.3f, on it %.3f, under it %.3f\n",
                static_cast<double>(kOver),
                static_cast<double>(kOn),
                static_cast<double>(kUnder));
    RAWFRAME_EXPECT(kOver > 0.05F && std::abs(kOn - (kOver / 2)) < 0.1F * kOver && kUnder == 0);

    // A pit forty meters deep: its rim shades the floor beside it under a sun
    // halfway up, and the land that is not there shades nothing.
    frame.grounds.resize(1);
    frame.grounds[0].height = kFlat;
    frame.grounds[0].holes = kPit;
    frame.draws = {kPlaced(0, -40, 320)};
    const std::vector<float> kFloor = kLook(1).first;
    RAWFRAME_EXPECT(kFloor[14] < 0.01F && kFloor[18] > 0.05F);

    // Flat land seen from two kilometers up and drawn 1.8 meters lower than it
    // is, as fewer triangles may at that height: it is lit all the same.
    const std::vector<render_scene::SceneGround> kGround = {{.position = {50000 - 160.0, 0, -70000 - 320.0},
                                                             .columns = kColumns,
                                                             .rows = kRows,
                                                             .cell = 10,
                                                             .height = kFlat}};
    frame = scene->queue({.eye = {50000, 2000, -70000},
                          .pitch = -1.5707964F,
                          .fovY = 1.5707964F,
                          .near = 0.1F,
                          .exposure = 14,
                          .aspect = 1});
    frame.temporal.enabled = false;
    frame.tonemapper = render_scene::Tonemapper::Linear;
    frame.dither = false;
    frame.lights.sky = {0, 0, 0};
    frame.lights.ground = {0, 0, 0};
    frame.grounds = kGround;
    frame.draws = {kPlaced(0, -1701.8F, 320)};
    RAWFRAME_EXPECT(kLook(0.1F, 31).first[33] > 0.02F);
}
