// Lit bodies of particles: a body's are put together in any order, so two that
// pass each other change nothing at once; what lies among them is seen past those
// before it, none of it that is far behind through a slit; and one body lies over
// another by where each ends. Large ones are drawn at half the side, and what stands
// before them, the smallest hole in that and each of two eyes are as clean as before.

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
#include <optional>
#include <tuple>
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

RAWFRAME_TEST(AWireBeforeLargeSmokeStaysAsThinAndDark) {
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
    // Puffs that each cover all of the view, so they are drawn at half the side; and a
    // black wire before them, a pixel and a half wide and leaning, so that it lies
    // between that picture's pixels in every way.
    constexpr std::uint32_t kRows = 1024;
    const auto kSeen = [&](std::size_t smoke, bool wire) {
        SceneFrame frame =
            puffs(std::vector<Puff>(smoke, {.color = {0.8F, 0.8F, 0.8F}, .ahead = 12, .thickness = 1, .size = 40}));
        if (wire) {
            render_scene::SceneDraw rod = box(4, 1, {0, 0, 0, 1});
            rod.model[0] = 1.5F * 4 / kRows;
            rod.model[4] = 0.6F;
            rod.model[5] = 6;
            frame.draws = {rod};
        }
        return drawn(**framer, **made, frame, kMeshes, {}, kRows);
    };
    const auto kSky = kSeen(0, false);
    const auto kWire = kSeen(0, true);
    const auto kSmoke = kSeen(6, false);
    const auto kBoth = kSeen(6, true);
    RAWFRAME_EXPECT(kSky.has_value() && kWire.has_value() && kSmoke.has_value() && kBoth.has_value());
    if (!kSky.has_value() || !kWire.has_value() || !kSmoke.has_value() || !kBoth.has_value()) {
        return;
    }
    // Each pixel is the wire's or the smoke's, whole.
    std::size_t wires = 0;
    int onIt = 0;
    int besideIt = 0;
    int apart = 255;
    for (std::size_t each = 0; each < std::size_t{kRows} * kRows * 4; each += 4) {
        const auto kAt = [each](const auto& picture) {
            return std::to_integer<int>((*picture)[each + 1]);
        };
        if (kAt(kWire) == kAt(kSky)) {
            besideIt = std::max(besideIt, std::abs(kAt(kBoth) - kAt(kSmoke)));
        } else {
            ++wires;
            onIt = std::max(onIt, std::abs(kAt(kBoth) - kAt(kWire)));
            apart = std::min(apart, std::abs(kAt(kSmoke) - kAt(kWire)));
        }
    }
    std::printf("%zu pixels of wire, off by %d at most where the smoke is %d away, and those beside it by %d\n",
                wires,
                onIt,
                apart,
                besideIt);
    RAWFRAME_EXPECT(wires > 1000 && onIt <= 6 && besideIt <= 6 && apart > 40);
}

