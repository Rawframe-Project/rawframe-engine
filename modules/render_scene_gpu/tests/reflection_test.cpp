// The screen-space reflections on lavapipe: a mirror floor shows
// the red block standing on it below the block's foot with the
// reflections, where without them it shows only the sky's light; and the
// first frame, with no picture before, draws none. Where the floor is the
// view's mirror it shows the block from the first. Where the floor's normal
// map leans, what it mirrors moves, and the ambient occlusion does not.

#include "fixture.h"
#include "generated/coated_graph_scene_container.h"
#include "generated/coated_graph_shadow_container.h"
#include "generated/satin_scene_container.h"
#include "generated/satin_shadow_container.h"
#include "generated/tinted_graph_scene_container.h"
#include "generated/tinted_graph_shadow_container.h"
#include "generated/water_graph_scene_container.h"
#include "generated/water_graph_shadow_container.h"
#include "programs.h"
#include "rawframe/light_volume/volume.h"
#include "rawframe/mesh/mesh.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/stand/stand.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::scene_fixture;
using render_scene::SceneFrame;

namespace {

/// A view, looking down unless `camera` says else, across a mirror floor at
/// a red block standing on it, antialiased over time.
SceneFrame hall(bool reflecting,
                const render_scene::SceneCamera& camera = {
                    .pitch = -0.7F, .fovY = 1.5707964F, .near = 0.1F, .exposure = 12, .aspect = 1}) {
    const auto kSchema = *schema::RegistryBuilder{}.freeze();
    auto scene = *render_scene::Scene::create(*kSchema, {});
    SceneFrame made = scene->queue(camera);
    made.temporal.enabled = true;
    made.tonemapper = render_scene::Tonemapper::Agx;
    made.shadows.count = 0;
    made.lights.sun = {0, 0, 0};
    made.lights.sky = {4000, 4000, 4000};
    made.lights.ground = {0, 0, 0};
    render_scene::SceneDraw floor = box(5, 1, {1, 1, 1, 1});
    floor.model[0] = 20;
    floor.model[5] = 0.5F;
    floor.model[10] = 20;
    floor.model[13] = -2.5F;
    floor.material = 1;
    render_scene::SceneDraw block = box(5, 1, {1, 0, 0, 1});
    block.model[13] = -1;
    made.draws = {floor, block};
    render_scene::MaterialBlob mirror = render_scene::noMaterial();
    mirror[3] = 1;
    mirror[7] = 0;
    made.materials = {render_scene::noMaterial(), mirror};
    if (reflecting) {
        made.reflections = {.enabled = true, .distance = 20};
    }
    // Nothing moves.
    for (render_scene::SceneDraw& draw : made.draws) {
        draw.previous = draw.model;
    }
    return made;
}

/// `frame`, a hall, with its floor the view's mirror, which shows `shown`:
/// the hall but for the floor, from as far below it as the eye is above it.
void mirror(SceneFrame& frame, SceneFrame& shown) {
    const auto kSchema = *schema::RegistryBuilder{}.freeze();
    auto scene = *render_scene::Scene::create(*kSchema, {});
    // The eye turned over in the floor and half round its own way.
    shown = scene->queue({.fovY = 1.5707964F,
                          .near = 0.1F,
                          .exposure = 12,
                          .aspect = 1,
                          .orientation = std::array<float, 4>{0, -std::sin(0.35F), std::cos(0.35F), 0}});
    shown.lights = frame.lights;
    shown.air = frame.air;
    shown.materials = frame.materials;
    shown.draws = {frame.draws[1]};
    shown.draws[0].model[13] += 4;
    shown.eye = {0, -4, 0};
    shown.probes = frame.probes;
    for (render_scene::SceneProbe& probe : shown.probes) {
        probe.position[1] += 4;
    }
    frame.mirror = render_scene::SceneMirror{.normal = {0, 1, 0}, .offset = 2, .resolution = 1, .frame = &shown};
}

bool red(const std::array<int, 3>& pixel) {
    return pixel[0] > pixel[1] + 40;
}

} // namespace

namespace {

/// A recorder in whose frame nobody reads back what it asks to be told.
class Unheard final : public render::FrameRecorder {
public:
    explicit Unheard(render::FrameRecorder& of) noexcept : of_(&of) {
    }
    void plan(render::UploadBudget& uploads, std::uint32_t height) override {
        of_->plan(uploads, height);
    }
    result::Status declare(render::Frame& frame) override {
        result::Status declared = of_->declare(frame);
        frame.told.clear();
        return declared;
    }
    result::Status record(render::Frame& frame) override {
        return of_->record(frame);
    }
    void ended(bool submitted) noexcept override {
        of_->ended(submitted);
    }

private:
    render::FrameRecorder* of_;
};

} // namespace

