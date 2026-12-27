// Lit bodies of particles: a body's are put together in any order, so two that
// pass each other change nothing at once; what lies among them is seen past those
// before it, none of it that is far behind through a slit; and one body lies over
// another by where each ends.

#include "fixture.h"
#include "rawframe/material/material.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/test/test.h"
#include "rawframe/texture/texture.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::scene_fixture;
using render_scene::SceneFrame;

namespace {

/// Puffs in light from all around, each by its color, its place `ahead` of the eye
/// and its body's channel, drawn in this order; and one unlit spark, green, or none.
struct Puff {
    std::array<float, 3> color{};
    float ahead = 5;
    std::uint32_t channel = 0;
    float thickness = 2;
    /// How much of it the air has eaten, nought for none, and how large it is.
    float wear = 0;
    float size = 3;
    float up = 0;
};

SceneFrame puffs(const std::vector<Puff>& these, float spark = 0) {
    material::Material white;
    white.surface.baseColor = {1, 1, 1};
    material::Material glow;
    glow.surface.geometryOpacity = 0;
    glow.surface.emissionColor = {0, 1, 0};
    glow.surface.emissionLuminance = 20000;
    SceneFrame made = looking();
    made.tonemapper = render_scene::Tonemapper::Linear;
    made.shadows.count = 0;
    made.lights.sun = {0, 0, 0};
    made.lights.sky = made.lights.ground = {8000, 8000, 8000};
    made.materials = {render_scene::sceneBlobOf(material::blobOf(white)),
                      render_scene::sceneBlobOf(material::blobOf(glow))};
    made.textures.resize(2);
    for (const Puff& kPuff : these) {
        made.particles.emitters.push_back({.first = static_cast<std::uint32_t>(made.particles.records.size()),
                                           .count = 1,
                                           .lifetime = 2,
                                           .lit = true,
                                           .thickness = kPuff.thickness,
                                           .channel = kPuff.channel});
        if (kPuff.wear > 0) {
            made.particles.emitters.back().wear = particles::WearDraw{
                .wear = {.from = kPuff.wear, .to = kPuff.wear, .after = 0, .scale = 1}, .across = 4};
        }
        made.particles.records.push_back({.place = {0, kPuff.up, -kPuff.ahead},
                                          .size = kPuff.size,
                                          .color = {kPuff.color[0], kPuff.color[1], kPuff.color[2], 1}});
    }
    if (spark > 0) {
        made.particles.emitters.push_back({.material = 1,
                                           .first = static_cast<std::uint32_t>(made.particles.records.size()),
                                           .count = 1,
                                           .lifetime = 2});
        made.particles.records.push_back({.place = {0, 0, -spark}, .size = 0.5F});
    }
    return made;
}

} // namespace

RAWFRAME_TEST(ALitBodyIsPutTogetherInAnyOrder) {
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
    const auto kColor = [&](const char* name, const SceneFrame& given) {
        const auto kPixels =
            litWith(**framer, **made, given, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn);
        const auto kThere = kPixels.has_value() ? at(*kPixels, 32, 32) : std::array<int, 3>{-1, -1, -1};
        std::printf("%s %d %d %d\n", name, kThere[0], kThere[1], kThere[2]);
        return kThere;
    };
    const std::array<float, 3> kRed = {1, 0.1F, 0.1F};
    const std::array<float, 3> kBlue = {0.1F, 0.1F, 1};
    // Two that pass each other, a centimeter before and after.
    const auto kBefore = kColor("red passes blue", puffs({{kRed, 5.01F}, {kBlue, 5}}));
    const auto kAfter = kColor("and is past it", puffs({{kBlue, 5}, {kRed, 4.99F}}));
    for (std::size_t each = 0; each < 3; ++each) {
        RAWFRAME_EXPECT(std::abs(kBefore.at(each) - kAfter.at(each)) <= 3);
    }
    RAWFRAME_EXPECT(kBefore[0] > 20 && kBefore[2] > 20);
    // Apart, the nearer hides most of the farther, whichever is drawn first.
    const auto kNear = kColor("red before blue", puffs({{kRed, 4}, {kBlue, 9}}));
    RAWFRAME_EXPECT(kNear[0] > kNear[2] + 40);
    // Two bodies: the one that ends nearer lies over the other, of whose own color
    // next to nothing is left (each has a tenth of the other two in its own).
    const auto kOver = kColor("a red body before a blue", puffs({{kRed, 4, 0, 6}, {kBlue, 9, 1, 6}}));
    const auto kUnder = kColor("a red body behind a blue", puffs({{kRed, 9, 0, 6}, {kBlue, 4, 1, 6}}));
    RAWFRAME_EXPECT(kOver[2] <= kOver[1] + 6 && kUnder[0] <= kUnder[1] + 6);
    // A spark before a body, in it and behind it.
    const std::vector<Puff> kBody = {{kRed, 6}, {kRed, 5}, {kRed, 4}};
    const int kDark = kColor("a body", puffs(kBody))[1];
    const int kBright = kColor("a spark before it", puffs(kBody, 2))[1] - kDark;
    const int kAmong = kColor("in it", puffs(kBody, 4.5F))[1] - kDark;
    const int kBehind = kColor("behind it", puffs(kBody, 9))[1] - kDark;
    RAWFRAME_EXPECT(kBright > kAmong + 10 && kAmong > kBehind + 5 && kBehind >= 0);
}

