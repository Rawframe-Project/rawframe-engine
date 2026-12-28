// Particles on lavapipe: a frame's particles are drawn where they are, in
// their colors, and those a frame does not hold are not; a streak is drawn
// back through where drag let its particle come from; one behind a model is
// hidden; the sun, the sky, and a shadow fall on a lit one; an emitting
// material with no opacity adds its light over what is
// behind; a frame uploads what it may of every view's, the nearest first; a
// ribbon is drawn across its points, its width about them; and light that
// adds up past what the scene's target holds is drawn white, not black.

#include "fixture.h"
#include "rawframe/material/material.h"
#include "rawframe/particles_gpu/particles.h"
#include "rawframe/render/frame.h"
#include "rawframe/render/uploads.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/test/test.h"
#include "rawframe/texture/texture.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::scene_fixture;
using render_scene::SceneFrame;

namespace {

/// An unlit red material, or one that only emits green light.
render_scene::MaterialBlob red() {
    material::Material made{.shading = material::Shading::Unlit};
    made.surface.baseColor = {1, 0, 0};
    return render_scene::sceneBlobOf(material::blobOf(made));
}

render_scene::MaterialBlob glowing() {
    material::Material made;
    made.surface.geometryOpacity = 0;
    made.surface.emissionColor = {0, 1, 0};
    // About one, times the exposure at EV 15.
    made.surface.emissionLuminance = 20000;
    return render_scene::sceneBlobOf(material::blobOf(made));
}

/// A white particle of the first material five meters ahead, `right` of the
/// middle, `size` across.
SceneFrame seen(render_scene::MaterialBlob material, float right, float size) {
    SceneFrame made = looking();
    made.tonemapper = render_scene::Tonemapper::Linear;
    made.materials = {material};
    made.textures = {render_scene::SceneTextures{}};
    made.particles.records = {particles::ParticleRecord{.place = {right, 0, -5}, .size = size}};
    made.particles.emitters = {particles::EmitterDraw{.first = 0, .count = 1, .lifetime = 2}};
    return made;
}

/// A white picture of twenty-six megabytes, more than a frame uploads.
std::shared_ptr<const texture::Texture> largePicture() {
    constexpr std::uint32_t kAcross = 2560;
    texture::Texture made{.format = texture::Format::Rgba8Srgb};
    made.levels.push_back({.width = kAcross,
                           .height = kAcross,
                           .bytes = std::vector<std::byte>(std::size_t{kAcross} * kAcross * 4, std::byte{255})});
    return std::make_shared<const texture::Texture>(std::move(made));
}

/// The view with no particles.
SceneFrame empty(render_scene::MaterialBlob material) {
    SceneFrame made = seen(material, 0, 1);
    made.particles = {};
    return made;
}

} // namespace

RAWFRAME_TEST(ParticlesAreDrawnWhereTheyAre) {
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
    const auto kSky = drawn(**framer, **made, empty(red()), kMeshes);
    RAWFRAME_EXPECT(kSky.has_value());
    if (!kSky.has_value()) {
        return;
    }
    const auto kBlue = at(*kSky, 32, 32);
    std::printf("sky: %d %d %d\n", kBlue[0], kBlue[1], kBlue[2]);

    // Red in the middle, the sky beside it.
    const auto kMiddle =
        litWith(**framer, **made, seen(red(), 0, 1), kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn);
    RAWFRAME_EXPECT(kMiddle.has_value() && (*made)->statistics().particlesDrawn >= 1);
    if (kMiddle.has_value()) {
        const auto kThere = at(*kMiddle, 32, 32);
        std::printf("middle: %d %d %d, beside %d\n", kThere[0], kThere[1], kThere[2], at(*kMiddle, 50, 32)[0]);
        RAWFRAME_EXPECT(kThere[0] == 255 && kThere[1] == 0 && kThere[2] == 0);
        RAWFRAME_EXPECT(at(*kMiddle, 50, 32) == at(*kSky, 50, 32));
    }
    // Two emitters' particles, the second's 1.26 meters right: eight
    // pixels at five meters ahead (a quarter turn high over 64 pixels).
    // An emitter naming particles the frame does not hold draws none.
    SceneFrame two = seen(red(), -1.26F, 0.6F);
    two.particles.records.push_back(particles::ParticleRecord{.place = {1.26F, 0, -5}, .size = 0.6F});
    two.particles.emitters.push_back(particles::EmitterDraw{.first = 1, .count = 1});
    two.particles.emitters.push_back(particles::EmitterDraw{.first = 1, .count = 5});
    const std::uint64_t kBefore = (*made)->statistics().particlesDrawn;
    const auto kTwo = drawn(**framer, **made, two, kMeshes);
    RAWFRAME_EXPECT(kTwo.has_value() && ((*made)->statistics().particlesDrawn - kBefore) % 2 == 0);
    if (kTwo.has_value()) {
        RAWFRAME_EXPECT(at(*kTwo, 24, 31)[0] == 255 && at(*kTwo, 40, 31)[0] == 255);
        RAWFRAME_EXPECT(at(*kTwo, 32, 31) == at(*kSky, 32, 31));
    }

    // Behind a grey box between it and the eye: hidden.
    SceneFrame hidden = seen(red(), 0, 1);
    hidden.draws = {box(3, 0.5F, {0.5F, 0.5F, 0.5F, 1})};
    const auto kHidden = drawn(**framer, **made, hidden, kMeshes);
    hidden.particles = {};
    const auto kBox = drawn(**framer, **made, hidden, kMeshes);
    RAWFRAME_EXPECT(kHidden.has_value() && kBox.has_value());
    if (kHidden.has_value() && kBox.has_value()) {
        RAWFRAME_EXPECT(at(*kHidden, 32, 32) == at(*kBox, 32, 32));
    }

    // Emitting with no opacity: its green added over the sky, the sky's
    // red and blue kept.
    const auto kGlow = drawn(**framer, **made, seen(glowing(), 0, 1), kMeshes);
    RAWFRAME_EXPECT(kGlow.has_value());
    if (kGlow.has_value()) {
        const auto kAdded = at(*kGlow, 32, 32);
        std::printf("glow: %d %d %d\n", kAdded[0], kAdded[1], kAdded[2]);
        RAWFRAME_EXPECT(kAdded[1] > kBlue[1] + 40 && std::abs(kAdded[0] - kBlue[0]) <= 2 &&
                        std::abs(kAdded[2] - kBlue[2]) <= 2);
    }
}

RAWFRAME_TEST(AStreakGoesBackAsDragLetItsParticleCome) {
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
    const auto kSky = drawn(**framer, **made, empty(red()), kMeshes);
    // Two meters right of the middle, going right, slowed to a third by a
    // drag of one over its second: at 1.1 meters a second now, it came
    // 1.89 meters. A streak of the whole second starts by the middle; one
    // whose particle is half as old, halfway through a life half as long,
    // goes no farther back than its birth: 0.71 meters.
    SceneFrame streaked = seen(red(), 2, 1.5F);
    streaked.particles.records[0].velocity = {1.1F, 0, 0};
    streaked.particles.records[0].through = 0.5F;
    streaked.particles.emitters[0].streak = 1;
    streaked.particles.emitters[0].drag = 1;
    // The first, once its pipeline is made.
    const auto kLong =
        litWith(**framer, **made, streaked, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn);
    streaked.particles.emitters[0].lifetime = 1;
    const auto kShort = drawn(**framer, **made, streaked, kMeshes);
    RAWFRAME_EXPECT(kSky.has_value() && kLong.has_value() && kShort.has_value());
    if (kSky.has_value() && kLong.has_value() && kShort.has_value()) {
        // 0.8 meters right, past the short one's end; and behind both.
        std::printf(
            "streak: long %d, short %d, sky %d\n", at(*kLong, 37, 31)[0], at(*kShort, 37, 31)[0], at(*kSky, 37, 31)[0]);
        RAWFRAME_EXPECT(at(*kLong, 37, 31)[0] > at(*kSky, 37, 31)[0] + 40);
        RAWFRAME_EXPECT(at(*kShort, 37, 31) == at(*kSky, 37, 31) && at(*kLong, 28, 31) == at(*kSky, 28, 31));
        RAWFRAME_EXPECT(at(*kShort, 43, 31)[0] > at(*kSky, 43, 31)[0] + 40);
    }
}

RAWFRAME_TEST(TheNearestParticlesAreUploadedFirst) {
    // Two emitters, the farther first, two hundred particles each: what
    // they take is their records and their blocks, counted as the device
    // does.
    particles::Frame frame;
    frame.records.resize(400);
    frame.emitters = {particles::EmitterDraw{.first = 0, .count = 200},
                      particles::EmitterDraw{.first = 200, .count = 200}};
    const std::uint64_t kAll = particles_gpu::uploadBytesOf(frame, render::kFrameUploadBytes);
    RAWFRAME_EXPECT(kAll > 400 * sizeof(particles::ParticleRecord) && kAll < 440 * sizeof(particles::ParticleRecord) &&
                    kAll == render::bufferUploadBytes(kAll));
    // Never past what it is given, whatever that is, and as much of it as
    // whole writes take; none where there is no room for one.
    for (const std::uint64_t kMost : {kAll - 1, kAll / 2, kAll / 3 + 7}) {
        const std::uint64_t kTaken = particles_gpu::uploadBytesOf(frame, kMost);
        RAWFRAME_EXPECT(kTaken <= kMost && kTaken + (2 * render::bufferUploadBytes(1)) > kMost);
    }
    RAWFRAME_EXPECT(particles_gpu::uploadBytesOf(frame, 600) == 0 && particles_gpu::uploadBytesOf(frame, 0) == 0);
}