RAWFRAME_TEST(AMirrorFloorShowsTheBlockOnItWithScreenSpaceReflections) {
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
    // The block as grass has it, all its normals up.
    constexpr std::uint64_t kGrassy = 0x99;
    const auto grassy = std::make_shared<mesh::Mesh>(*render_scene::engineMesh(hall(false).draws[1].mesh));
    const auto kRaised = std::ranges::find_if(grassy->shading, [](const mesh::Shading& shading) {
        return mesh::normalOf(shading)[1] > 0.9F;
    });
    RAWFRAME_EXPECT(kRaised != grassy->shading.end());
    std::ranges::fill(grassy->shading, mesh::Shading{*kRaised});
    const render_scene_gpu::MeshSource kMeshes = [&grassy](std::uint64_t id) {
        return id == kGrassy ? std::shared_ptr<const mesh::Mesh>{grassy} : render_scene::engineMesh(id);
    };
    // Eight jittered frames, each after the first reusing the picture
    // before, as the reflections need.
    const auto kDrawn = [&](SceneFrame frame) {
        std::optional<std::vector<std::byte>> pixels;
        for (std::uint64_t index = 0; index < 8; ++index) {
            frame.temporal.jitter = render_scene::temporalJitter(index);
            frame.temporal.history = index > 0;
            pixels = drawn(**framer, **made, frame, kMeshes);
        }
        return pixels;
    };
    const auto kPlain = kDrawn(hall(false));
    const std::uint64_t kBefore = (*made)->statistics().framesReflected;
    const auto kReflected = kDrawn(hall(true));
    RAWFRAME_EXPECT(kPlain.has_value() && kReflected.has_value());
    if (!kPlain.has_value() || !kReflected.has_value()) {
        return;
    }
    // The first frame has no picture before to reflect.
    RAWFRAME_EXPECT(kBefore == 0 && (*made)->statistics().framesReflected == 7);
    // The block's foot: the lowest red pixel down the middle without the
    // reflections.
    std::uint32_t foot = 0;
    for (std::uint32_t row = 0; row < kSide; ++row) {
        if (red(at(*kPlain, kSide / 2, row))) {
            foot = row;
        }
    }
    RAWFRAME_EXPECT(foot > 10 && foot + 8 < kSide);
    const std::array<int, 3> kWithout = at(*kPlain, kSide / 2, foot + 4);
    const std::array<int, 3> kWith = at(*kReflected, kSide / 2, foot + 4);
    const std::array<int, 3> kAside = at(*kReflected, 2, kSide - 3);
    std::printf("foot at row %u; below it without %d %d %d, with %d %d %d; the floor aside %d %d %d\n",
                foot,
                kWithout[0],
                kWithout[1],
                kWithout[2],
                kWith[0],
                kWith[1],
                kWith[2],
                kAside[0],
                kAside[1],
                kAside[2]);
    RAWFRAME_EXPECT(!red(kWithout) && red(kWith) && !red(kAside));
    // One whose normals say nothing of its sides is mirrored as well.
    SceneFrame standing = hall(true);
    standing.draws[1].mesh = kGrassy;
    const auto kGrass = kDrawn(standing);
    RAWFRAME_EXPECT(kGrass.has_value() && red(at(*kGrass, kSide / 2, foot + 4)));
    // A thin board hung over the floor is mirrored where it is and not above that. The
    // way goes past behind it there, and shows the sky as beside it: with the light of
    // what the board's edge is seen before, the bluish floor, it would be bluer still.
    SceneFrame hung = hall(true);
    hung.draws[0].color = {0.5F, 1, 1, 1};
    render_scene::SceneDraw& board = hung.draws[1];
    board.model[0] = 2;
    board.model[5] = 0.3F;
    board.model[10] = 0.02F;
    board.model[13] = -1.3F;
    board.model[14] = -3.25F;
    board.previous = board.model;
    const auto kHung = kDrawn(hung);
    RAWFRAME_EXPECT(kHung.has_value());
    if (kHung.has_value()) {
        const int kPast = at(*kHung, kSide / 2, 27)[0];
        const int kBeside = at(*kHung, 2, 27)[0];
        std::printf("past behind a board: %d, beside it %d\n", kPast, kBeside);
        RAWFRAME_EXPECT(red(at(*kHung, kSide / 2, 21)) && red(at(*kHung, kSide / 2, 31)) &&
                        std::abs(kPast - kBeside) < 10);
    }
    // From a hand's breadth over the floor, ten meters off, where a normal a
    // thousandth out of true shows: the block's side goes straight on down
    // the middle of what the floor mirrors.
    SceneFrame low = hall(true, {.pitch = -0.005F, .fovY = 0.015F, .near = 0.1F, .exposure = 12, .aspect = 1});
    low.draws[0].model[13] = -0.55F;
    low.draws[1].model[0] = low.draws[1].model[5] = low.draws[1].model[10] = 0.5F;
    low.draws[1].model[12] = -0.5F;
    low.draws[1].model[13] = 0.45F;
    low.draws[1].model[14] = -10.5F;
    for (render_scene::SceneDraw& draw : low.draws) {
        draw.previous = draw.model;
    }
    const auto kStraight = kDrawn(low);
    RAWFRAME_EXPECT(kStraight.has_value());
    if (!kStraight.has_value()) {
        return;
    }
    // Its last red column, and that of what the floor mirrors.
    std::array<int, 2> side{};
    for (std::uint32_t column = 0; column < kSide; ++column) {
        side[0] = red(at(*kStraight, column, kSide / 4)) ? static_cast<int>(column) : side[0];
        side[1] = red(at(*kStraight, column, (kSide * 3) / 4)) ? static_cast<int>(column) : side[1];
    }
    std::printf("the block's side at column %d, in the mirror %d\n", side[0], side[1]);
    RAWFRAME_EXPECT(side[0] >= 31 && side[0] <= 32 && std::abs(side[0] - side[1]) <= 1);
    // The floor as the view's mirror, which needs no picture before: a frame
    // without one shows it once its pipelines are made, multisampled too.
    SceneFrame once = hall(false);
    SceneFrame shown;
    mirror(once, shown);
    once.temporal.enabled = false;
    for (const std::uint32_t kSamples : {1U, 4U}) {
        once.samples = kSamples;
        const auto mirrored = drawnWhole(**framer, **made, once, kMeshes);
        RAWFRAME_EXPECT(mirrored.has_value() && red(at(*mirrored, kSide / 2, foot + 4)) &&
                        !red(at(*mirrored, 2, kSide - 3)));
        // The device tells which mirrors it sees: the floor, not one a meter
        // under it, and none that a lid hides. One in the floor's plane, far off,
        // counts where the floor would show its picture, which a rough one does not,
        // whether the mirror is drawn or rests: else it would come and go.
        const auto kAsked = [](SceneFrame asking) {
            const render_scene::MirrorAsked kFloor{
                .offset = 2, .middle = {0, -2, 0}, .across = {20, 0, 0}, .along = {0, 0, 20}};
            asking.mirrorsAsked = {kFloor, kFloor, kFloor};
            asking.mirrorsAsked[1].offset = 3;
            asking.mirrorsAsked[1].middle[1] = -3;
            asking.mirrorsAsked[2].middle[0] = 100;
            asking.mirrorsSeen = std::make_shared<std::optional<std::uint32_t>>();
            return asking;
        };
        const auto kLooked = [&](const SceneFrame& of) {
            const SceneFrame asking = kAsked(of);
            for (int index = 0; index < 60 && !asking.mirrorsSeen->has_value(); ++index) {
                static_cast<void>(drawnWhole(**framer, **made, asking, kMeshes));
            }
            return asking.mirrorsSeen->value_or(0xFF);
        };
        SceneFrame lidded = once;
        render_scene::SceneDraw lid = lidded.draws[1];
        lid.model[0] = lid.model[10] = 20;
        lid.model[5] = 0.25F;
        lid.model[14] = 0;
        lid.previous = lid.model;
        lidded.draws.push_back(lid);
        // Where nothing stands, the open plane within the surface counts too.
        SceneFrame open = once;
        open.draws.erase(open.draws.begin());
        SceneFrame rough = once;
        rough.materials[1][7] = 1;
        SceneFrame resting = rough;
        resting.mirror.reset();
        RAWFRAME_EXPECT(kLooked(once) == 5 && kLooked(rough) == 1 && kLooked(resting) == 1);
        RAWFRAME_EXPECT(kLooked(lidded) == 0 && kLooked(open) == 3);
        // Nor does a rough metal under a thin smooth varnish, as damp ground is,
        // show it, whether the mirror is drawn or rests.
        SceneFrame damp = once;
        damp.draws[0].color = {1, 1, 0, 0.1F};
        damp.programs = {nullptr, programOf(kSatinScene, kSatinShadow, material::Shading::Lit)};
        static_cast<void>(
            drawnWith(**framer, **made, damp, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn));
        SceneFrame dampened = damp;
        dampened.mirror.reset();
        const std::uint32_t kDrawnThere = kLooked(damp);
        const std::uint32_t kRestingThere = kLooked(dampened);
        std::printf("mirrors seen on damp ground: %u drawn, %u at rest\n", kDrawnThere, kRestingThere);
        RAWFRAME_EXPECT(kDrawnThere == 1 && kRestingThere == 1);
        // The same of a view that is drawn into a picture of its own, as the
        // scene is at a render scale, a region of a split screen or an eye.
        auto view = render_scene_gpu::TextureView::create(*kDevice, **made, 0, kSide, kSide);
        RAWFRAME_EXPECT(view.has_value());
        SceneFrame apart = kAsked(once);
        for (int index = 0; index < 60 && view.has_value() && !apart.mirrorsSeen->has_value(); ++index) {
            (**view).prepare(&apart, kMeshes, {}, {}, render_scene_gpu::Placement{});
            (**made).prepare(nullptr, kMeshes);
            const std::array<render::FrameRecorder*, 2> kRecorders = {view->get(), made->get()};
            RAWFRAME_EXPECT((*framer)->make(kRecorders, {.width = kSide, .height = kSide}).value_or(false) &&
                            (*framer)->finish(scene_fixture::kFrameWait).has_value());
        }
        RAWFRAME_EXPECT(apart.mirrorsSeen->value_or(0xFF) == 5);
        // A question nobody reads the answer of fails: the frame is drawn all
        // the same, each mirror counts as seen, and why is told once.
        Unheard unheard{**made};
        const SceneFrame kDeaf = kAsked(once);
        const std::array<render::FrameRecorder*, 1> kRecorders = {&unheard};
        for (int index = 0; index < 2; ++index) {
            (**made).prepare(&kDeaf, kMeshes);
            RAWFRAME_EXPECT((*framer)->make(kRecorders, {.width = kSide, .height = kSide}).value_or(false) &&
                            (*framer)->finish(scene_fixture::kFrameWait).has_value());
            RAWFRAME_EXPECT(kDeaf.mirrorsSeen->value_or(0) == 0xFFFFFFFF &&
                            (**made).mirrorsUnasked().has_value() == (index == 0 && kSamples == 1));
        }
        // Casting nothing, which marks its roughness for the contact shadows,
        // it mirrors as before, along the block's edge too.
        SceneFrame marked = once;
        marked.contactShadows = {.enabled = true, .length = 0.001F};
        marked.draws[0].castsNothing = true;
        const auto same = drawnWhole(**framer, **made, marked, kMeshes);
        int changed = 0;
        for (std::uint32_t y = 0; same.has_value() && mirrored.has_value() && y < kSide; ++y) {
            for (std::uint32_t x = 0; x < kSide; ++x) {
                changed += std::abs(at(*same, x, y)[1] - at(*mirrored, x, y)[1]) > 3 ? 1 : 0;
            }
        }
        std::printf("%u samples: %d pixels of the mirror's picture changed by the mark\n", kSamples, changed);
        RAWFRAME_EXPECT(same.has_value() && changed == 0);
    }
    RAWFRAME_EXPECT((*made)->statistics().framesMirrored > 8 && (*made)->statistics().framesMultisampled > 0);
    // Black, rough and varnished, it shows the block in its varnish.
    SceneFrame varnished = once;
    varnished.samples = 1;
    varnished.exposure = shown.exposure = 8;
    varnished.draws[0].color = {0, 0, 0, 1};
    varnished.materials[1] = render_scene::noMaterial();
    varnished.programs = {nullptr, programOf(kCoatedGraphScene, kCoatedGraphShadow, material::Shading::Lit)};
    const auto kVarnished =
        drawnWith(**framer, **made, varnished, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn);
    shown.exposure = 12;
    RAWFRAME_EXPECT(kVarnished.has_value());
    if (!kVarnished.has_value()) {
        return;
    }
    const std::array<int, 3> kIn = at(*kVarnished, kSide / 2, foot + 4);
    const std::array<int, 3> kBeside = at(*kVarnished, 2, kSide - 3);
    std::printf("a varnished floor below the block %d %d %d, aside %d %d %d\n",
                kIn[0],
                kIn[1],
                kIn[2],
                kBeside[0],
                kBeside[1],
                kBeside[2]);
    RAWFRAME_EXPECT(red(kIn) && !red(kBeside));
    // A satin metal takes nothing of what the screen has, and does so under any
    // weight of a smooth varnish, which shows but its own twentieth. As a mirror
    // it shows the block, blurred, bare and varnished.
    for (const float kCoat : {0.0F, 0.4F, 1.0F}) {
        SceneFrame metal = hall(true);
        metal.draws[0].color[3] = kCoat;
        metal.programs = {nullptr, programOf(kSatinScene, kSatinShadow, material::Shading::Lit)};
        static_cast<void>(
            drawnWith(**framer, **made, metal, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn));
        const auto kScreen = kDrawn(metal);
        SceneFrame mirroring = once;
        mirroring.samples = 1;
        mirroring.draws[0].color[3] = kCoat;
        mirroring.programs = metal.programs;
        const auto kMirror =
            drawnWith(**framer, **made, mirroring, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn);
        RAWFRAME_EXPECT(kScreen.has_value() && kMirror.has_value());
        if (!kScreen.has_value() || !kMirror.has_value()) {
            return;
        }
        const std::array<int, 3> kFound = at(*kScreen, kSide / 2, foot + 4);
        const std::array<int, 3> kMirrored = at(*kMirror, kSide / 2, foot + 4);
        std::printf("a satin metal floor below the block, varnished by %.1f: %d %d %d, as a mirror %d %d %d\n",
                    static_cast<double>(kCoat),
                    kFound[0],
                    kFound[1],
                    kFound[2],
                    kMirrored[0],
                    kMirrored[1],
                    kMirrored[2]);
        RAWFRAME_EXPECT(kFound[0] < kFound[1] + 10 && kFound[1] > 40 && red(kMirrored));
    }
    // One sees through the floor, now a sheet, and it is the mirror: it shows
    // the block, but not where that is past the mirror's reach. The block's
    // color is its own program's, and water stands aside in the picture, whose
    // depth nothing reads there.
    SceneFrame pane = once;
    pane.samples = 1;
    std::swap(pane.draws[0], pane.draws[1]);
    pane.draws[1].mesh = render_scene::kGrid;
    pane.draws[1].model[5] = 1;
    pane.draws[1].model[13] = -2;
    pane.draws[1].color[3] = 0.9F;
    pane.materials[1][render_scene::kFlagsAt] = static_cast<float>(render_scene::kBlendsFlag);
    pane.translucent = 1;
    pane.mirror->pane = true;
    SceneFrame wet = *pane.mirror->frame;
    wet.materials.resize(2);
    render_scene::SceneDraw& block = wet.draws.back();
    block.material = 2;
    std::ranges::copy(block.color,
                      wet.materials.emplace_back(render_scene::noMaterial()).begin() + material::kBlobFloats);
    block.color = {1, 1, 1, 1};
    render_scene::SceneDraw pool = block;
    pool.model[12] += 6;
    pool.material = 3;
    wet.materials.push_back(render_scene::noMaterial());
    wet.draws.push_back(pool);
    seenThrough(wet);
    auto water = std::make_shared<material::ProgramMaterial>(
        *programOf(kWaterGraphScene, kWaterGraphShadow, material::Shading::Lit));
    water->transmits = water->reachesBehind = true;
    wet.programs = {
        nullptr, nullptr, programOf(kTintedGraphScene, kTintedGraphShadow, material::Shading::Lit), std::move(water)};
    pane.programs = wet.programs;
    pane.mirror->frame = &wet;
    std::array<std::array<int, 3>, 2> glazed{};
    for (const std::size_t kNear : {0U, 1U}) {
        pane.mirror->reach = kNear == 1 ? 0.05F : 0.0F;
        const auto through = drawnWhole(**framer, **made, pane, kMeshes);
        RAWFRAME_EXPECT(through.has_value());
        glazed.at(kNear) = through.has_value() ? at(*through, kSide / 2, foot + 4) : std::array<int, 3>{};
    }
    std::printf("a pane below the block %d %d %d, reaching five centimeters %d %d %d\n",
                glazed[0][0],
                glazed[0][1],
                glazed[0][2],
                glazed[1][0],
                glazed[1][1],
                glazed[1][2]);
    RAWFRAME_EXPECT(red(glazed[0]) && !red(glazed[1]));
    // A block of the sheet's own shining, blending stuff, solid here, stands
    // where the pane shows the red one: neither the screen's reflections nor the
    // pane's picture are its own, so with the pane and without it looks the same.
    pane.mirror->reach = 0;
    render_scene::SceneDraw& label = pane.draws.emplace_back(pane.draws[0]);
    label.mesh = render_scene::kBox;
    label.model = {0.25F, 0, 0, 0, 0, 0.25F, 0, 0, 0, 0, 0.25F, 0, 0, -1.2F, -2.1F, 1};
    label.previous = label.model;
    label.material = 1;
    label.color = {1, 1, 1, 1};
    pane.translucent = 2;
    pane.reflections = {.enabled = true, .distance = 20};
    pane.temporal.enabled = true;
    const auto kLabelled = kDrawn(pane);
    pane.mirror.reset();
    const auto kUnglazed = kDrawn(pane);
    RAWFRAME_EXPECT(kLabelled.has_value() && kUnglazed.has_value());
    if (!kLabelled.has_value() || !kUnglazed.has_value()) {
        return;
    }
    const std::array<int, 3> kByPane = at(*kLabelled, kSide / 2, foot + 4);
    const std::array<int, 3> kPaneless = at(*kUnglazed, kSide / 2, foot + 4);
    std::printf("a solid block that blends, by the pane %d %d %d, without it %d %d %d\n",
                kByPane[0],
                kByPane[1],
                kByPane[2],
                kPaneless[0],
                kPaneless[1],
                kPaneless[2]);
    RAWFRAME_EXPECT(std::abs(kByPane[0] - kPaneless[0]) < 4 && std::abs(kByPane[1] - kPaneless[1]) < 4 &&
                    std::abs(kByPane[2] - kPaneless[2]) < 4);
    // Moved off the mirror's plane by its material, as waves are, the floor
    // shows it only where the mirror says how far they go.
    once.draws[0].model[13] -= 0.2F;
    for (const float kWaves : {0.0F, 0.3F}) {
        once.mirror->waves = kWaves;
        const auto kMoved = drawn(**framer, **made, once, kMeshes);
        int reds = 0;
        for (std::uint32_t row = foot + 3; kMoved.has_value() && row < foot + 9; ++row) {
            reds += red(at(*kMoved, kSide / 2, row)) ? 1 : 0;
        }
        std::printf("a floor off its mirror's plane, waves of %.1f: %d red\n", static_cast<double>(kWaves), reds);
        RAWFRAME_EXPECT(kMoved.has_value() && (reds > 3) == (kWaves > 0) && (kWaves > 0 || reds == 0));
    }
    once.draws[0].model[13] += 0.2F;
    // A bank from side to side in the block's place, black and then far
    // brighter than the sky, the floor rough: the mirror sees into the ground
    // the bank is cut from, and none of that shows on the floor along the
    // shore. The mirror's sky is the brighter one, so that it is what the floor
    // shows.
    SceneFrame shore = hall(false);
    SceneFrame above;
    shore.lights.ground = shore.lights.sky;
    shore.materials[1][7] = 0.4F;
    render_scene::MaterialBlob unlit = render_scene::noMaterial();
    unlit[render_scene::kFlagsAt] = 1;
    shore.materials.push_back(unlit);
    shore.draws[1].material = 2;
    shore.draws[1].model[0] = shore.draws[1].model[10] = 20;
    shore.draws[1].model[13] = -2.95F;
    shore.draws[1].model[14] = -24;
    shore.draws[1].previous = shore.draws[1].model;
    mirror(shore, above);
    shore.lights.sky = shore.lights.ground = {1000, 1000, 1000};
    // Its near plane laid on the floor, as the engine does, two meters over
    // its eye: the depth of a place is how far before that it is.
    const std::array<float, 3> kUp = {above.view[4], above.view[5], above.view[6]};
    const float kMost = (std::abs(kUp[0]) / above.projection[0]) + (std::abs(kUp[1]) / above.projection[5]) - kUp[2];
    above.projection[2] = -kUp[0] / kMost;
    above.projection[6] = -kUp[1] / kMost;
    above.projection[10] = -1 - (kUp[2] / kMost);
    above.projection[14] = 2 / kMost;
    for (const float kBank : {0.0F, 8.0F}) {
        above.draws[0].color = shore.draws[1].color = {kBank, kBank, kBank, 1};
        for (const bool kSmoothed : {true, false}) {
            shore.temporal.enabled = kSmoothed;
            const auto kBanked = kDrawn(shore);
            RAWFRAME_EXPECT(kBanked.has_value());
            if (!kBanked.has_value()) {
                return;
            }
            const float kOpen = lightAt(*kBanked, kSide / 2, kSide - 4)[1];
            float least = 1;
            float most = 0;
            for (std::uint32_t row = 25; row < 32; ++row) {
                const float kAlong = lightAt(*kBanked, kSide / 2, row)[1];
                least = std::min(least, kAlong);
                most = std::max(most, kAlong);
            }
            std::printf("smoothed %d: the open floor %.3f, along a bank of %.0f between %.3f and %.3f\n",
                        kSmoothed,
                        static_cast<double>(kOpen),
                        static_cast<double>(kBank),
                        static_cast<double>(least),
                        static_cast<double>(most));
            RAWFRAME_EXPECT(kOpen > 0.4F && least > kOpen * 0.96F && most < kOpen * 1.04F);
        }
    }
    // A plant of a stand in the block's place is mirrored as the block is.
    const auto kRead = stand::parseStand("stand 1\nkind stone 1 1\nlevel 50 0 3ff8cd61f01cf46b 00000000000000a1\n"
                                         "plant stone 0 -1 -5 0 1 1\n");
    RAWFRAME_EXPECT(kRead.has_value());
    if (!kRead.has_value()) {
        return;
    }
    render_scene::MaterialBlob scarlet = render_scene::noMaterial();
    scarlet[1] = scarlet[2] = 0;
    once.materials.push_back(scarlet);
    once.draws.pop_back();
    once.stands.push_back({.stand = std::make_shared<const stand::Packed>(stand::packed(*kRead)),
                           .position = {},
                           .materials = {{0xA1, 2}}});
    shown.materials = once.materials;
    shown.draws.clear();
    const auto kPlanted = drawnWith(**framer, **made, once, kMeshes, &render_scene_gpu::RendererStatistics::plantDraws);
    RAWFRAME_EXPECT(kPlanted.has_value() && red(at(*kPlanted, kSide / 2, foot - 2)) &&
                    red(at(*kPlanted, kSide / 2, foot + 4)) && !red(at(*kPlanted, 2, kSide - 3)));
}