RAWFRAME_TEST(ARimHidesAsMuchOfTheSmokeBehindItAsOfTheSky) {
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
    // A black puff that the air has half eaten, before the sky and before a gray
    // one that fills the view; and each of those two without it.
    const Puff kWorn{.ahead = 2.2F, .thickness = 7, .wear = 0.5F};
    const Puff kWhite{.color = {0.6F, 0.6F, 0.6F}, .ahead = 16, .thickness = 9, .size = 20};
    const auto kSeen = [&](const std::vector<Puff>& these) {
        const auto kPixels =
            litWith(**framer, **made, puffs(these), kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn);
        std::vector<double> light;
        for (std::uint32_t each = 0; each < 64 * 64 && kPixels.has_value(); ++each) {
            const double kShown = at(*kPixels, each % 64, each / 64)[1] / 255.0;
            light.push_back(std::pow((kShown + 0.055) / 1.055, 2.4));
        }
        return light;
    };
    const std::vector<double> kSky = kSeen({});
    const std::vector<double> kBefore = kSeen({kWorn});
    const std::vector<double> kSmoke = kSeen({kWhite});
    const std::vector<double> kAmong = kSeen({kWhite, kWorn});
    int rim = 0;
    double off = 0;
    double most = 0;
    for (std::size_t at = 0; at < kSky.size() && at < kAmong.size(); ++at) {
        const double kLeft = kBefore[at] / kSky[at];
        if (kLeft > 0.1 && kLeft < 0.9) {
            const double kOff = std::abs(kAmong[at] / kSmoke[at] - kLeft);
            ++rim;
            off += kOff;
            most = std::max(most, kOff);
        }
    }
    std::printf("%d pixels of rim, off by %.3f, at most %.3f\n", rim, off / std::max(rim, 1), most);
    RAWFRAME_EXPECT(rim > 100 && off / rim < 0.13);
}

RAWFRAME_TEST(ABrightBodyKeepsItsHue) {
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
    // Four thin orange puffs, each seen past the others: in plain light, and as bright
    // as fire is at night, 32,768 times that, which the camera's grade takes back.
    const auto kShown = [&](float times) {
        const Puff kOrange{.color = {1, 0.6F, 0.2F}, .ahead = 5, .thickness = 1};
        SceneFrame frame = puffs({kOrange, kOrange, kOrange, kOrange});
        const float kLight = 24'000 * times;
        frame.lights.sky = frame.lights.ground = {kLight, kLight, kLight};
        frame.grading.enabled = true;
        frame.grading.balance = {1 / times, 0, 0, 0, 1 / times, 0, 0, 0, 1 / times};
        const auto kPixels =
            litWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn);
        const auto kSeen = kPixels.has_value() ? lightAt(*kPixels, 32, 32) : std::array<float, 3>{};
        std::printf("orange %.0f times as bright: %.3f %.3f %.3f\n", times, kSeen[0], kSeen[1], kSeen[2]);
        return kSeen;
    };
    const std::array<float, 3> kPlain = kShown(1);
    const std::array<float, 3> kBright = kShown(32'768);
    RAWFRAME_EXPECT(kPlain[0] > 0.2F && kBright[0] > 0.2F);
    for (const std::size_t kEach : {1U, 2U}) {
        RAWFRAME_EXPECT(std::abs((kBright.at(kEach) / kBright[0]) - (kPlain.at(kEach) / kPlain[0])) < 0.03F);
    }
}