RAWFRAME_TEST(AParticleAmongAnothersIsDrawnWhereItIs) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto framer = render::Framer::create(*kDevice);
    auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
    RAWFRAME_EXPECT(framer.has_value() && made.has_value());
    if (!framer.has_value() || !made.has_value()) {
        return;
    }
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t) {
        return nullptr;
    };
    // Red ones five and two and a half meters ahead, and a dark one between, each half
    // seen through: by their turns as they are by three emitters, one after
    // another; and not as where each emitter's go together.
    SceneFrame frame = seen(red(), 0, 4);
    particles::ParticleRecord record = frame.particles.records[0];
    record.size = 2;
    record.color[3] = 0.5F;
    const auto kAhead = [&record](float far, std::array<float, 3> color) {
        particles::ParticleRecord there = record;
        for (float& axis : there.place) {
            axis *= far / 4;
        }
        std::ranges::copy(color, there.color.begin());
        return there;
    };
    frame.particles.records = {kAhead(4, {1, 0, 0}), kAhead(2, {1, 0, 0}), kAhead(3, {0.05F, 0, 0})};
    const particles::EmitterDraw kOne = frame.particles.emitters[0];
    const auto kDrawn = [&](std::vector<particles::EmitterDraw> emitters, std::vector<particles::Turn> order) {
        SceneFrame given = frame;
        given.particles.emitters = std::move(emitters);
        given.particles.order = std::move(order);
        const auto kPixels =
            litWith(**framer, **made, given, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn);
        return kPixels.has_value() ? at(*kPixels, 32, 32) : decltype(at(*kPixels, 32, 32)){};
    };
    const auto kOf = [&kOne](std::uint32_t first, std::uint32_t count) {
        particles::EmitterDraw some = kOne;
        some.first = first;
        some.count = count;
        return some;
    };
    const auto kApart = kDrawn({kOf(0, 1), kOf(2, 1), kOf(1, 1)}, {});
    const auto kTogether = kDrawn({kOf(0, 2), kOf(2, 1)}, {});
    const auto kInTurn =
        kDrawn({kOf(0, 2), kOf(2, 1)},
               {{.record = 0, .emitter = 0}, {.record = 2, .emitter = 1}, {.record = 1, .emitter = 0}});
    std::printf("in turn %d, apart %d, together %d\n", kInTurn[0], kApart[0], kTogether[0]);
    RAWFRAME_EXPECT(kInTurn == kApart && std::abs(kTogether[0] - kApart[0]) > 20);
}

RAWFRAME_TEST(ViewsFullOfParticlesFitOneFramesUploads) {
    // Four players' views and the scene's own, each full of particles, more
    // than twice what a frame uploads of them: every frame is made, with as many
    // as it may upload, and as many in each view.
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
    std::vector<std::unique_ptr<render_scene_gpu::TextureView>> views;
    std::vector<render::FrameRecorder*> recorders;
    for (int at = 0; at < 4; ++at) {
        auto made = render_scene_gpu::TextureView::create(*kDevice, **scene, 0, 16, 16);
        RAWFRAME_EXPECT(made.has_value());
        if (!made.has_value()) {
            return;
        }
        views.push_back(std::move(*made));
        recorders.push_back(views.back().get());
    }
    recorders.push_back(scene->get());
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    constexpr std::uint32_t kFull = 65536;
    SceneFrame full = seen(red(), 0, 0.001F);
    full.particles.records.resize(kFull, full.particles.records[0]);
    full.particles.emitters[0].count = kFull;
    const auto kDrawnOf = [&] {
        std::vector<std::uint64_t> each = {(**scene).statistics().particlesDrawn};
        for (const auto& kView : views) {
            each.push_back(kView->statistics().particlesDrawn);
        }
        return each;
    };
    const auto kDrawn = [&] {
        const std::vector<std::uint64_t> kEach = kDrawnOf();
        return std::accumulate(kEach.begin(), kEach.end(), std::uint64_t{0});
    };
    const auto kLeftOut = [&] {
        std::uint64_t all = (**scene).statistics().particlesLeftOut;
        for (const auto& kView : views) {
            all += kView->statistics().particlesLeftOut;
        }
        return all;
    };
    const auto kDraw = [&] {
        for (const auto& kView : views) {
            kView->prepare(&full, kMeshes, {}, {}, render_scene_gpu::Placement{});
        }
        (**scene).prepare(&full, kMeshes);
        const auto kMade = (*framer)->make(recorders, {.width = kSide, .height = kSide, .readBack = true});
        RAWFRAME_EXPECT(kMade.has_value() && (*framer)->finish(kFrameWait).has_value());
        return kMade.has_value();
    };
    // Until their pipelines are made, which may be halfway through a frame.
    for (int attempt = 0; attempt < 1000 && kDrawn() == 0; ++attempt) {
        if (!kDraw()) {
            return;
        }
    }
    const std::uint64_t kEarlier = kDrawn();
    const std::uint64_t kLeftEarlier = kLeftOut();
    const std::vector<std::uint64_t> kEachEarlier = kDrawnOf();
    static_cast<void>(kDraw());
    // Half of the frame, over them all, less the some hundred kilobytes of
    // what else they write anew.
    const std::uint64_t kMost = render::kFrameUploadBytes / 2 / sizeof(particles::ParticleRecord);
    const std::uint64_t kNow = kDrawn() - kEarlier;
    const std::uint64_t kLeft = kLeftOut() - kLeftEarlier;
    const std::vector<std::uint64_t> kEachNow = kDrawnOf();
    for (std::size_t at = 0; at < kEachNow.size(); ++at) {
        RAWFRAME_EXPECT(kEachNow[at] - kEachEarlier[at] == kNow / kEachNow.size());
    }
    constexpr std::uint64_t kBeside = 8192;
    std::printf("particles drawn by five full views: %d of %d\n", static_cast<int>(kNow), static_cast<int>(kMost));
    RAWFRAME_EXPECT(kNow > kMost - kBeside && kNow <= kMost && kNow + kLeft == std::uint64_t{5} * kFull);
    // Twelve lit materials in each view, all through one another: some
    // thousands of draws a view if every one kept its place. Each view has a
    // fifth of a frame's, as a player gives it, and all five fit.
    SceneFrame many = seen(red(), 0, 1);
    constexpr std::uint32_t kKinds = 12;
    constexpr std::uint32_t kEach = 200;
    many.materials.resize(kKinds, many.materials[0]);
    many.textures.resize(kKinds, many.textures[0]);
    many.particles.records.resize(std::size_t{kKinds} * kEach, many.particles.records[0]);
    const particles::EmitterDraw kOne = many.particles.emitters[0];
    many.particles.emitters.clear();
    for (std::uint32_t kind = 0; kind < kKinds; ++kind) {
        particles::EmitterDraw some = kOne;
        some.material = kind;
        some.first = kind * kEach;
        some.count = kEach;
        some.lit = true;
        some.sun = {.middle = many.particles.records[0].place, .width = 4};
        many.particles.emitters.push_back(some);
    }
    for (std::uint32_t at = 0; at < kKinds * kEach; ++at) {
        many.particles.order.push_back({.record = ((at % kKinds) * kEach) + (at / kKinds),
                                        .emitter = at % kKinds,
                                        .ahead = 10 - (static_cast<float>(at) / 1000)});
    }
    const std::vector<particles::Drawn> kAlike = [] {
        std::vector<particles::Drawn> made;
        for (std::uint32_t kind = 0; kind < kKinds; ++kind) {
            made.push_back({.picture = kind, .draws = 4});
        }
        return made;
    }();
    static_cast<void>(particles::joinTurns(many.particles.order, kAlike, particles::Limits{}.maximumDraws / 5));
    const std::uint32_t kPlain = (*framer)->statistics().mostUsed.commandBytes;
    const std::uint64_t kLit = kDrawn();
    full = many;
    for (int attempt = 0; attempt < 1000 && kDrawn() < kLit + (std::uint64_t{5} * kKinds * kEach); ++attempt) {
        if (!kDraw()) {
            return;
        }
    }
    static_cast<void>(kDraw());
    const std::uint32_t kMany = (*framer)->statistics().mostUsed.commandBytes;
    std::printf("commands of five views: %u bytes, with twelve materials through one another %u\n", kPlain, kMany);
    // Six draws to a chunk of four kilobytes, and one more for each view's six passes.
    RAWFRAME_EXPECT(kMany > kPlain && kMany - kPlain < (1024 / 6 + 5 * 6) * 4096);
    full = seen(red(), 0, 0.001F);
    full.particles.records.resize(kFull, full.particles.records[0]);
    full.particles.emitters[0].count = kFull;
    // A view alone draws all of its own.
    const std::uint64_t kBefore = (**scene).statistics().particlesDrawn;
    static_cast<void>(litWith(**framer, **scene, full, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn));
    RAWFRAME_EXPECT((**scene).statistics().particlesDrawn - kBefore == kFull);
}

