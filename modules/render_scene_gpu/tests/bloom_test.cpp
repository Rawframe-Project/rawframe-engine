// The bloom on lavapipe: a small, very bright glowing box in the
// dark spreads light around itself with the bloom, where without it the
// dark stays dark; the more the camera asks, the more it spreads. And
// no texel blacks out a picture: neither one whose surface faces the eye
// exactly, nor one that glows without end.

#include "fixture.h"
#include "rawframe/mesh/shape.h"
#include "rawframe/render/errors.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::scene_fixture;
using render_scene::SceneDraw;
using render_scene::SceneFrame;

namespace {

/// A box 0.6 meters across, four meters ahead, glowing a million nits
/// in no other light, with `intensity` of bloom.
SceneFrame glowing(float intensity) {
    SceneFrame made = looking();
    made.shadows.count = 0;
    made.lights.sun = {0, 0, 0};
    made.lights.sky = {0, 0, 0};
    made.lights.ground = {0, 0, 0};
    render_scene::MaterialBlob glow = render_scene::noMaterial();
    glow[0] = 0;
    glow[1] = 0;
    glow[2] = 0;
    glow[8] = 1000000;
    glow[9] = 1000000;
    glow[10] = 1000000;
    render_scene::SceneDraw box = scene_fixture::box(4, 0.3F, {1, 1, 1, 1});
    box.material = 1;
    made.materials = {render_scene::noMaterial(), glow};
    made.draws = {box};
    if (intensity > 0) {
        made.bloom = {.enabled = true, .intensity = intensity};
    }
    return made;
}

} // namespace

RAWFRAME_TEST(ABrightGlowSpreadsWithTheBloom) {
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
    std::array<std::array<int, 3>, 3> beside{};
    std::array<std::array<int, 3>, 3> middle{};
    const std::array<float, 3> kIntensities = {0, 0.1F, 0.4F};
    for (std::size_t which = 0; which < kIntensities.size(); ++which) {
        const auto kPixels = kIntensities[which] > 0 ? drawnWith(**framer,
                                                                 **made,
                                                                 glowing(kIntensities[which]),
                                                                 kMeshes,
                                                                 &render_scene_gpu::RendererStatistics::framesBloomed)
                                                     : drawn(**framer, **made, glowing(kIntensities[which]), kMeshes);
        RAWFRAME_EXPECT(kPixels.has_value());
        if (!kPixels.has_value()) {
            return;
        }
        middle[which] = at(*kPixels, kSide / 2, kSide / 2);
        beside[which] = at(*kPixels, kSide / 2 + 8, kSide / 2);
        std::printf(
            "bloom %.1f: middle %d, eight pixels beside %d\n", kIntensities[which], middle[which][0], beside[which][0]);
    }
    RAWFRAME_EXPECT(middle[0][0] > 200 && beside[0][0] < 3);
    RAWFRAME_EXPECT(beside[1][0] > beside[0][0] + 10 && beside[2][0] > beside[1][0] + 10);
    RAWFRAME_EXPECT(middle[2][0] > 150);
    // Once it failed, the picture is the one without it.
    render::PartsLeftOut leftOut;
    const auto kFailed = render::ofPart("bloom",
                                        result::fail(result::ErrorClass::Unavailable,
                                                     render::kRenderDomain,
                                                     render::code(render::RenderError::Device),
                                                     "the bloom could not be drawn"));
    RAWFRAME_EXPECT(leftOut.failed(kFailed.error(), {}) == "bloom");
    const auto kWithout = drawn(**framer, **made, glowing(0.4F), kMeshes, {}, kSide, &leftOut);
    RAWFRAME_EXPECT(kWithout.has_value() && at(*kWithout, kSide / 2 + 8, kSide / 2) == beside[0]);
    // So is one drawn into a picture of its own, as a split screen's half is.
    auto view = render_scene_gpu::TextureView::create(*kDevice, **made, 0, kSide, kSide);
    RAWFRAME_EXPECT(view.has_value());
    const std::array<render::FrameRecorder*, 2> kRecorders = {view->get(), made->get()};
    const SceneFrame kGlowing = glowing(0.4F);
    std::array<std::array<int, 3>, 2> inner{};
    for (int attempt = 0; attempt < 1000 && inner[0][0] < 200; ++attempt) {
        (**view).prepare(&kGlowing, kMeshes, {}, {}, render_scene_gpu::Placement{.width = kSide, .height = kSide});
        (**made).prepare(nullptr, kMeshes);
        RAWFRAME_EXPECT((*framer)
                            ->make(kRecorders, {.width = kSide, .height = kSide, .readBack = true, .leftOut = &leftOut})
                            .has_value());
        RAWFRAME_EXPECT((*framer)->finish(kFrameWait).has_value());
        if (const auto& kPixels = (*framer)->pixels(); kPixels.has_value()) {
            inner = {at(*kPixels, kSide / 2, kSide / 2), at(*kPixels, kSide / 2 + 8, kSide / 2)};
        }
    }
    RAWFRAME_EXPECT(inner[0][0] > 200 && inner[1] == beside[0]);
    // Over a threshold it is added; and what is under one does not spread.
    for (const float kThreshold : {1.0F, 1e9F}) {
        SceneFrame frame = glowing(0.4F);
        frame.bloom.threshold = kThreshold;
        const auto kPixels =
            drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::framesBloomed);
        RAWFRAME_EXPECT(kPixels.has_value());
        if (!kPixels.has_value()) {
            return;
        }
        const int kBeside = at(*kPixels, kSide / 2 + 8, kSide / 2)[0];
        RAWFRAME_EXPECT(at(*kPixels, kSide / 2, kSide / 2)[0] >= middle[0][0]);
        RAWFRAME_EXPECT(kThreshold > 1 ? kBeside == beside[0][0] : kBeside > beside[0][0] + 10);
    }
}