RAWFRAME_TEST(LargeSmokeShowsThroughTheSmallestHolesAndToTheRim) {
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
    // An odd side, whose last pixels the half picture has no pixel of its own for.
    constexpr std::uint32_t kRows = 1001;
    // Black boards six meters ahead: with a leaning slit of about a pixel between each
    // two; or upright and level ones, so that a hole of one pixel is left where a gap
    // of each meet, at even and odd places.
    enum class Boards : std::uint8_t {
        None,
        Slits,
        Holes
    };
    const auto kSeen = [&](std::size_t smoke, Boards boards) {
        SceneFrame frame =
            puffs(std::vector<Puff>(smoke, {.color = {0.1F, 0.1F, 0.1F}, .ahead = 12, .thickness = 1, .size = 40}));
        constexpr float kPixel = 2 * 6 / static_cast<float>(kRows);
        const auto kBoard = [&](float across, float up, float halfAcross, float halfUp, float leans) {
            render_scene::SceneDraw board = box(6, 1, {0, 0, 0, 1});
            board.model[0] = halfAcross * kPixel;
            board.model[4] = leans;
            board.model[5] = halfUp * kPixel;
            board.model[10] = 1e-4F;
            board.model[12] = across * kPixel;
            board.model[13] = up * kPixel;
            frame.draws.push_back(board);
        };
        for (int each = -40; boards != Boards::None && each <= 40; ++each) {
            const auto kAt = static_cast<float>(each);
            if (boards == Boards::Slits) {
                kBoard(kAt * 40.2F, 0, 19.5F, 600, 7);
            } else {
                // The middle of the picture is that of a pixel.
                kBoard((kAt * 39) + 19.5F, 0, 19, 600, 0);
                kBoard(0, (kAt * 39) + 19.5F, 600, 19, 0);
            }
        }
        return drawn(**framer, **made, frame, kMeshes, {}, kRows);
    };
    const auto kSky = kSeen(0, Boards::None);
    const auto kSmoke = kSeen(6, Boards::None);
    RAWFRAME_EXPECT(kSky.has_value() && kSmoke.has_value());
    if (!kSky.has_value() || !kSmoke.has_value()) {
        return;
    }
    const auto kGreen = [](const auto& picture, std::size_t pixel) {
        return std::to_integer<int>((*picture)[(pixel * 4) + 1]);
    };
    for (const Boards kBoards : {Boards::Slits, Boards::Holes}) {
        const auto kAlone = kSeen(0, kBoards);
        const auto kBoth = kSeen(6, kBoards);
        RAWFRAME_EXPECT(kAlone.has_value() && kBoth.has_value());
        if (!kAlone.has_value() || !kBoth.has_value()) {
            return;
        }
        std::size_t open = 0;
        int most = 0;
        int apart = 255;
        for (std::size_t each = 0; each < std::size_t{kRows} * kRows; ++each) {
            // Where a slit runs out of the picture after some pixels, no line of it is
            // left to be met.
            const std::size_t kRim = kBoards == Boards::Slits ? 4 : 0;
            const std::size_t kAcross = each % kRows;
            const std::size_t kDown = each / kRows;
            if (kGreen(kAlone, each) == kGreen(kSky, each) && std::min(kAcross, kDown) >= kRim &&
                std::max(kAcross, kDown) < kRows - kRim) {
                ++open;
                most = std::max(most, std::abs(kGreen(kBoth, each) - kGreen(kSmoke, each)));
                apart = std::min(apart, std::abs(kGreen(kSmoke, each) - kGreen(kSky, each)));
            }
        }
        std::printf("%zu pixels of %s, off by %d at most where the smoke is %d from the sky\n",
                    open,
                    kBoards == Boards::Slits ? "slits" : "holes",
                    most,
                    apart);
        // One in each cell of 39 pixels, or a line of them.
        RAWFRAME_EXPECT(kBoards == Boards::Slits ? open > 20'000 : open > 600 && open < 700);
        RAWFRAME_EXPECT(most <= 10 && apart > 30);
    }
    // The smoke is as thick at the last pixels as at those four before.
    int onRim = 0;
    for (std::size_t each = 0; each < std::size_t{kRows} * kRows; ++each) {
        const std::size_t kAcross = each % kRows;
        const std::size_t kDown = each / kRows;
        if (kAcross == kRows - 1 || kDown == kRows - 1) {
            const std::size_t kBefore = each - (kAcross == kRows - 1 ? 4 : 0) - (kDown == kRows - 1 ? 4 * kRows : 0);
            onRim = std::max(onRim, std::abs(kGreen(kSmoke, each) - kGreen(kSmoke, kBefore)));
        }
    }
    std::printf("the rim is off by %d\n", onRim);
    RAWFRAME_EXPECT(onRim <= 6);
}

RAWFRAME_TEST(TwoEyesSeeLargeSmokeAsOneDoes) {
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
    // An odd side, so that the half picture's last pixels are over the eye's rim; and
    // the eyes 64 mm apart, a rod before the smoke and two meters off.
    constexpr std::uint32_t kEye = 1001;
    const auto kSeenFrom = [&](float right) {
        SceneFrame frame =
            puffs(std::vector<Puff>(6, {.color = {0.8F, 0.8F, 0.8F}, .ahead = 12, .thickness = 1, .size = 40}));
        render_scene::SceneDraw rod = box(2, 1, {0, 0, 0, 1});
        rod.model[0] = 0.02F;
        rod.model[4] = 0.6F;
        rod.model[5] = 6;
        rod.model[12] -= right;
        for (auto& each : frame.particles.records) {
            each.place[0] -= right;
        }
        frame.draws = {rod};
        return frame;
    };
    const std::array<SceneFrame, 2> kFrames = {kSeenFrom(-0.032F), kSeenFrom(0.032F)};
    const std::array kAlone = {drawn(**framer, **made, kFrames[0], kMeshes, {}, kEye),
                               drawn(**framer, **made, kFrames[1], kMeshes, {}, kEye)};
    auto left = render_scene_gpu::TextureView::create(*kDevice, **made, 0, kEye, kEye);
    auto right = render_scene_gpu::TextureView::create(*kDevice, **made, 0, kEye, kEye);
    RAWFRAME_EXPECT(left.has_value() && right.has_value() && kAlone[0].has_value() && kAlone[1].has_value());
    if (!left.has_value() || !right.has_value() || !kAlone[0].has_value() || !kAlone[1].has_value()) {
        return;
    }
    const std::array<render::FrameRecorder*, 3> kRecorders = {left->get(), right->get(), made->get()};
    std::optional<std::vector<std::byte>> both;
    for (int attempt = 0; attempt < 1000 && !((**left).settled() && (**right).settled() && both.has_value());
         ++attempt) {
        (**left).prepare(&kFrames[0], kMeshes, {}, {}, render_scene_gpu::Placement{.x = 0, .y = 0});
        (**right).prepare(&kFrames[1], kMeshes, {}, {}, render_scene_gpu::Placement{.x = kEye, .y = 0});
        (**made).prepare(nullptr, kMeshes);
        RAWFRAME_EXPECT(
            (*framer)->make(kRecorders, {.width = 2 * kEye, .height = kEye, .readBack = true}).value_or(false));
        RAWFRAME_EXPECT((*framer)->finish(kFrameWait).has_value());
        both = (*framer)->pixels();
    }
    RAWFRAME_EXPECT(both.has_value());
    if (!both.has_value()) {
        return;
    }
    for (std::size_t eye = 0; eye < 2; ++eye) {
        int most = 0;
        for (std::size_t each = 0; each < std::size_t{kEye} * kEye; ++each) {
            const std::size_t kIn = ((each / kEye) * 2 * kEye) + (eye * kEye) + (each % kEye);
            most = std::max(most,
                            std::abs(std::to_integer<int>((*both)[(kIn * 4) + 1]) -
                                     std::to_integer<int>((*kAlone.at(eye))[(each * 4) + 1])));
        }
        std::printf("eye %zu is off by %d at most from the same picture alone\n", eye, most);
        RAWFRAME_EXPECT(most <= 1);
    }
}

RAWFRAME_TEST(APaneLiesOverTheSmokeThatIsAllBehindIt) {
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
    // A pane three meters ahead, drawn as one sees through: gray and thick enough to
    // hide all behind it, and seen from its back, as a window is from inside. Red
    // smoke past it; before it; and both, as one body, over which no one order is right.
    // Its triangles are there twice, to be drawn from either place, as pieces are.
    mesh::Mesh twice = *leaf(-1);
    twice.indices.insert(twice.indices.end(), twice.indices.begin(), twice.indices.end());
    const auto kPane = std::make_shared<const mesh::Mesh>(std::move(twice));
    const render_scene_gpu::MeshSource kMeshes = [&kPane](std::uint64_t) {
        return kPane;
    };
    const std::array<float, 3> kRed = {1, 0.1F, 0.1F};
    const Puff kPast{.color = kRed, .ahead = 8, .thickness = 6, .size = 10};
    const Puff kNearer{.color = kRed, .ahead = 1.4F, .thickness = 6, .size = 0.8F};
    struct As {
        int before = 0;
        float elapsed = 0.1F;
        std::uint32_t firstIndex = 0;
        /// How many times the pane is drawn.
        std::size_t panes = 1;
        bool cut = false;
    };
    const auto kSeen = [&](const char* name, SceneFrame given, bool pane, const As& as = {}) {
        given.elapsed = as.elapsed;
        given.cut = as.cut;
        if (pane) {
            given.materials.push_back(render_scene::noMaterial());
            // Double-sided.
            given.materials.back()[render_scene::kFlagsAt] = 64;
            given.textures.resize(3);
            render_scene::SceneDraw drawn = box(3, 0.4F, {0.5F, 0.5F, 0.5F, 1}, 1);
            drawn.material = 2;
            drawn.firstIndex = as.firstIndex;
            drawn.indexCount = 6;
            given.draws.assign(as.panes, drawn);
            seenThrough(given, as.panes);
        }
        for (int frame = 0; frame < as.before; ++frame) {
            static_cast<void>(drawnWhole(**framer, **made, given, kMeshes));
        }
        const auto kPixels = drawnWhole(**framer, **made, given, kMeshes);
        const auto kMiddle = kPixels.has_value() ? at(*kPixels, 32, 32) : std::array<int, 3>{-1, -1, -1};
        const auto kBeside = kPixels.has_value() ? at(*kPixels, 32, 18) : std::array<int, 3>{-1, -1, -1};
        std::printf("%s: %d %d %d, beside it %d %d %d\n",
                    name,
                    kMiddle[0],
                    kMiddle[1],
                    kMiddle[2],
                    kBeside[0],
                    kBeside[1],
                    kBeside[2]);
        // How many pixels in the pane are green, as the streak is.
        int green = 0;
        for (std::size_t pixel = 0; pixel < 81 && kPixels.has_value(); ++pixel) {
            const std::array<int, 3> kAt = at(*kPixels, 28 + (pixel % 9), 28 + (pixel / 9));
            green += kAt[1] > kAt[0] + 40 ? 1 : 0;
        }
        std::printf("%d of 81 pixels green\n", green);
        return std::tuple{kMiddle, kBeside, green};
    };
    // The first is drawn while the smoke's pipelines are still made.
    const auto [kGlass, kGlassBeside, kNone] = kSeen("a glass before it", puffs({kPast}), true);
    const auto [kSmoke, kSmokeBeside, kNoneAlone] = kSeen("smoke alone", puffs({kPast}), false);
    const auto [kOver, kOverBeside, kNoneOver] = kSeen("smoke before the glass", puffs({kNearer}), true);
    const auto [kBoth, kBothBeside, kNoneBoth] = kSeen("smoke on both sides", puffs({kPast, kNearer}), true);
    // It goes back over the smoke once none was before it for a third of a second, and not where a
    // line of the view, as an editor's outline, is seen over it.
    const auto [kHeld, kHeldBeside, kNoneHeld] = kSeen("the nearer just gone", puffs({kPast}), true);
    const auto [kFast, kFastBeside, kNoneFast] =
        kSeen("at 300 pictures a second", puffs({kPast}), true, {.before = 40, .elapsed = 1.0F / 300});
    const auto [kPiece, kPieceBeside, kNonePiece] =
        kSeen("drawn in another piece", puffs({kPast}), true, {.elapsed = 0, .firstIndex = 6});
    const auto [kAgain, kAgainBeside, kNoneAgain] = kSeen("and gone for longer", puffs({kPast}), true, {.before = 3});
    // Nor just after more panes than a frame tells apart.
    static_cast<void>(kSeen("very many", puffs({kPast}), true, {.panes = 513}));
    const auto [kFewer, kFewerBeside, kNoneFewer] = kSeen("one again", puffs({kPast}), true);
    // What another place showed holds nothing back.
    const auto [kCut, kCutBeside, kNoneCut] = kSeen("after a cut", puffs({kPast}), true, {.cut = true});
    SceneFrame lined = puffs({kPast});
    // Past the pane's own material: the first of the two that the lines have.
    lined.particles.ribbons = {{.material = 3, .first = 0, .count = 2}};
    lined.particles.ribbonPoints = {{.place = {0.25F, 0.25F, -2}, .width = 0.01F},
                                    {.place = {0.25F, 0.3F, -2}, .width = 0.01F}};
    const auto [kLined, kLinedBeside, kNoneLined] = kSeen("a line before it", lined, true);
    for (const std::array<int, 3>& kStays : {kHeld, kFast, kPiece, kFewer, kLined}) {
        RAWFRAME_EXPECT(kStays[0] > kStays[1] + 60);
    }
    RAWFRAME_EXPECT(std::abs(kAgain[0] - kAgain[1]) < 8 && std::abs(kCut[0] - kCut[1]) < 8);
    RAWFRAME_EXPECT(kSmoke[0] > kSmoke[1] + 60 && std::abs(kGlass[0] - kGlass[1]) < 8);
    RAWFRAME_EXPECT(kOver[0] > kOver[1] + 60 && kBoth[0] > kBoth[1] + 60);
    // Beside the glass the smoke is what it was.
    for (std::size_t each = 0; each < 3; ++each) {
        RAWFRAME_EXPECT(std::abs(kGlassBeside.at(each) - kSmokeBeside.at(each)) <= 2);
    }
    // A spark that flew through the glass, slowed by the air: its streak reaches four
    // times as far back as its speed tells, and its end is before the glass.
    SceneFrame flown = puffs({}, 4.4F);
    flown.particles.emitters.back().streak = 0.6F;
    flown.particles.emitters.back().drag = 4;
    flown.particles.records.back().size = 1;
    flown.particles.records.back().through = 0.5F;
    flown.particles.records.back().velocity = {0, -0.2F, -1};
    const auto [kStreak, kStreakBeside, kGreen] = kSeen("a streak through the glass", flown, true);
    RAWFRAME_EXPECT(kNone == 0 && kGreen > 0);
}