RAWFRAME_TEST(ParticlesFitBesideAViewThatLoads) {
    // A texture's view, drawn first, loads all it may of a picture larger
    // than a frame uploads, in the very frame that fills the scene with
    // particles where the one before had none: the frame is made, with all of
    // them, for the picture can wait and they cannot.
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
    auto view = render_scene_gpu::TextureView::create(*kDevice, **scene, 0, 16, 16);
    RAWFRAME_EXPECT(view.has_value());
    if (!view.has_value()) {
        return;
    }
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    const auto kPicture = largePicture();
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        return id == 0xa1 ? kPicture : nullptr;
    };
    SceneFrame full = seen(red(), 0, 0.001F);
    full.particles.records.resize(65536, full.particles.records[0]);
    full.particles.emitters[0].count = 65536;
    SceneFrame loads = empty(red());
    loads.draws = {box(3, 0.5F, {1, 1, 1, 1})};
    loads.textures[0].base.id = 0xa1;
    // The particles' pipeline made, then a frame with none.
    RAWFRAME_EXPECT(
        litWith(**framer, **scene, full, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn).has_value());
    const SceneFrame kNone = empty(red());
    RAWFRAME_EXPECT(drawn(**framer, **scene, kNone, kMeshes).has_value());
    const std::array<render::FrameRecorder*, 2> kRecorders = {view->get(), scene->get()};
    const std::uint64_t kBefore = (**scene).statistics().particlesDrawn;
    (*view)->prepare(&loads, kMeshes, kTextures, {}, render_scene_gpu::Placement{});
    (**scene).prepare(&full, kMeshes);
    const auto kMade = (*framer)->make(kRecorders, {.width = kSide, .height = kSide, .readBack = true});
    RAWFRAME_EXPECT(kMade.has_value() && (*framer)->finish(kFrameWait).has_value());
    const std::uint64_t kDrawn = (**scene).statistics().particlesDrawn - kBefore;
    std::printf("beside a view that loads: %d particles\n", static_cast<int>(kDrawn));
    RAWFRAME_EXPECT(kDrawn == full.particles.records.size());
}

RAWFRAME_TEST(ParticlesFitBesideAsManyCastersAsAViewHas) {
    // Two thousand models and all the casters four cascades have, joints, a
    // picture larger than a frame uploads, and the first frame that is full
    // of particles, all in one view: the frame is made.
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
    const auto kPicture = largePicture();
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        return id == 0xa1 ? kPicture : nullptr;
    };
    SceneFrame crowd = seen(red(), 0, 0.001F);
    crowd.materials.push_back(red());
    crowd.textures.push_back(render_scene::SceneTextures{});
    crowd.draws.assign(2000, box(30, 0.1F, {1, 1, 1, 1}));
    constexpr std::uint32_t kCasters = 4096;
    crowd.shadows.casters.assign(std::size_t{kCasters} * crowd.shadows.count, box(30, 0.1F, {1, 1, 1, 1}));
    for (std::uint32_t at = 0; at < crowd.shadows.count; ++at) {
        crowd.shadows.cascades[at].firstCaster = at * kCasters;
        crowd.shadows.cascades[at].casterCount = kCasters;
    }
    // The particles' pipeline made, then a frame with no more than a box.
    RAWFRAME_EXPECT(
        litWith(
            **framer, **scene, seen(red(), 0, 0.001F), kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn)
            .has_value());
    SceneFrame quiet = empty(red());
    quiet.draws = {box(30, 0.1F, {1, 1, 1, 1})};
    RAWFRAME_EXPECT(drawn(**framer, **scene, quiet, kMeshes).has_value());
    crowd.particles.records.resize(65536, crowd.particles.records[0]);
    crowd.particles.emitters[0].count = 65536;
    crowd.textures[1].base.id = 0xa1;
    for (render_scene::SceneDraw& each : crowd.draws) {
        each.material = 1;
    }
    const std::uint64_t kBefore = (**scene).statistics().particlesDrawn;
    const std::array<render::FrameRecorder*, 1> kRecorders = {scene->get()};
    (**scene).prepare(&crowd, kMeshes, kTextures);
    const auto kMade = (*framer)->make(kRecorders, {.width = kSide, .height = kSide, .readBack = true});
    RAWFRAME_EXPECT(kMade.has_value() && (*framer)->finish(kFrameWait).has_value());
    const std::uint64_t kDrawn = (**scene).statistics().particlesDrawn - kBefore;
    std::printf("beside %u casters: %d particles\n", kCasters * 4, static_cast<int>(kDrawn));
    RAWFRAME_EXPECT(crowd.shadows.count == 4 && kDrawn == 65536);
}

RAWFRAME_TEST(ARibbonIsDrawnAcrossItsPoints) {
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
    const auto kSky = drawn(**framer, **made, empty(red()), kMeshes);
    // Across the view five meters ahead, bending down at its right, red
    // and a meter wide: three pixels either side of its line, joined where
    // it bends.
    SceneFrame crossing = empty(red());
    crossing.particles.ribbonPoints = {
        {.place = {-3, 0, -5}, .width = 1}, {.place = {0, 0, -5}, .width = 1}, {.place = {3, -1, -5}, .width = 1}};
    crossing.particles.ribbons = {{.material = 0, .first = 0, .count = 3}};
    const auto kCrossed =
        litWith(**framer, **made, crossing, kMeshes, &render_scene_gpu::RendererStatistics::ribbonsDrawn);
    RAWFRAME_EXPECT(kSky.has_value() && kCrossed.has_value());
    if (kSky.has_value() && kCrossed.has_value()) {
        const auto kMiddle = at(*kCrossed, 32, 31);
        std::printf("ribbon: middle %d %d %d, left %d, above %d, right below %d\n",
                    kMiddle[0],
                    kMiddle[1],
                    kMiddle[2],
                    at(*kCrossed, 16, 31)[0],
                    at(*kCrossed, 32, 20)[0],
                    at(*kCrossed, 40, 34)[0]);
        // Within a step of red: Metal on Apple's GPU rounds green to 1.
        RAWFRAME_EXPECT(kMiddle[0] == 255 && kMiddle[1] <= 1 && kMiddle[2] <= 1);
        RAWFRAME_EXPECT(at(*kCrossed, 16, 31)[0] == 255 && at(*kCrossed, 40, 34)[0] == 255);
        RAWFRAME_EXPECT(at(*kCrossed, 32, 20) == at(*kSky, 32, 20));
    }
}