RAWFRAME_TEST(AGlowIsAsWideInAPictureOfMoreLines) {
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
    // The box's glow an eighth, a quarter and three eighths of the picture beside
    // its middle.
    std::array<std::array<float, 3>, 3> glow{};
    const std::array<std::uint32_t, 3> kSides = {1024, 1440, 2048};
    for (std::size_t which = 0; which < kSides.size(); ++which) {
        const std::uint32_t kLines = kSides[which];
        const std::uint64_t kBefore = (*made)->statistics().framesBloomed;
        std::optional<std::vector<std::byte>> pixels;
        for (int attempt = 0; attempt < 1000 && (*made)->statistics().framesBloomed == kBefore; ++attempt) {
            pixels = drawn(**framer, **made, glowing(0.4F), kMeshes, {}, kLines);
        }
        RAWFRAME_EXPECT(pixels.has_value());
        if (!pixels.has_value()) {
            return;
        }
        for (std::uint32_t eighth = 1; eighth <= 3; ++eighth) {
            const std::size_t kAt = ((std::size_t{kLines} * (kLines / 2)) + (kLines / 2) + (kLines * eighth / 8)) * 4;
            glow[which][eighth - 1] = static_cast<float>(std::to_integer<int>((*pixels)[kAt]));
        }
        std::printf("a glow over %u lines: %.0f, %.0f, %.0f\n",
                    kLines,
                    static_cast<double>(glow[which][0]),
                    static_cast<double>(glow[which][1]),
                    static_cast<double>(glow[which][2]));
    }
    for (std::size_t eighth = 0; eighth < 3; ++eighth) {
        RAWFRAME_EXPECT(glow[0][eighth] > 10 && std::abs(glow[0][eighth] - glow[1][eighth]) < 4 &&
                        std::abs(glow[0][eighth] - glow[2][eighth]) < 4);
    }
}

namespace {

/// How many of a picture's pixels are black, and the darkest's green.
std::array<int, 2> blackIn(const std::vector<std::byte>& pixels) {
    std::array<int, 2> found = {0, 255};
    for (std::uint32_t y = 0; y < kSide; ++y) {
        for (std::uint32_t x = 0; x < kSide; ++x) {
            const std::array<int, 3> kAt = at(pixels, x, y);
            found[0] += kAt[0] + kAt[1] + kAt[2] == 0 ? 1 : 0;
            found[1] = std::min(found[1], kAt[1]);
        }
    }
    return found;
}

} // namespace