RAWFRAME_TEST(WhatAMirrorShowsGetsTheAirOnce) {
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
    // An unlit block five meters off in an air that lets about half through:
    // the mirror shows its foot as it looks itself, a pixel or two away.
    const std::shared_ptr<const texture::Texture> kEven =
        cubeOf({{{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}}});
    const auto kLook =
        [&](float color, float light, std::uint32_t row, bool mirroring, float room = 0, bool film = false) {
            SceneFrame frame = hall(!mirroring);
            frame.tonemapper = render_scene::Tonemapper::Linear;
            frame.dither = false;
            frame.lights.sky = {light, light, light};
            frame.lights.ground = {light, light, light};
            frame.air = render_scene::airOf(render_scene::Fog{.visibility = 25}, 0);
            render_scene::MaterialBlob unlit = render_scene::noMaterial();
            unlit[render_scene::kFlagsAt] = 1;
            frame.materials.push_back(unlit);
            frame.draws[1].material = 2;
            frame.draws[1].color = {color, color, color, 1};
            // A film, whose far side shows through its near one.
            if (film) {
                frame.materials[2][render_scene::kFlagsAt] = 1.0F + static_cast<float>(render_scene::kBlendsFlag);
                frame.draws[1].color[3] = 0.5F;
                frame.translucent = 1;
            }
            // A room no higher than the eye, with the ways to the block in it.
            if (room > 0) {
                frame.probes = {
                    {.position = {0, -1, -2.6F}, .half = {1, 1.1F, 2.8F}, .environment = 0x51, .intensity = room}};
            }
            SceneFrame shown;
            if (mirroring) {
                mirror(frame, shown);
                shown.translucent = frame.translucent;
            }
            std::optional<std::vector<std::byte>> pixels;
            for (std::uint64_t index = 0; index < 8; ++index) {
                frame.temporal.jitter = render_scene::temporalJitter(index);
                frame.temporal.history = index > 0;
                pixels = drawn(**framer, **made, frame, kMeshes, [&](std::uint64_t id) {
                    return id == 0x51 ? kEven : nullptr;
                });
            }
            RAWFRAME_EXPECT(pixels.has_value());
            return pixels.has_value() ? lightAt(*pixels, kSide / 2, row)[1] : 0.0F;
        };
    // The block's foot is where a white one ends, in black air.
    constexpr std::uint32_t kAbove = 21;
    constexpr std::uint32_t kUnder = 25;
    // By the picture before, then as the view's mirror.
    for (const bool kMirroring : {false, true}) {
        const float kWhite = kLook(1, 0, kAbove, kMirroring);
        const float kWhiteShown = kLook(1, 0, kUnder, kMirroring);
        const float kBlack = kLook(0, 4000, kAbove, kMirroring);
        const float kBlackShown = kLook(0, 4000, kUnder, kMirroring);
        std::printf("a white block %.3f, in the mirror %.3f; a black one in bright air %.3f, in the mirror %.3f\n",
                    kWhite,
                    kWhiteShown,
                    kBlack,
                    kBlackShown);
        RAWFRAME_EXPECT(kWhite > 0.2F && std::abs(kWhite - kWhiteShown) < kWhite * 0.15F);
        RAWFRAME_EXPECT(kBlack > 0.05F && kBlack < 0.95F && std::abs(kBlack - kBlackShown) < kBlack * 0.15F);
    }
    // Higher up, where the film's far side stands before the sky in both.
    const float kFilm = kLook(1, 0, kAbove - 4, true, 0, true) / kLook(1, 0, kAbove - 4, true);
    const float kFilmShown = kLook(1, 0, kUnder + 1, true, 0, true) / kLook(1, 0, kUnder + 1, true);
    std::printf("a film %.3f of a solid block, in the mirror %.3f\n", kFilm, kFilmShown);
    RAWFRAME_EXPECT(std::abs(kFilm - kFilmShown) < 0.05F);
    // In a room as bright as that air, its own is all there is of the way,
    // before the mirror and after it: as much of it as there is seen directly.
    const float kOpen = kLook(0, 4000, kUnder, true) / kLook(0, 4000, kAbove, true);
    const float kRoomed = kLook(0, 0, kUnder, true, 4000) / kLook(0, 0, kAbove, true, 4000);
    std::printf("in the mirror through open air %.3f of what it is without, through a room's %.3f\n", kOpen, kRoomed);
    RAWFRAME_EXPECT(std::abs(kOpen - kRoomed) < 0.02F);
}