RAWFRAME_TEST(LightFallsOnALitParticle) {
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
    material::Material grey;
    grey.surface.baseColor = {0.5F, 0.5F, 0.5F};
    // The sun level and to the right, a dim sky, no light from the ground.
    SceneFrame frame = seen(render_scene::sceneBlobOf(material::blobOf(grey)), 0, 3);
    frame.shadows.count = 0;
    frame.lights.toSun = {1, 0, 0};
    frame.lights.sun = {60000, 60000, 60000};
    frame.lights.sky = {4000, 4000, 4000};
    frame.lights.ground = {0, 0, 0};
    frame.particles.emitters[0].lit = true;
    // Its middle's red, or minus one.
    const auto kShown = [&](const SceneFrame& given) {
        const auto kPixels =
            litWith(**framer, **made, given, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn);
        return kPixels.has_value() ? at(*kPixels, 32, 32)[0] : -1;
    };
    // At its body's side toward the sun, its middle, and the side away; and
    // on the last with others between it and the sun, beside where the eye
    // looks, dimmer and not black.
    const auto kFacing = [&](std::int8_t across, std::size_t before) {
        SceneFrame given = frame;
        given.particles.records.resize(1);
        given.particles.records[0].body = {across, 0, 0, 0};
        for (std::size_t each = 1; each <= before; ++each) {
            particles::ParticleRecord other = given.particles.records[0];
            other.place[0] += 3 * static_cast<float>(each);
            given.particles.records.push_back(other);
        }
        given.particles.emitters[0].count = static_cast<std::uint32_t>(1 + before);
        return kShown(given);
    };
    const int kToward = kFacing(100, 0);
    const int kBetween = kFacing(0, 0);
    const int kAway = kFacing(-100, 0);
    const int kBuried = kFacing(-100, 3);
    // The same where those others do not reach the view, and lie apart.
    SceneFrame apart = frame;
    apart.particles.records.resize(1);
    apart.particles.records[0].body = {-100, 0, 0, 0};
    for (std::size_t each = 1; each <= 3; ++each) {
        particles::ParticleRecord other = apart.particles.records[0];
        other.place[0] += 3 * static_cast<float>(each);
        apart.particles.records.push_back(other);
    }
    apart.particles.unseen = apart.particles.emitters;
    apart.particles.unseen[0].first = 1;
    apart.particles.unseen[0].count = 3;
    const int kByUnseen = kShown(apart);
    std::printf("lit: toward the sun %d, between %d, away %d, buried %d\n", kToward, kBetween, kAway, kBuried);
    RAWFRAME_EXPECT(kToward > kBetween + 5 && kBetween > kAway + 10 && kAway > kBuried && kBuried > 0);
    RAWFRAME_EXPECT(kByUnseen == kBuried);
    // Beside one far above, the map toward the sun has texels of some meters:
    // still the light goes smoothly over a thick body, also where a texel that
    // holds some of it has an empty one beside it.
    SceneFrame coarse = frame;
    coarse.lights.toSun = {0, 0.4F, -0.9165F};
    coarse.lights.sun = {30000, 30000, 30000};
    coarse.lights.sky = {0, 0, 0};
    particles::ParticleRecord wide = coarse.particles.records[0];
    wide.size = 6;
    coarse.particles.records.assign(9, wide);
    coarse.particles.records[8].place[1] += 400;
    coarse.particles.emitters[0].count = 9;
    const auto kFace = litWith(**framer, **made, coarse, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn);
    RAWFRAME_EXPECT(kFace.has_value());
    if (kFace.has_value()) {
        int most = 0;
        for (int row = 18; row < 40; ++row) {
            most = std::max(most, std::abs(at(*kFace, 32, row)[0] - at(*kFace, 32, row + 1)[0]));
        }
        std::printf("down its face the light goes by %d at the most\n", most);
        RAWFRAME_EXPECT(at(*kFace, 32, 32)[0] > 0 && most < 15);
    }
    // Under a sky of one color it has that color's hue, and most of its
    // light however deep it stands. Sixteen in one place, since most of the
    // light comes through a single one, and a bright sky: what the depth takes
    // is then many steps of the picture's 255.
    const auto kUnder = [&](std::uint16_t deep) {
        SceneFrame given = frame;
        given.lights.sun = {0, 0, 0};
        given.lights.sky = {0, 0, 50000};
        given.lights.ground = {0, 0, 50000};
        given.particles.records[0].cover = {deep, deep};
        given.particles.records.resize(1);
        given.particles.records.resize(16, given.particles.records[0]);
        given.particles.emitters[0].count = 16;
        const auto kPixels =
            litWith(**framer, **made, given, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn);
        return kPixels.has_value() ? at(*kPixels, 32, 32) : std::array<int, 3>{-1, -1, -1};
    };
    const auto kHue = kUnder(0);
    const auto kDeepHue = kUnder(0x4800);
    std::printf(
        "under a blue sky %d %d %d, deep %d %d %d\n", kHue[0], kHue[1], kHue[2], kDeepHue[0], kDeepHue[1], kDeepHue[2]);
    RAWFRAME_EXPECT(kHue[2] > 60 && kHue[0] < 3 && kHue[1] < 3);
    RAWFRAME_EXPECT(kDeepHue[2] + 4 < kHue[2] && kDeepHue[2] * 5 > kHue[2] * 4);
    // In a room of its own light, in place of the sky's: red from the right
    // and green from above, in the World's axes though the room is turned a
    // quarter about the eye's way; half of it where the room's side ends a
    // twentieth of its size before the particle. Many deep, since one alone
    // shows what is behind it.
    const auto kRoom = cubeOf({{{0, 1, 0}, {0, 0, 0}, {0, 0, 0}, {1, 0, 0}, {0, 0, 0}, {0, 0, 0}}});
    // One a warm light shines into from one side, all other walls dull red.
    const auto kWarm =
        cubeOf({{{1, 0.6F, 0.3F}, {0.06F, 0, 0}, {0.06F, 0, 0}, {0.06F, 0, 0}, {0.06F, 0, 0}, {0.06F, 0, 0}}});
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        return id == 0xc0be ? kRoom : id == 0xc0bf ? kWarm : nullptr;
    };
    const auto kIndoors = [&](std::array<std::int8_t, 4> body, float shift, bool closets = false, bool warm = false) {
        SceneFrame given = frame;
        given.lights.sun = {0, 0, 0};
        given.lights.sky = {0, 0, 20000};
        given.lights.ground = {0, 0, 20000};
        given.particles.records[0].body = body;
        given.particles.records.resize(1);
        given.particles.records.resize(16, given.particles.records[0]);
        given.particles.emitters[0].count = 16;
        const std::array<float, 3> kPlace = given.particles.records[0].place;
        given.probes = {{.position = {kPlace[0] + shift, kPlace[1], kPlace[2]},
                         .turn = {0, 0, 0.70710678F, 0.70710678F},
                         .half = {10, 10, 10},
                         .environment = warm ? 0xc0bfU : 0xc0beU,
                         .intensity = 20000}};
        // Two closets in it, one on either side of the particle, that each
        // hold a twentieth of it.
        for (const float kAside : {-1.095F, 1.095F}) {
            if (closets) {
                given.probes.insert(given.probes.begin(), given.probes.back());
                given.probes.front().position[0] = kPlace[0] + kAside;
                given.probes.front().half = {1, 1, 1};
            }
        }
        const auto kPixels =
            litWith(**framer, **made, given, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn, kTextures);
        return kPixels.has_value() ? at(*kPixels, 32, 32) : std::array<int, 3>{-1, -1, -1};
    };
    const auto kRight = kIndoors({100, 0, 0, 0}, 0);
    const auto kAbove = kIndoors({0, 100, 0, 0}, 0);
    const auto kEdge = kIndoors({0, 100, 0, 0}, 10.5F);
    const auto kClosets = kIndoors({0, 100, 0, 0}, 0, true);
    std::printf("indoors %d %d %d, %d %d %d, at the side %d %d %d, between closets %d %d %d\n",
                kRight[0],
                kRight[1],
                kRight[2],
                kAbove[0],
                kAbove[1],
                kAbove[2],
                kEdge[0],
                kEdge[1],
                kEdge[2],
                kClosets[0],
                kClosets[1],
                kClosets[2]);
    RAWFRAME_EXPECT(kRight[0] > kRight[1] + 10 && kAbove[1] > kAbove[0] + 5);
    RAWFRAME_EXPECT(kEdge[2] > kAbove[2] + 10 && kEdge[1] > 0);
    RAWFRAME_EXPECT(std::abs(kClosets[1] - kAbove[1]) < 3 && std::abs(kClosets[2] - kAbove[2]) < 3);
    // Away from the warm light it is dim, and of its hue: not red alone.
    for (const std::array<std::int8_t, 4>& kBody :
         {std::array<std::int8_t, 4>{100, 0, 0, 0}, {-100, 0, 0, 0}, {0, 100, 0, 0}, {0, -100, 0, 0}}) {
        const auto kLit = kIndoors(kBody, 0, false, true);
        std::printf("by a warm light %d %d %d\n", kLit[0], kLit[1], kLit[2]);
        RAWFRAME_EXPECT(kLit[0] > 0 && kLit[1] * 4 > kLit[0]);
    }
    // In a wall's shadow, darker, and as bright as before past where the
    // shadows go.
    frame.lights = looking().lights;
    frame.shadows = looking().shadows;
    RAWFRAME_EXPECT(frame.shadows.count == 4);
    render_scene::SceneDraw wall = box(5, 1, {1, 1, 1, 1});
    // Toward the sun from the particle, out of the eye's sight of it.
    for (std::size_t axis = 0; axis < 3; ++axis) {
        wall.model[12 + axis] += frame.lights.toSun[axis] * 4;
    }
    const int kOpen = kShown(frame);
    frame.shadows.casters = {wall};
    for (std::size_t at = 0; at < frame.shadows.count; ++at) {
        frame.shadows.cascades[at].firstCaster = 0;
        frame.shadows.cascades[at].casterCount = 1;
    }
    const int kShaded = kShown(frame);
    // A small one that is in the shadow whole, but part of a body ten times as
    // wide as itself, which lies mostly in the open: it loses little, and does
    // not show as a dark disc.
    frame.particles.records[0].size = 0.5F;
    frame.particles.records[0].body = {0, 0, 0, 127};
    const int kSmall = kShown(frame);
    frame.particles.records[0].body = {0, 0, 0, 6};
    const int kOfAWideOne = kShown(frame);
    std::printf(
        "in the open %d, in a shadow %d, a small one %d, one of a wide body %d\n", kOpen, kShaded, kSmall, kOfAWideOne);
    RAWFRAME_EXPECT(kOpen > kShaded + 3 && kShaded > 0);
    RAWFRAME_EXPECT(kOfAWideOne - kSmall > (kOpen - kSmall) / 2);
    // Low over the ground it loses nothing to the shadow within the ground.
    SceneFrame open = frame;
    open.shadows.casters.clear();
    for (render_scene::ShadowCascade& cascade : open.shadows.cascades) {
        cascade.casterCount = 0;
    }
    const int kInTheOpen = kShown(open);
    render_scene::SceneDraw ground = box(5, 40, {1, 1, 1, 1});
    ground.model[13] -= 40.5F;
    frame.shadows.casters = {ground};
    const int kOverGround = kShown(frame);
    std::printf("one of a wide body in the open %d, low over the ground %d\n", kInTheOpen, kOverGround);
    RAWFRAME_EXPECT(std::abs(kInTheOpen - kOverGround) < 3);
}