RAWFRAME_TEST(ASurfaceThatFacesTheEyeIsNeverBlack) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(framer.has_value());
    if (!framer.has_value()) {
        return;
    }
    // The inside of a ball about the eye, its normals turned inward: every
    // pixel's surface faces the eye exactly, and the cosine between them
    // rounds to a hair over one in about a quarter of them. With the bloom
    // one that is not a number would take the whole picture.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    frame.draws = {box(0, 3, {1, 1, 1, 1})};
    const auto kSphere = render_scene::engineMesh(render_scene::kSphere);
    mesh::Shape inside{.positions = kSphere->positions,
                       .indices = kSphere->indices,
                       .parts = {{.indexCount = static_cast<std::uint32_t>(kSphere->indices.size())}}};
    for (const mesh::Shading& kShading : kSphere->shading) {
        const mesh::Vector3 kOut = mesh::normalOf(kShading);
        inside.normals.push_back({-kOut[0], -kOut[1], -kOut[2]});
    }
    const auto kBall = std::make_shared<const mesh::Mesh>(*mesh::cooked(inside));
    const render_scene_gpu::MeshSource kMeshes = [&](std::uint64_t) {
        return kBall;
    };
    for (const bool kBlooms : {false, true}) {
        auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
        RAWFRAME_EXPECT(made.has_value());
        if (!made.has_value()) {
            return;
        }
        frame.bloom = {.enabled = kBlooms, .intensity = 0.05F};
        const auto kPixels =
            kBlooms ? drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::framesBloomed)
                    : drawn(**framer, **made, frame, kMeshes);
        RAWFRAME_EXPECT(kPixels.has_value());
        if (!kPixels.has_value()) {
            return;
        }
        const std::array<int, 2> kBlack = blackIn(*kPixels);
        std::printf(
            "bloom %d: %d of %u pixels black, the darkest %d\n", kBlooms ? 1 : 0, kBlack[0], kSide * kSide, kBlack[1]);
        RAWFRAME_EXPECT(kBlack[0] == 0 && kBlack[1] > 60);
    }
}

RAWFRAME_TEST(ALightWithoutEndBlacksOutNothing) {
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
    const render_scene_gpu::MeshSource kMeshes = [&](std::uint64_t) {
        return kBox;
    };
    // A small box that glows without end before a grey sky, through the
    // passes that spread one texel over others; and one whose glow is no
    // number, which is none, also where the shaders' math is free.
    constexpr float kEndless = std::numeric_limits<float>::infinity();
    constexpr float kNoNumber = std::numeric_limits<float>::quiet_NaN();
    for (const auto& [kTemporal, kGlow] : {std::pair{false, kEndless},
                                           std::pair{true, kEndless},
                                           std::pair{false, kNoNumber},
                                           std::pair{true, kNoNumber}}) {
        SceneFrame frame = looking(kTemporal);
        frame.shadows.count = 0;
        SceneDraw lamp = box(4, 0.2F, {1, 1, 1, 1});
        lamp.material = 1;
        render_scene::MaterialBlob endless = render_scene::noMaterial();
        endless[8] = endless[9] = endless[10] = kGlow;
        frame.materials = {render_scene::noMaterial(), endless};
        frame.draws = {lamp};
        frame.bloom = {.enabled = true, .intensity = 0.05F};
        auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
        RAWFRAME_EXPECT(made.has_value());
        if (!made.has_value()) {
            return;
        }
        const auto kPixels =
            drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::framesBloomed);
        RAWFRAME_EXPECT(kPixels.has_value());
        if (!kPixels.has_value()) {
            return;
        }
        const std::array<int, 2> kBlack = blackIn(*kPixels);
        const int kLamp = at(*kPixels, kSide / 2, kSide / 2)[1];
        std::printf("temporal %d, glowing %f: %d of %u pixels black, the lamp %d\n",
                    kTemporal ? 1 : 0,
                    static_cast<double>(kGlow),
                    kBlack[0],
                    kSide * kSide,
                    kLamp);
        if (std::isnan(kGlow)) {
            // The lamp alone is dark.
            RAWFRAME_EXPECT(kBlack[0] < static_cast<int>(kSide * kSide / 20) && kLamp < 10);
        } else {
            RAWFRAME_EXPECT(kBlack[0] == 0 && kLamp > 240);
        }
    }
}