RAWFRAME_TEST(ARoomLitByPlaceIsLitSoInTheMirrorToo) {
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
    // A white block in a room whose places see nothing of the sky, and in one
    // whose places see all of it.
    const auto kBlock = [&](bool closed) {
        auto volume = std::make_shared<light_volume::Volume>(
            light_volume::volumeOf(light_volume::Tracer{std::vector<light_volume::Face>{}}, {}, {1.5F, 1.5F, 3}, 0.5F));
        for (light_volume::Seen& each : volume->seen) {
            each.outside.fill(closed ? 0 : 255);
        }
        SceneFrame frame = hall(false);
        frame.dither = false;
        frame.lights.ground = frame.lights.sky;
        frame.draws[1].color = {1, 1, 1, 1};
        frame.probes = {{.position = {0, -1, -5}, .half = {1.5F, 1.5F, 3}, .places = volume}};
        SceneFrame shown;
        mirror(frame, shown);
        for (SceneFrame* each : {&frame, &shown}) {
            each->clusters = {.tilesX = 1, .tilesY = 1, .slices = 1};
            each->clusters.ranges = {0, 0, 0, 1};
            each->clusters.indices = {0};
        }
        const auto kPixels =
            drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::roomsLitByPlace);
        RAWFRAME_EXPECT(kPixels.has_value());
        return kPixels.has_value()
                   ? std::array{lightAt(*kPixels, kSide / 2, 20)[1], lightAt(*kPixels, kSide / 2, 26)[1]}
                   : std::array<float, 2>{};
    };
    const std::array<float, 2> kDark = kBlock(true);
    const std::array<float, 2> kLit = kBlock(false);
    std::printf("a block in a closed room %.3f, in the mirror %.3f; in an open one %.3f and %.3f\n",
                static_cast<double>(kDark[0]),
                static_cast<double>(kDark[1]),
                static_cast<double>(kLit[0]),
                static_cast<double>(kLit[1]));
    RAWFRAME_EXPECT(kLit[0] > 0.1F && kLit[1] > kLit[0] * 0.8F);
    RAWFRAME_EXPECT(kDark[0] < 0.01F && kDark[1] < 0.01F);

    // A steel block in the mirror alone, in a room whose picture the view has
    // seen before, while the eye stands in one without a picture.
    constexpr std::uint64_t kGreen = 0x7c2d5e18a94b03f1ULL;
    const auto kGreenCube = cubeOf({{{0, 1, 0}, {0, 1, 0}, {0, 1, 0}, {0, 1, 0}, {0, 1, 0}, {0, 1, 0}}});
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) -> std::shared_ptr<const texture::Texture> {
        return id == kGreen ? kGreenCube : nullptr;
    };
    SceneFrame steel = hall(false);
    steel.dither = false;
    steel.lights.sky = {0, 0, 0};
    steel.draws[1].color = {1, 1, 1, 1};
    steel.draws[1].material = 1;
    steel.probes = {{.position = {0, -1, -5}, .half = {1.5F, 1.5F, 3}, .environment = kGreen, .intensity = 4000}};
    SceneFrame shown;
    mirror(steel, shown);
    for (SceneFrame* each : {&steel, &shown}) {
        each->clusters = {.tilesX = 1, .tilesY = 1, .slices = 1};
        each->clusters.ranges = {0, 0, 0, 1};
        each->clusters.indices = {0};
    }
    RAWFRAME_EXPECT(
        drawnWith(**framer, **made, steel, kMeshes, &render_scene_gpu::RendererStatistics::probesDrawn, kTextures)
            .has_value());
    steel.probes[0].environment = 0;
    const auto kPixels = drawn(**framer, **made, steel, kMeshes, kTextures);
    RAWFRAME_EXPECT(kPixels.has_value());
    if (kPixels.has_value()) {
        const float kSteel = lightAt(*kPixels, kSide / 2, 26)[1];
        std::printf("steel in a room only the mirror shows %.3f\n", static_cast<double>(kSteel));
        RAWFRAME_EXPECT(kSteel > 0.1F);
    }
}