RAWFRAME_TEST(OnlySmokeGoesByHowThickItIs) {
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
    // The light in the picture's middle, green and blue, of 1000.
    const auto kSeen = [&](const SceneFrame& given, bool any) {
        const auto kPixels =
            any ? litWith(**framer, **made, given, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn)
                : drawn(**framer, **made, given, kMeshes);
        const auto kThere = kPixels.has_value() ? at(*kPixels, 32, 32) : std::array<int, 3>{0, 0, 0};
        const auto kLight = [](int shown) {
            const double kShare = shown / 255.0;
            return 1000 * (kShare <= 0.04045 ? kShare / 12.92 : std::pow((kShare + 0.055) / 1.055, 2.4));
        };
        return std::array<double, 2>{kLight(kThere[1]), kLight(kThere[2])};
    };
    material::Material black;
    black.surface.baseColor = {0, 0, 0};
    material::Material spark;
    spark.surface.geometryOpacity = 0;
    spark.surface.emissionColor = {0, 1, 0};
    spark.surface.emissionLuminance = 20000;
    const std::array<double, 2> kSky = kSeen(empty(render_scene::sceneBlobOf(material::blobOf(black))), false);
    // What of a hundred one large particle hides of the sky, and adds of the
    // spark's green, by its opacity.
    struct Kind {
        bool lit = false;
        bool surface = false;
        bool streak = false;
        bool wear = false;
        bool glows = false;
    };
    const auto kOf = [&](const material::Material& of, const Kind& kind, float opacity) {
        SceneFrame given = seen(render_scene::sceneBlobOf(material::blobOf(of)), 0, 3);
        given.particles.records[0].color[3] = opacity;
        particles::EmitterDraw& emitter = given.particles.emitters[0];
        emitter.lit = kind.lit;
        emitter.surface = kind.surface;
        emitter.glows = kind.glows;
        if (kind.streak) {
            emitter.streak = 1;
            given.particles.records[0].velocity = {2, 0, 0};
            given.particles.records[0].place[0] = 1;
            given.particles.records[0].through = 0.5F;
        }
        if (kind.wear) {
            emitter.wear = particles::WearDraw{.wear = {.from = 0.01F, .to = 0.01F}};
        }
        const std::array<double, 2> kThere = kSeen(given, true);
        return std::array<double, 2>{100 * (1 - kThere[1] / kSky[1]), (kThere[0] - kSky[0]) / 10};
    };
    // Straight by its opacity what is a picture, and dense what is smoke.
    const auto kHides = [&](const char* name, const Kind& kind) {
        const double kHidden = kOf(black, kind, 0.3F)[0];
        std::printf("%s at 0.3 hides %.0f\n", name, kHidden);
        return kHidden;
    };
    const auto kPicture = [](double hidden) {
        return hidden > 20 && hidden < 33;
    };
    RAWFRAME_EXPECT(kPicture(kHides("unlit", {})));
    RAWFRAME_EXPECT(kPicture(kHides("a leaf", {.lit = true, .surface = true})));
    RAWFRAME_EXPECT(kPicture(kHides("an unlit streak", {.streak = true})));
    RAWFRAME_EXPECT(kPicture(kHides("a lit streak", {.lit = true, .streak = true})));
    RAWFRAME_EXPECT(kHides("smoke", {.lit = true}) > 70);
    RAWFRAME_EXPECT(kHides("unlit and worn", {.wear = true}) > 60);
    RAWFRAME_EXPECT(kHides("smoke that wears", {.lit = true, .wear = true}) > 60);
    // What hides nothing shines by its share, lit or not, worn or not.
    for (const Kind& kKind : {Kind{},
                              Kind{.lit = true, .glows = true},
                              Kind{.wear = true},
                              Kind{.lit = true, .wear = true, .glows = true}}) {
        const double kWhole = kOf(spark, kKind, 0.8F)[1];
        const double kFaded = kOf(spark, kKind, 0.2F)[1];
        std::printf("a spark, lit %d, worn %d: %.1f, at a quarter %.1f\n", kKind.lit, kKind.wear, kWhole, kFaded);
        RAWFRAME_EXPECT(std::abs(kFaded * 4 - kWhole) < 0.15 * kWhole);
    }
}