RAWFRAME_TEST(TheSunsGlareStaysAsItsDiscLeavesThePicture) {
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
    const auto kSchema = *schema::RegistryBuilder{}.freeze();
    auto scene = *render_scene::Scene::create(*kSchema, {});
    // The light low in the picture, in the dark under a sun so many degrees over its
    // middle: the picture ends at forty-five. With a roof between the eye and the sun,
    // or none.
    const auto kLook = [&](float over, bool roofed, std::array<float, 3> toSun = looking().lights.toSun) {
        SceneFrame frame = scene->queue({.yaw = std::atan2(-toSun[0], -toSun[2]),
                                         .pitch = std::asin(toSun[1]) - (over * 0.0174533F),
                                         .fovY = 1.5707964F,
                                         .near = 0.1F,
                                         .exposure = 15,
                                         .aspect = 1});
        frame.temporal.enabled = false;
        frame.tonemapper = render_scene::Tonemapper::Linear;
        frame.dither = false;
        frame.lights.sun = {0, 0, 0};
        frame.lights.toSun = toSun;
        frame.lights.sky = {0, 0, 0};
        frame.lights.ground = {0, 0, 0};
        frame.lights.sunWidth = 0.2F;
        frame.lights.disc = {1e9F, 1e9F, 1e9F};
        frame.bloom = {.enabled = true, .intensity = 0.02F, .threshold = 1};
        if (roofed) {
            SceneDraw roof = box(0, 1, {1, 1, 1, 1});
            for (std::size_t axis = 0; axis < 3; ++axis) {
                roof.model[12 + axis] = toSun[axis] * 4;
            }
            frame.draws = {roof};
            frame.materials = {render_scene::noMaterial()};
            frame.shadows.casters = frame.draws;
            for (std::size_t each = 0; each < frame.shadows.count; ++each) {
                frame.shadows.cascades[each].firstCaster = 0;
                frame.shadows.cascades[each].casterCount = 1;
            }
        }
        const auto kPixels = drawnWith(
            **framer,
            **made,
            frame,
            [](std::uint64_t id) {
                return render_scene::engineMesh(id);
            },
            &render_scene_gpu::RendererStatistics::framesBloomed);
        RAWFRAME_EXPECT(kPixels.has_value());
        return kPixels.has_value() ? lightAt(*kPixels, kSide / 2, 48)[1] : -1.0F;
    };
    const float kIn = kLook(39, false);
    const float kLeaving = kLook(45, false);
    const float kOut = kLook(51, false);
    const float kFar = kLook(65, false);
    const float kRoofed = kLook(51, true);
    // A sun that has set, its whole disc under the horizon.
    const float kSet = kLook(51, false, {0, -0.28F, -0.96F});
    std::printf("the sun in the picture %.3f, leaving %.3f, out %.3f, far out %.3f, under a roof %.3f, set %.3f\n",
                kIn,
                kLeaving,
                kOut,
                kFar,
                kRoofed,
                kSet);
    RAWFRAME_EXPECT(kIn > 0.1F && kIn < 0.9F);
    // A lens as wide as this draws the disc larger toward the edge, and so its glare.
    RAWFRAME_EXPECT(std::abs(kLeaving - kIn) < 0.4F * kIn && std::abs(kOut - kLeaving) < 0.4F * kIn);
    RAWFRAME_EXPECT(kFar < 0.8F * kOut && kFar > 0 && kRoofed < 0.05F * kOut && kSet < 0.05F * kOut);
}