RAWFRAME_TEST(NothingFarBehindShowsThroughASlit) {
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
    static_cast<void>(
        litWith(**framer, **made, puffs({{}}), kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn));
    // A red puff with a slit in its texture, a blue one behind it, and far behind that
    // three green ones, all apart. The slit is so narrow that in the small
    // picture of how thick they are there is none, but it lets the blue one show.
    constexpr std::uint32_t kAcross = 256;
    texture::Texture slit{.format = texture::Format::Rgba8};
    texture::Level level{.width = kAcross, .height = kAcross};
    for (std::uint32_t at = 0; at < kAcross * kAcross; ++at) {
        const bool kOpen = at % kAcross >= (kAcross / 2) - 1 && at % kAcross <= (kAcross / 2) + 1;
        level.bytes.insert(level.bytes.end(), 3, std::byte{255});
        level.bytes.push_back(std::byte{static_cast<std::uint8_t>(kOpen ? 0 : 255)});
    }
    slit.levels.push_back(std::move(level));
    const auto kSlit = std::make_shared<const texture::Texture>(std::move(slit));
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        return id == 0xb3 ? kSlit : nullptr;
    };
    material::Material cut;
    cut.surface.baseColor = {1, 1, 1};
    cut.textures.base.id = 0xb3;
    cut.textures.opacity = true;
    std::vector<Puff> these(3, Puff{.color = {0.1F, 1, 0.1F}, .ahead = 14, .thickness = 20, .size = 6});
    these.push_back({.color = {0.1F, 0.1F, 1}, .ahead = 8, .thickness = 12, .size = 4});
    these.push_back({.color = {1, 0.1F, 0.1F}, .ahead = 4, .thickness = 12, .size = 3});
    SceneFrame frame = puffs(these);
    frame.particles.emitters.back().material = 2;
    frame.materials.push_back(render_scene::sceneBlobOf(material::blobOf(cut)));
    frame.textures.resize(3);
    frame.textures[2].base.id = 0xb3;
    constexpr std::uint32_t kRows = 1024;
    static_cast<void>(drawnWhole(**framer, **made, frame, kMeshes, kTextures));
    const auto kPixels = drawn(**framer, **made, frame, kMeshes, kTextures, kRows);
    RAWFRAME_EXPECT(kPixels.has_value());
    if (!kPixels.has_value()) {
        return;
    }
    // Along the row through its middle: the bluest place, and the greenest.
    std::array<int, 2> most{};
    for (std::size_t x = (kRows / 2) - 32; x < (kRows / 2) + 32; ++x) {
        const std::size_t kAt = ((std::size_t{kRows / 2} * kRows) + x) * 4;
        most[0] = std::max(most[0], std::to_integer<int>((*kPixels)[kAt + 2]));
        most[1] = std::max(most[1], std::to_integer<int>((*kPixels)[kAt + 1]));
    }
    std::printf("in the slit blue %d and green %d\n", most[0], most[1]);
    RAWFRAME_EXPECT(most[0] > most[1] + 60);
}

RAWFRAME_TEST(NoCellShowsInTheSmokeThatItIsPutTogetherBy) {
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
    // A red puff before a blue one, so thick that within a cell of its rim it hides
    // nothing and all, in a picture of which a cell has some five rows; and the same
    // two rows higher: the one picture is the other, moved.
    constexpr std::uint32_t kRows = 1024;
    constexpr std::uint32_t kMoved = 2;
    constexpr float kRow = 2.0F / static_cast<float>(kRows);
    const auto kSeen = [&](std::uint32_t rows) {
        const float kUp = kRow * static_cast<float>(rows);
        return drawn(**framer,
                     **made,
                     puffs({{.color = {0.1F, 0.1F, 1}, .ahead = 9, .thickness = 40, .size = 12, .up = 9 * kUp},
                            {.color = {1, 0.1F, 0.1F}, .ahead = 5, .thickness = 400, .size = 4, .up = 5 * kUp}}),
                     kMeshes,
                     {},
                     kRows);
    };
    static_cast<void>(
        litWith(**framer, **made, puffs({{}}), kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn));
    const auto kStill = kSeen(0);
    const auto kHigher = kSeen(kMoved);
    RAWFRAME_EXPECT(kStill.has_value() && kHigher.has_value());
    if (!kStill.has_value() || !kHigher.has_value()) {
        return;
    }
    int most = 0;
    for (std::size_t row = 256; row < 768; ++row) {
        for (std::size_t each = (row * kRows + 256) * 4; each < (row * kRows + 768) * 4; each += 4) {
            const int kRed = std::to_integer<int>((*kStill)[each]);
            const int kMovedRed = std::to_integer<int>((*kHigher)[each - (std::size_t{kMoved} * kRows * 4)]);
            most = std::max(most, std::abs(kRed - kMovedRed));
        }
    }
    std::printf("moved by two rows, a pixel changes by at most %d\n", most);
    RAWFRAME_EXPECT(most <= 10);
}