RAWFRAME_TEST(ThinSteamShinesAgainstTheSunAndThickWithIt) {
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
    // Steam, or smoke that keeps half the light where one opaque particle is;
    // and a grey surface in clear air.
    material::Material white;
    white.surface.baseColor = {1, 1, 1};
    material::Material grey;
    grey.surface.baseColor = {0.5F, 0.5F, 0.5F};
    // The red of a body's middle, as many opaque particles in one place, with
    // the sun as given; and with a second body behind it, or as one with it.
    enum class Behind : std::uint8_t {
        Nothing,
        Another,
        More
    };
    const auto kShown = [&](std::size_t many,
                            std::array<float, 3> toSun,
                            Behind behind = Behind::Nothing,
                            float kept = 1,
                            bool surface = false,
                            float thickness = vfx::kUsualPuff,
                            float amount = 1) {
        SceneFrame given = seen(render_scene::sceneBlobOf(material::blobOf(surface ? grey : white)), 0, 3);
        given.shadows.count = 0;
        given.lights.toSun = toSun;
        given.lights.sun = {30000, 30000, 30000};
        given.lights.sky = {0, 0, 0};
        given.lights.ground = {0, 0, 0};
        given.particles.emitters[0].lit = true;
        given.particles.records.resize(1);
        given.particles.records[0].color = {kept, kept, kept, amount};
        given.particles.records.resize(many, given.particles.records[0]);
        given.particles.emitters[0].count = static_cast<std::uint32_t>(many);
        given.particles.emitters[0].thickness = thickness;
        if (behind != Behind::Nothing) {
            // Drawn before the nearer one.
            particles::EmitterDraw far = given.particles.emitters[0];
            far.first = static_cast<std::uint32_t>(many);
            far.count = 16;
            far.channel = behind == Behind::Another ? 1 : 0;
            particles::ParticleRecord record = given.particles.records[0];
            for (float& axis : record.place) {
                axis *= 1.5F;
            }
            given.particles.records.resize(many + 16, record);
            given.particles.emitters.insert(given.particles.emitters.begin(), far);
        }
        const auto kPixels =
            litWith(**framer, **made, given, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn);
        return kPixels.has_value() ? at(*kPixels, 32, 32)[0] : -1;
    };
    // Ahead of the eye and a little up; and behind it.
    constexpr std::array<float, 3> kAhead = {0, 0.28F, -0.96F};
    constexpr std::array<float, 3> kBack = {0, 0.28F, 0.96F};
    const int kThin = kShown(1, kAhead);
    const int kThick = kShown(16, kAhead);
    const int kThinWith = kShown(1, kBack);
    const int kThickWith = kShown(16, kBack);
    const int kApart = kShown(1, kAhead, Behind::Another);
    const int kAsOne = kShown(1, kAhead, Behind::More);
    const int kSooty = kShown(1, kBack, Behind::Nothing, 0.5F);
    const int kThickSooty = kShown(16, kBack, Behind::Nothing, 0.5F);
    const int kSurface = kShown(1, kBack, Behind::Nothing, 1, true);
    const int kThickSurface = kShown(16, kBack, Behind::Nothing, 1, true);
    std::printf("soot: thin %d, thick %d; a grey surface %d, thick %d\n", kSooty, kThickSooty, kSurface, kThickSurface);
    std::printf("against the sun: thin %d, thick %d; with it: thin %d, thick %d; before another %d, as one %d\n",
                kThin,
                kThick,
                kThinWith,
                kThickWith,
                kApart,
                kAsOne);
    RAWFRAME_EXPECT(kThin > kThick + 20 && kThickWith > kThinWith + 10 && kThinWith > 0);
    // One four times as thick is lit as four in one place are, from either side;
    // and half as much of one twice as thick is the same puff.
    const int kFour = kShown(4, kAhead);
    const int kFourWith = kShown(4, kBack);
    constexpr float kFourThick = 4 * vfx::kUsualPuff;
    const int kDense = kShown(1, kAhead, Behind::Nothing, 1, false, kFourThick);
    const int kDenseWith = kShown(1, kBack, Behind::Nothing, 1, false, kFourThick);
    const int kHalf = kShown(1, kAhead, Behind::Nothing, 1, false, 2 * kFourThick, 0.5F);
    std::printf("four puffs %d and %d, one as thick as they %d and %d, half of twice %d\n",
                kFour,
                kFourWith,
                kDense,
                kDenseWith,
                kHalf);
    RAWFRAME_EXPECT(kFour < kThin - 10 && std::abs(kDense - kFour) < 4 && std::abs(kDenseWith - kFourWith) < 4);
    RAWFRAME_EXPECT(std::abs(kHalf - kDense) < 3);
    // Soot takes the more the thicker it is: what is bright as steam is dark.
    RAWFRAME_EXPECT(kSooty < kThinWith && kThickSooty < kSooty - 3 && kThickSooty > 0);
    // What the surface looks like is no soot: many deep it is as light as one
    // gets with the sun, as steam is.
    RAWFRAME_EXPECT(kSurface < kThinWith && kThickSurface > kSurface + 10);
    RAWFRAME_EXPECT(std::abs(kApart - kThin) < 3 && kAsOne < kThin - 20);
    // Under a sky over black ground, seen from below: what of the sky comes
    // through; and with the sun behind the eye alone, `before` others there too.
    const auto kInside = [&](std::size_t many, bool fromBelow, std::size_t before, bool surface = false) {
        SceneFrame given = seen(render_scene::sceneBlobOf(material::blobOf(white)), 0, 3);
        given.shadows.count = 0;
        given.lights.toSun = kBack;
        given.lights.sun.fill(fromBelow ? 0.0F : 30000.0F);
        given.lights.sky.fill(fromBelow ? 8000.0F : 0.0F);
        given.lights.ground = {0, 0, 0};
        particles::ParticleRecord record = given.particles.records[0];
        if (fromBelow) {
            given.view = {1, 0, 0, 0, 0, 0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 1};
            record.place = {0, 5, 0};
        }
        given.particles.records.assign(many, record);
        for (std::size_t axis = 0; axis < 3; ++axis) {
            record.place.at(axis) += 10 * kBack.at(axis);
        }
        given.particles.records.resize(many + before, record);
        given.particles.emitters[0].lit = true;
        given.particles.emitters[0].surface = surface;
        given.particles.emitters[0].count = static_cast<std::uint32_t>(many + before);
        const auto kPixels =
            litWith(**framer, **made, given, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn);
        return kPixels.has_value() ? at(*kPixels, 32, 32)[0] : -1;
    };
    const int kThinBelow = kInside(1, true, 0);
    const int kThickBelow = kInside(16, true, 0);
    const int kLeafBelow = kInside(1, true, 0, true);
    const int kOutside = kInside(16, false, 0);
    const int kWithin = kInside(16, false, 3);
    const int kStone = kInside(16, false, 0, true);
    const int kStoneWithin = kInside(16, false, 3, true);
    // A stone with smoke of its effect between it and the sun, or past it: each
    // opaque particle on the way takes six tenths.
    const auto kStoneIn = [&](std::uint32_t puffs, float toward, bool inView = true) {
        SceneFrame given = seen(render_scene::sceneBlobOf(material::blobOf(white)), 0, 3);
        given.shadows.count = 0;
        given.lights.toSun = kBack;
        given.lights.sun = {30000, 30000, 30000};
        given.lights.sky = {0, 0, 0};
        given.lights.ground = {0, 0, 0};
        given.particles.emitters[0].lit = true;
        given.particles.emitters.push_back(given.particles.emitters[0]);
        given.particles.emitters[0].surface = true;
        given.particles.emitters[1].first = 1;
        given.particles.emitters[1].count = puffs;
        particles::ParticleRecord record = given.particles.records[0];
        for (std::size_t axis = 0; axis < 3; ++axis) {
            record.place.at(axis) += toward * kBack.at(axis);
        }
        given.particles.records.resize(1 + puffs, record);
        if (!inView) {
            given.particles.unseen = {given.particles.emitters[1]};
            given.particles.emitters.pop_back();
        }
        const auto kPixels =
            litWith(**framer, **made, given, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn);
        return kPixels.has_value() ? lightAt(*kPixels, 32, 32)[0] : -1;
    };
    const float kInTheOpen = kStoneIn(1, -30);
    const float kBehindOne = kStoneIn(1, 10) / kInTheOpen;
    const float kBehindTwo = kStoneIn(2, 10) / kInTheOpen;
    const float kUnderUnseen = kStoneIn(1, 10, false) / kInTheOpen;
    RAWFRAME_EXPECT(std::abs(kUnderUnseen - kBehindOne) < 0.01F);
    RAWFRAME_EXPECT(kInTheOpen > 0.1F && std::abs(kBehindOne - 0.4F) < 0.08F && std::abs(kBehindTwo - 0.16F) < 0.05F);
    // A fifth as opaque is a fifth as deep, as it is a fifth as thick.
    const auto kFaint = [&](float opacity, float thickness) {
        material::Material faint = white;
        faint.surface.geometryOpacity = opacity;
        SceneFrame given = seen(render_scene::sceneBlobOf(material::blobOf(faint)), 0, 3);
        given.shadows.count = 0;
        given.lights.toSun = kBack;
        given.lights.sun = {30000, 30000, 30000};
        given.lights.sky = {0, 0, 0};
        given.lights.ground = {0, 0, 0};
        particles::ParticleRecord record = given.particles.records[0];
        given.particles.records.assign(16, record);
        for (std::size_t axis = 0; axis < 3; ++axis) {
            record.place.at(axis) += 10 * kBack.at(axis);
        }
        given.particles.records.resize(48, record);
        given.particles.emitters[0].lit = true;
        given.particles.emitters[0].count = 48;
        given.particles.emitters[0].thickness = thickness;
        const auto kPixels =
            litWith(**framer, **made, given, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn);
        return kPixels.has_value() ? at(*kPixels, 32, 32)[0] : -1;
    };
    const int kOpaqueFifth = kFaint(1, vfx::kUsualPuff / 5);
    const int kFifthOpaque = kFaint(0.2F, vfx::kUsualPuff);
    std::printf("a fifth as thick %d, a fifth as opaque %d\n", kOpaqueFifth, kFifthOpaque);
    RAWFRAME_EXPECT(kOpaqueFifth > 5 && std::abs(kOpaqueFifth - kFifthOpaque) < 4);
    std::printf("under the sky: %d, thick %d, a leaf %d; toward the sun: %d, within %d, stones %d and %d\n",
                kThinBelow,
                kThickBelow,
                kLeafBelow,
                kOutside,
                kWithin,
                kStone,
                kStoneWithin);
    RAWFRAME_EXPECT(kThinBelow > kThickBelow + 20 && kThinBelow > kLeafBelow + 20);
    RAWFRAME_EXPECT(kWithin < kOutside - 15 && kWithin > 0 && kStoneWithin == kStone);
    // A leaf or a stone takes the sun as a box of its look does, whose face
    // is where its middle is: bright with the sun behind the eye, and in its
    // own shade against it.
    const auto kLikeABox = [&](std::array<float, 3> toSun, bool boxed, float weight = 0) {
        SceneFrame given = seen(render_scene::sceneBlobOf(material::blobOf(grey)), 0, 3);
        given.shadows.count = 0;
        given.lights.toSun = toSun;
        given.lights.sun = {15000, 15000, 15000};
        given.lights.sky = {0, 0, 0};
        given.lights.ground = {0, 0, 0};
        given.particles.emitters[0].lit = true;
        given.particles.emitters[0].surface = true;
        given.particles.emitters[0].subsurfaceWeight = weight;
        if (boxed) {
            given.particles = {};
            given.draws = {box(6, 1, {1, 1, 1, 1})};
        }
        const auto kPixels =
            boxed ? drawn(**framer, **made, given, kMeshes)
                  : litWith(**framer, **made, given, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn);
        return kPixels.has_value() ? at(*kPixels, 32, 32)[0] : -1;
    };
    const int kStoneWith = kLikeABox(kBack, false);
    const int kBoxWith = kLikeABox(kBack, true);
    const int kStoneAgainst = kLikeABox(kAhead, false);
    const int kBoxAgainst = kLikeABox(kAhead, true);
    std::printf(
        "with the sun: a stone %d, a box %d; against it %d and %d\n", kStoneWith, kBoxWith, kStoneAgainst, kBoxAgainst);
    RAWFRAME_EXPECT(kBoxWith > 60 && std::abs(kStoneWith - kBoxWith) < 15);
    RAWFRAME_EXPECT(kStoneAgainst < 5 && kBoxAgainst < 5);
    // A leaf that lets a quarter of the light through shows that quarter from
    // behind, and three from before.
    const int kLeafWith = kLikeABox(kBack, false, 0.25F);
    const int kLeafAgainst = kLikeABox(kAhead, false, 0.25F);
    std::printf("a leaf with the sun %d, against it %d\n", kLeafWith, kLeafAgainst);
    RAWFRAME_EXPECT(kLeafWith < kStoneWith && kLeafWith > kLeafAgainst + 10 && kLeafAgainst > 15);
    // Brighter than white, an orange one is brighter and as orange.
    const auto kOrange = [&](float brightness) {
        SceneFrame given = seen(render_scene::sceneBlobOf(material::blobOf(white)), 0, 3);
        given.shadows.count = 0;
        given.lights.toSun = kBack;
        given.lights.sun = {20000, 20000, 20000};
        given.lights.sky = {0, 0, 0};
        given.lights.ground = {0, 0, 0};
        given.particles.emitters[0].lit = true;
        given.particles.records[0].color = {brightness, 0.5F * brightness, 0.25F * brightness, 1};
        const auto kPixels =
            litWith(**framer, **made, given, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn);
        return kPixels.has_value() ? at(*kPixels, 32, 32) : std::array<int, 3>{-1, -1, -1};
    };
    const auto kPlain = kOrange(1);
    const auto kBright = kOrange(3);
    std::printf("orange %d %d %d, three times as bright %d %d %d\n",
                kPlain[0],
                kPlain[1],
                kPlain[2],
                kBright[0],
                kBright[1],
                kBright[2]);
    RAWFRAME_EXPECT(kPlain[2] > 0 && kBright[0] > kPlain[0] + 20);
    RAWFRAME_EXPECT(kBright[0] > kBright[1] + 15 && kBright[1] > kBright[2] + 8);
}