RAWFRAME_TEST(ALeaningNormalMapTurnsWhatAFloorMirrorsAndDoesNotDarkenIt) {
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
    // Every normal thirty degrees along the floor, (0.5, 0, 0.87) as a
    // normal map holds it: what the floor mirrors is off to that side.
    texture::Texture texel{.format = texture::Format::Rgba8};
    texel.levels.push_back(
        {.width = 1, .height = 1, .bytes = {std::byte{191}, std::byte{128}, std::byte{238}, std::byte{255}}});
    const auto kLeaning = std::make_shared<const texture::Texture>(std::move(texel));
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        return id == 0xdf ? kLeaning : nullptr;
    };
    const auto kDrawn = [&](bool leaning, bool reflecting, bool occluded) {
        SceneFrame frame = hall(reflecting);
        frame.textures = {{}, {}};
        if (leaning) {
            // Its flag that its normal texture bends it.
            frame.materials[1][15] = 16;
            frame.textures[1].normal.id = 0xdf;
        }
        if (!reflecting) {
            // A dull floor, lit from all around, with nothing on it.
            frame.materials[1][3] = 0;
            frame.materials[1][7] = 1;
            frame.draws.pop_back();
            frame.lights.ground = frame.lights.sky;
        }
        frame.occlusion = {.enabled = occluded, .radius = 1, .intensity = 1};
        std::optional<std::vector<std::byte>> pixels;
        for (std::uint64_t index = 0; index < 8; ++index) {
            frame.temporal.jitter = render_scene::temporalJitter(index);
            frame.temporal.history = index > 0;
            pixels = drawn(**framer, **made, frame, kMeshes, kTextures);
        }
        return pixels;
    };
    const auto kFlat = kDrawn(false, true, false);
    const auto kBent = kDrawn(true, true, false);
    const auto kOpen = kDrawn(true, false, false);
    const auto kOccluded = kDrawn(true, false, true);
    RAWFRAME_EXPECT(kFlat.has_value() && kBent.has_value() && kOpen.has_value() && kOccluded.has_value());
    if (!kFlat.has_value() || !kBent.has_value() || !kOpen.has_value() || !kOccluded.has_value()) {
        return;
    }
    // The block's lowest row down the middle, as the test before finds it.
    constexpr std::uint32_t kFoot = 23;
    // The floor's red pixels, from below the block's foot.
    const auto kRed = [](const std::vector<std::byte>& pixels) {
        std::uint32_t count = 0;
        for (std::uint32_t row = kFoot + 4; row < kSide; ++row) {
            count += red(at(pixels, kSide / 2, row)) ? 1 : 0;
        }
        return count;
    };
    const std::array<int, 3> kBefore = at(*kOpen, kSide / 2, kSide - 8);
    const std::array<int, 3> kAfter = at(*kOccluded, kSide / 2, kSide - 8);
    std::printf("red down the middle: flat %u, bent %u; the floor open %d, occluded %d; occluded frames %llu\n",
                kRed(*kFlat),
                kRed(*kBent),
                kBefore[1],
                kAfter[1],
                static_cast<unsigned long long>((*made)->statistics().framesOccluded));
    RAWFRAME_EXPECT(kRed(*kBent) * 2 < kRed(*kFlat));
    RAWFRAME_EXPECT((*made)->statistics().framesOccluded > 0 && kBefore[1] > 60 &&
                    std::abs(kAfter[1] - kBefore[1]) <= 2);
}