RAWFRAME_TEST(TheFirstLitParticleHoldsNoOtherBack) {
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
    // An unlit one is drawn; then a lit one beside it, whose pipeline may
    // still be being made: the unlit one is in that very picture, and the lit
    // one comes.
    SceneFrame frame = seen(red(), 0, 1);
    static_cast<void>(litWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn));
    particles::EmitterDraw lit = frame.particles.emitters[0];
    lit.lit = true;
    frame.particles.emitters.push_back(lit);
    const auto kDrawn = [&] {
        const std::uint64_t kBefore = (**made).statistics().emittersDrawn;
        static_cast<void>(drawn(**framer, **made, frame, kMeshes));
        return (**made).statistics().emittersDrawn - kBefore;
    };
    RAWFRAME_EXPECT(kDrawn() >= 1);
    for (int attempt = 0; attempt < 1000 && !(**made).settled(); ++attempt) {
        static_cast<void>(kDrawn());
    }
    RAWFRAME_EXPECT(kDrawn() == 2);
}

RAWFRAME_TEST(ALitParticlesNormalTextureTurnsWithIt) {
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
    // A texture that leans to the right everywhere.
    texture::Texture leaning{.format = texture::Format::Rgba8};
    leaning.levels.push_back(
        {.width = 1, .height = 1, .bytes = {std::byte{230}, std::byte{128}, std::byte{204}, std::byte{255}}});
    const auto kLeaning = std::make_shared<const texture::Texture>(std::move(leaning));
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        return id == 0xb1 ? kLeaning : nullptr;
    };
    material::Material grey;
    grey.surface.baseColor = {0.5F, 0.5F, 0.5F};
    grey.textures.normal.id = 0xb1;
    // The sun level and to the right.
    SceneFrame frame = seen(render_scene::sceneBlobOf(material::blobOf(grey)), 0, 3);
    frame.textures = {render_scene::SceneTextures{}};
    frame.textures[0].normal.id = 0xb1;
    frame.shadows.count = 0;
    frame.lights.toSun = {1, 0, 0};
    frame.lights.sun = {60000, 60000, 60000};
    frame.lights.sky = {4000, 4000, 4000};
    frame.particles.emitters[0].lit = true;
    // Alone, it is larger than what its body is from its middle to its edge.
    frame.particles.records[0].body = {0, 0, 0, 91};
    // At an angle, as a half float; its middle, or halfway to its rim.
    const auto kShown = [&](std::uint16_t angle, std::uint32_t across = 32) {
        frame.particles.records[0].angle = angle;
        for (int attempt = 0; attempt < 1000 && !(**made).settled(); ++attempt) {
            static_cast<void>(drawn(**framer, **made, frame, kMeshes, kTextures));
        }
        const auto kPixels = drawn(**framer, **made, frame, kMeshes, kTextures);
        return kPixels.has_value() ? at(*kPixels, across, 32)[0] : -1;
    };
    static_cast<void>(
        litWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn, kTextures));
    const int kToward = kShown(0);
    const int kUp = kShown(0x3E48);
    const int kAway = kShown(0x4248);
    std::printf("leaning toward the sun %d, up %d, away %d\n", kToward, kUp, kAway);
    RAWFRAME_EXPECT(kToward > kUp + 5 && kUp > kAway + 3 && kAway > 0);
    // Its folds show there as they do in its middle.
    const int kOutToward = kShown(0, 37);
    const int kOutAway = kShown(0x4248, 37);
    std::printf("halfway to its rim, toward the sun %d, away %d\n", kOutToward, kOutAway);
    RAWFRAME_EXPECT((kOutToward - kOutAway) * 5 > (kToward - kAway) * 4);
    // Many in one place are a thick body, whose light knows no crease.
    const std::vector<particles::ParticleRecord> kDeep(16, frame.particles.records[0]);
    const auto kDeepAt = [&](std::uint16_t angle) {
        frame.particles.records = kDeep;
        for (particles::ParticleRecord& record : frame.particles.records) {
            record.angle = angle;
        }
        frame.particles.emitters[0].count = static_cast<std::uint32_t>(kDeep.size());
        const auto kPixels = drawn(**framer, **made, frame, kMeshes, kTextures);
        return kPixels.has_value() ? at(*kPixels, 32, 32)[0] : -1;
    };
    const int kDeepToward = kDeepAt(0);
    const int kDeepAway = kDeepAt(0x4248);
    std::printf("sixteen deep, leaning toward the sun %d, away %d\n", kDeepToward, kDeepAway);
    RAWFRAME_EXPECT(kDeepAway > 0 && std::abs(kDeepToward - kDeepAway) < 3);
    // Stones and leaves are lit as if each were alone: as deep one keeps its
    // creases, and its particle's color.
    frame.particles.emitters[0].surface = true;
    const int kStoneToward = kDeepAt(0);
    const int kStoneAway = kDeepAt(0x4248);
    frame.particles.records.resize(1);
    frame.particles.emitters[0].count = 1;
    const int kLoneToward = kShown(0);
    const int kLoneAway = kShown(0x4248);
    const auto kLeaf = [&](std::size_t many) {
        frame.particles.records.assign(many, kDeep[0]);
        for (particles::ParticleRecord& record : frame.particles.records) {
            record.color = {0.4F, 0.8F, 0.2F, 1};
        }
        frame.particles.emitters[0].count = static_cast<std::uint32_t>(many);
        const auto kPixels = drawn(**framer, **made, frame, kMeshes, kTextures);
        return kPixels.has_value() ? at(*kPixels, 32, 32) : std::array<int, 3>{-1, -1, -1};
    };
    const auto kOne = kLeaf(1);
    const auto kMany = kLeaf(16);
    std::printf("a stone %d and %d, as deep %d and %d; a leaf %d %d %d, as deep %d %d %d\n",
                kLoneToward,
                kLoneAway,
                kStoneToward,
                kStoneAway,
                kOne[0],
                kOne[1],
                kOne[2],
                kMany[0],
                kMany[1],
                kMany[2]);
    RAWFRAME_EXPECT(kLoneToward > kLoneAway + 5);
    RAWFRAME_EXPECT(std::abs(kStoneToward - kLoneToward) < 3 && std::abs(kStoneAway - kLoneAway) < 3);
    RAWFRAME_EXPECT(kOne[1] > kOne[0] + 10 && kOne[0] > kOne[2] + 10);
    for (std::size_t channel = 0; channel < 3; ++channel) {
        RAWFRAME_EXPECT(std::abs(kMany.at(channel) - kOne.at(channel)) < 4);
    }
}

RAWFRAME_TEST(AWornParticleTearsUntilItIsGone) {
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
    SceneFrame frame = seen(red(), 0, 8);
    const auto kEmpty = drawn(**framer, **made, empty(red()), kMeshes);
    RAWFRAME_EXPECT(kEmpty.has_value());
    if (!kEmpty.has_value()) {
        return;
    }
    // The pixels it covers, told from the view without it, and those covered
    // on the one side of its middle and not as far on the other.
    const auto kSeen = [&](float through) {
        frame.particles.records[0].through = through;
        const auto kPixels = drawn(**framer, **made, frame, kMeshes);
        std::pair<int, int> counted{};
        const auto kCovers = [&](std::uint32_t x, std::uint32_t y) {
            const auto kHere = at(*kPixels, x, y);
            const auto kBehind = at(*kEmpty, x, y);
            return std::abs(int{kHere[0]} - int{kBehind[0]}) > 30 || std::abs(int{kHere[1]} - int{kBehind[1]}) > 30;
        };
        for (std::uint32_t y = 0; kPixels.has_value() && y < 64; ++y) {
            for (std::uint32_t x = 0; x < 32; ++x) {
                const bool kLeft = kCovers(x, y);
                const bool kRight = kCovers(63 - x, y);
                counted.first += (kLeft ? 1 : 0) + (kRight ? 1 : 0);
                counted.second += kLeft != kRight ? 1 : 0;
            }
        }
        return counted;
    };
    static_cast<void>(litWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn));
    const auto kWhole = kSeen(0.5F);
    frame.particles.emitters[0].wear =
        particles::WearDraw{.wear = {.from = 0, .to = 1, .after = 0, .scale = 1}, .across = 4};
    // Its noise is made for the first that asks, and the picture is not
    // finished before.
    static_cast<void>(drawn(**framer, **made, frame, kMeshes));
    for (int attempt = 0; attempt < 1000 && !(**made).settled(); ++attempt) {
        static_cast<void>(drawn(**framer, **made, frame, kMeshes));
    }
    const auto kWorn = kSeen(0.5F);
    const auto kGone = kSeen(1);
    // Hardly worn, a thick one hides nearly all of what is behind it halfway to
    // its rim, for its edge is a narrow one; a thin one does not.
    frame.particles.records[0].through = 0.05F;
    const auto kHalfway = [&](float thickness) {
        frame.particles.emitters[0].thickness = thickness;
        const auto kPixels = drawn(**framer, **made, frame, kMeshes);
        return kPixels.has_value() ? std::abs(at(*kPixels, 45, 32)[1] - at(*kEmpty, 45, 32)[1]) : -1;
    };
    const int kThick = kHalfway(12);
    const int kThin = kHalfway(1);
    std::printf("halfway to its rim, a thick one hides %d, a thin one %d\n", kThick, kThin);
    RAWFRAME_EXPECT(kThin > 0 && kThick > kThin + 20);
    // Half worn it is a smaller puff and not a flatter one: more of it hides
    // most of what is behind it than a part.
    frame.particles.emitters[0].thickness = 12;
    const auto kFull = drawn(**framer, **made, frame, kMeshes);
    frame.particles.records[0].through = 0.4F;
    const auto kHalfWorn = drawn(**framer, **made, frame, kMeshes);
    int firm = 0;
    int soft = 0;
    for (std::uint32_t pixel = 0; kFull.has_value() && kHalfWorn.has_value() && pixel < 64 * 64; ++pixel) {
        const std::uint32_t kX = pixel % 64;
        const std::uint32_t kY = pixel / 64;
        const float kHides = static_cast<float>(at(*kHalfWorn, kX, kY)[1] - at(*kEmpty, kX, kY)[1]) /
                             static_cast<float>(at(*kFull, 32, 32)[1] - at(*kEmpty, 32, 32)[1]);
        firm += kHides >= 0.8F ? 1 : 0;
        soft += kHides > 0.2F && kHides < 0.8F ? 1 : 0;
    }
    std::printf("half worn, %d pixels hide most of what is behind, %d some of it\n", firm, soft);
    RAWFRAME_EXPECT(firm > soft);
    std::printf("whole %d uneven %d, worn %d uneven %d, gone %d\n",
                kWhole.first,
                kWhole.second,
                kWorn.first,
                kWorn.second,
                kGone.first);
    RAWFRAME_EXPECT(kWhole.first > 100 && kWhole.second == 0);
    RAWFRAME_EXPECT(kWorn.first > 20 && kWorn.first < kWhole.first && kWorn.second > 20);
    RAWFRAME_EXPECT(kGone.first == 0);
}

RAWFRAME_TEST(ALineIsDrawnInItsOwnColor) {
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
    // A line across the view five meters ahead, green, on the
    // material after the frame's one, which the renderer makes: its color
    // stands as it is.
    SceneFrame lined = empty(red());
    lined.particles.ribbonPoints = {{.place = {-3, 0, -5}, .width = 0.5F, .color = {0, 1, 0, 1}},
                                    {.place = {3, 0, -5}, .width = 0.5F, .color = {0, 1, 0, 1}, .along = 1}};
    lined.particles.ribbons = {{.material = 1, .first = 0, .count = 2}};
    const auto kLined = litWith(**framer, **made, lined, kMeshes, &render_scene_gpu::RendererStatistics::ribbonsDrawn);
    RAWFRAME_EXPECT(kLined.has_value());
    if (kLined.has_value()) {
        const auto kMiddle = at(*kLined, 32, 31);
        std::printf("line: middle %d %d %d\n", kMiddle[0], kMiddle[1], kMiddle[2]);
        RAWFRAME_EXPECT(kMiddle[0] <= 1 && kMiddle[1] == 255 && kMiddle[2] <= 1);
    }
    // Behind a grey box between it and the eye: hidden on the first of
    // the lines' materials, and drawn over the box on the second.
    lined.draws = {box(3, 0.5F, {0.5F, 0.5F, 0.5F, 1})};
    const auto kHidden = drawn(**framer, **made, lined, kMeshes);
    lined.particles.ribbons[0].material = 2;
    const auto kOver = drawn(**framer, **made, lined, kMeshes);
    lined.particles.ribbons.clear();
    const auto kBox = drawn(**framer, **made, lined, kMeshes);
    RAWFRAME_EXPECT(kHidden.has_value() && kOver.has_value() && kBox.has_value());
    if (kHidden.has_value() && kOver.has_value() && kBox.has_value()) {
        const auto kOverMiddle = at(*kOver, 32, 31);
        std::printf("line over a box: %d %d %d\n", kOverMiddle[0], kOverMiddle[1], kOverMiddle[2]);
        RAWFRAME_EXPECT(at(*kHidden, 32, 31) == at(*kBox, 32, 31));
        RAWFRAME_EXPECT(kOverMiddle[0] <= 1 && kOverMiddle[1] == 255 && kOverMiddle[2] <= 1);
    }
}

RAWFRAME_TEST(LightAddedPastWhatTheTargetHoldsIsWhite) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    // SwiftShader writes a sum past what a half holds as not a number, where a
    // card writes infinity: what was added is lost before a shader reads it.
    if (kDevice->adapter()->name.find("SwiftShader") != std::string::npos) {
        std::puts("skip: SwiftShader blends no light past what the target holds");
        return;
    }
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(framer.has_value());
    if (!framer.has_value()) {
        return;
    }
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    // Ten particles over one another, each at the most the target holds, so
    // their sum is past it; without the temporal pass, which bounds what it
    // writes. By each tonemapper, and through each pass that reads the
    // light before it.
    material::Material bright;
    bright.surface.geometryOpacity = 0;
    bright.surface.emissionColor = {1, 1, 1};
    bright.surface.emissionLuminance = 1e12F;
    const render_scene::MaterialBlob kBright = render_scene::sceneBlobOf(material::blobOf(bright));
    using render_scene::Tonemapper;
    for (const Tonemapper kTonemapper :
         {Tonemapper::Agx, Tonemapper::PbrNeutral, Tonemapper::Linear, Tonemapper::Aces}) {
        for (const int kPass : {0, 1, 2}) {
            auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
            RAWFRAME_EXPECT(made.has_value());
            if (!made.has_value()) {
                return;
            }
            SceneFrame frame = seen(kBright, 0, 100);
            frame.particles.records.resize(10, frame.particles.records[0]);
            frame.particles.emitters[0].count = 10;
            frame.tonemapper = kTonemapper;
            frame.shadows.count = 0;
            if (kPass == 1) {
                frame.depthOfField = {.enabled = true, .focus = 2, .aperture = 0.5F};
            }
            // The sky turns past the eye, so every texel blurs.
            if (kPass == 2) {
                frame.motionBlur = {.enabled = true, .shutter = 1};
                frame.temporal.previousViewProjection[12] += 0.2F;
            }
            const auto kBorn =
                litWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn);
            RAWFRAME_EXPECT(kBorn.has_value());
            // Drawn again once the pass's pipelines are there.
            const std::array kCounted = {&render_scene_gpu::RendererStatistics::frames,
                                         &render_scene_gpu::RendererStatistics::framesFocused,
                                         &render_scene_gpu::RendererStatistics::framesMotionBlurred};
            const auto pixels = litWith(**framer, **made, frame, kMeshes, kCounted.at(static_cast<std::size_t>(kPass)));
            RAWFRAME_EXPECT(pixels.has_value());
            if (!pixels.has_value()) {
                return;
            }
            int black = 0;
            for (std::uint32_t y = 0; y < kSide; ++y) {
                for (std::uint32_t x = 0; x < kSide; ++x) {
                    const std::array<int, 3> kAt = at(*pixels, x, y);
                    black += kAt[0] + kAt[1] + kAt[2] < 6 ? 1 : 0;
                }
            }
            const std::array<int, 3> kMiddle = at(*pixels, kSide / 2, kSide / 2);
            std::printf("tonemapper %d, pass %d: %d %d %d, %d black\n",
                        static_cast<int>(kTonemapper),
                        kPass,
                        kMiddle[0],
                        kMiddle[1],
                        kMiddle[2],
                        black);
            RAWFRAME_EXPECT(kMiddle[0] > 240 && kMiddle[1] > 240 && kMiddle[2] > 240 && black == 0);
        }
    }
}
