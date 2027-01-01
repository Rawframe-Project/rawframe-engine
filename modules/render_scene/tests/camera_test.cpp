// A camera's effects made sound before a frame uses them: its metering,
// grade and tonemapper, screen-space
// reflections, motion blur, depth of field, contact shadows, bloom, and
// ambient occlusion, and its post processes in its order.

#include "rawframe/render_scene/scene.h"
#include "rawframe/test/test.h"
#include "scene_rig.h"

#include <cmath>
#include <limits>
#include <numbers>

using namespace rawframe;
using namespace rawframe::render_scene;
using namespace rawframe::render_scene::test_rig;

RAWFRAME_TEST(AMeteredCameraIsMadeSound) {
    Rig rig;
    SceneCamera camera{.fovY = 1, .near = 0.1F, .aspect = 1};
    RAWFRAME_EXPECT(!rig.frame(camera).metering.enabled);
    // A negative rate, fractions and a middle's weight past one, and
    // a long pause: stopped, clamped, and cut to a quarter second; the first metered frame goes
    // at once to what it measures, the next at the rates, and one after
    // the eye cuts away at once again.
    camera.metering = AutoExposure{.minimum = 8,
                                   .maximum = 16,
                                   .brighten = -1,
                                   .darken = 2,
                                   .compensation = 1,
                                   .low = 0.9F,
                                   .high = 1.5F,
                                   .centered = 2};
    camera.elapsed = 3;
    const SceneMetering kMetering = rig.frame(camera).metering;
    RAWFRAME_EXPECT(kMetering.enabled && kMetering.settings.minimum == 8 && kMetering.settings.maximum == 16 &&
                    kMetering.settings.brighten == 0 && kMetering.settings.darken == 2 &&
                    kMetering.settings.low == 0.9F && kMetering.settings.high == 1 && kMetering.elapsed == 0.25F &&
                    kMetering.settings.centered == 1 && kMetering.snap);
    RAWFRAME_EXPECT(!rig.frame(camera).metering.snap);
    camera.eye = {0, 0, 40};
    RAWFRAME_EXPECT(rig.frame(camera).metering.snap);
    RAWFRAME_EXPECT(!rig.frame(camera).metering.snap);
    // A meter not yet set, all nought, or with its bounds out of order,
    // meters nothing.
    SceneCamera unset = camera;
    unset.metering = AutoExposure{};
    RAWFRAME_EXPECT(!rig.frame(unset).metering.enabled);
    unset.metering = AutoExposure{.minimum = 16, .maximum = 8, .high = 1};
    RAWFRAME_EXPECT(!rig.frame(unset).metering.enabled);
    // A value not finite meters nothing.
    camera.metering->compensation = std::numeric_limits<float>::quiet_NaN();
    RAWFRAME_EXPECT(!rig.frame(camera).metering.enabled);
}

RAWFRAME_TEST(ACamerasGradeAndTonemapperAreMadeSound) {
    // Neutral: the balance is the identity, and the rest passes light on.
    const SceneGrading kNeutral = gradingOf(Grading{});
    RAWFRAME_EXPECT(kNeutral.enabled && kNeutral.table == 0);
    // A grading table passes through to be looked up.
    RAWFRAME_EXPECT(gradingOf(Grading{.table = 0x7a}).table == 0x7a);
    for (std::size_t at = 0; at < 9; ++at) {
        RAWFRAME_EXPECT(near(kNeutral.balance[at], at % 4 == 0 ? 1.0F : 0.0F, 2e-3F));
    }
    // Warmer: white comes out redder than blue; cooler, bluer; a tint
    // above nought lowers green.
    const auto kWhiteOf = [](const SceneGrading& grade) {
        std::array<float, 3> out{};
        for (std::size_t row = 0; row < 3; ++row) {
            out[row] = grade.balance[row * 3] + grade.balance[(row * 3) + 1] + grade.balance[(row * 3) + 2];
        }
        return out;
    };
    const std::array<float, 3> kWarm = kWhiteOf(gradingOf(Grading{.temperature = 1}));
    const std::array<float, 3> kCool = kWhiteOf(gradingOf(Grading{.temperature = -1}));
    const std::array<float, 3> kMagenta = kWhiteOf(gradingOf(Grading{.tint = 1}));
    std::printf("warm %f %f %f cool %f %f %f magenta %f %f %f\n",
                kWarm[0],
                kWarm[1],
                kWarm[2],
                kCool[0],
                kCool[1],
                kCool[2],
                kMagenta[0],
                kMagenta[1],
                kMagenta[2]);
    RAWFRAME_EXPECT(kWarm[0] > kWarm[2] && kCool[2] > kCool[0] && kMagenta[1] < kMagenta[0] &&
                    kMagenta[1] < kMagenta[2]);
    // One below nought takes the daylight of 3,941 kelvins for white, a hundred
    // mireds warmer than 6,504: that light, its color by CIE 15's curve, comes
    // out grey.
    const SceneGrading kTaken = gradingOf(Grading{.temperature = -1});
    constexpr std::array<float, 3> kLight = {1.4042F, 0.9321F, 0.4817F};
    for (std::size_t row = 0; row < 3; ++row) {
        const float kSeen = (kTaken.balance[row * 3] * kLight[0]) + (kTaken.balance[(row * 3) + 1] * kLight[1]) +
                            (kTaken.balance[(row * 3) + 2] * kLight[2]);
        RAWFRAME_EXPECT(near(kSeen, 1, 5e-3F));
    }
    // Not yet set (all nought), or not finite: no grade; a negative
    // saturation is none.
    RAWFRAME_EXPECT(!gradingOf(Grading{.powerR = 0, .powerG = 0, .powerB = 0}).enabled &&
                    !gradingOf(std::nullopt).enabled);
    RAWFRAME_EXPECT(!gradingOf(Grading{.slopeG = std::numeric_limits<float>::infinity()}).enabled);
    RAWFRAME_EXPECT(gradingOf(Grading{.saturation = -2}).saturation == 0);
    // A camera's grade reaches its frame.
    Rig rig;
    SceneCamera camera{.fovY = 1, .near = 0.1F, .aspect = 1};
    RAWFRAME_EXPECT(!rig.frame(camera).grading.enabled);
    camera.grading = Grading{.slopeR = 2};
    const SceneGrading kGraded = rig.frame(camera).grading;
    RAWFRAME_EXPECT(kGraded.enabled && kGraded.slope[0] == 2);
    // The camera's tonemapper, the default for a number outside the set.
    RAWFRAME_EXPECT(rig.frame(camera).tonemapper == Tonemapper::Natural);
    camera.tonemapper = 1;
    RAWFRAME_EXPECT(rig.frame(camera).tonemapper == Tonemapper::PbrNeutral);
    camera.tonemapper = 2;
    RAWFRAME_EXPECT(rig.frame(camera).tonemapper == Tonemapper::Linear);
    camera.tonemapper = 4;
    RAWFRAME_EXPECT(rig.frame(camera).tonemapper == Tonemapper::Agx);
    camera.tonemapper = 7;
    RAWFRAME_EXPECT(rig.frame(camera).tonemapper == Tonemapper::Natural);
}

RAWFRAME_TEST(ACamerasScreenSpaceReflectionsAreMadeSound) {
    RAWFRAME_EXPECT(!reflectionsOf(std::nullopt).enabled &&
                    !reflectionsOf(ScreenSpaceReflections{.distance = 0}).enabled &&
                    !reflectionsOf(ScreenSpaceReflections{.distance = std::nanf("")}).enabled);
    const SceneScreenReflections kAsked = reflectionsOf(ScreenSpaceReflections{.distance = 20});
    RAWFRAME_EXPECT(kAsked.enabled && kAsked.distance == 20 &&
                    reflectionsOf(ScreenSpaceReflections{.distance = 1000}).distance == 100 &&
                    reflectionsOf(ScreenSpaceReflections{.distance = 0.01F}).distance == 0.1F);
    Rig rig;
    RAWFRAME_EXPECT(rig.frame({.reflections = ScreenSpaceReflections{.distance = 5}}).reflections.enabled &&
                    !rig.frame({}).reflections.enabled);
}

RAWFRAME_TEST(ACamerasMotionBlurIsMadeSound) {
    RAWFRAME_EXPECT(!motionBlurOf(std::nullopt).enabled && !motionBlurOf(MotionBlur{.shutter = 0}).enabled &&
                    !motionBlurOf(MotionBlur{.shutter = -1}).enabled &&
                    !motionBlurOf(MotionBlur{.shutter = std::nanf("")}).enabled);
    const SceneMotionBlur kAsked = motionBlurOf(MotionBlur{.shutter = 0.5F});
    RAWFRAME_EXPECT(kAsked.enabled && kAsked.shutter == 0.5F && motionBlurOf(MotionBlur{.shutter = 4}).shutter == 1);
    Rig rig;
    RAWFRAME_EXPECT(rig.frame({.motionBlur = MotionBlur{.shutter = 0.5F}}).motionBlur.enabled &&
                    !rig.frame({}).motionBlur.enabled);
}

RAWFRAME_TEST(ACamerasDepthOfFieldIsMadeSound) {
    RAWFRAME_EXPECT(!depthOfFieldOf(std::nullopt).enabled &&
                    !depthOfFieldOf(DepthOfField{.focus = 0, .aperture = 2}).enabled &&
                    !depthOfFieldOf(DepthOfField{.focus = 5, .aperture = 0}).enabled &&
                    !depthOfFieldOf(DepthOfField{.focus = std::nanf(""), .aperture = 2}).enabled &&
                    !depthOfFieldOf(DepthOfField{.focus = 5, .aperture = std::nanf("")}).enabled);
    const SceneDepthOfField kAsked = depthOfFieldOf(DepthOfField{.focus = 5, .aperture = 2.8F});
    RAWFRAME_EXPECT(kAsked.enabled && kAsked.focus == 5 && kAsked.aperture == 2.8F);
    const SceneDepthOfField kFar = depthOfFieldOf(DepthOfField{.focus = 1e6F, .aperture = 0.1F});
    RAWFRAME_EXPECT(kFar.focus == 10'000 && kFar.aperture == 0.5F);
    Rig rig;
    RAWFRAME_EXPECT(rig.frame({.depthOfField = DepthOfField{.focus = 5, .aperture = 2}}).depthOfField.enabled &&
                    !rig.frame({}).depthOfField.enabled);
}

RAWFRAME_TEST(ACamerasContactShadowsAreMadeSound) {
    RAWFRAME_EXPECT(!contactShadowsOf(std::nullopt).enabled && !contactShadowsOf(ContactShadows{.length = 0}).enabled &&
                    !contactShadowsOf(ContactShadows{.length = std::nanf("")}).enabled);
    const SceneContactShadows kAsked = contactShadowsOf(ContactShadows{.length = 0.5F});
    RAWFRAME_EXPECT(kAsked.enabled && kAsked.length == 0.5F &&
                    contactShadowsOf(ContactShadows{.length = 100}).length == 10 &&
                    contactShadowsOf(ContactShadows{.length = 0.001F}).length == 0.01F);
    Rig rig;
    RAWFRAME_EXPECT(rig.frame({.contactShadows = ContactShadows{.length = 0.5F}}).contactShadows.enabled &&
                    !rig.frame({}).contactShadows.enabled);
}

RAWFRAME_TEST(ACamerasBloomIsMadeSound) {
    RAWFRAME_EXPECT(!bloomOf(std::nullopt).enabled && !bloomOf(Bloom{.intensity = 0}).enabled &&
                    !bloomOf(Bloom{.intensity = std::nanf("")}).enabled &&
                    !bloomOf(Bloom{.intensity = 1, .threshold = std::numeric_limits<float>::infinity()}).enabled);
    const SceneBloom kAsked = bloomOf(Bloom{.intensity = 0.15F, .threshold = -1});
    RAWFRAME_EXPECT(kAsked.enabled && kAsked.intensity == 0.15F && kAsked.threshold == 0 &&
                    bloomOf(Bloom{.intensity = 3}).intensity == 1);
    Rig rig;
    RAWFRAME_EXPECT(rig.frame({.bloom = Bloom{.intensity = 0.2F}}).bloom.enabled && !rig.frame({}).bloom.enabled);
}

RAWFRAME_TEST(ACamerasLocalExposureIsMadeSound) {
    RAWFRAME_EXPECT(!localExposureOf(std::nullopt).enabled && !localExposureOf(LocalExposure{}).enabled &&
                    !localExposureOf(LocalExposure{.shadows = std::nanf(""), .highlights = 0.5F}).enabled);
    RAWFRAME_EXPECT(localExposureOf(LocalExposure{.shadows = 3, .highlights = -1}) ==
                    (SceneLocalExposure{.enabled = true, .shadows = kMostLocalExposure, .highlights = 0}));
    Rig rig;
    RAWFRAME_EXPECT(rig.frame({.localExposure = LocalExposure{.highlights = 0.5F}}).localExposure.enabled &&
                    !rig.frame({}).localExposure.enabled);
}

RAWFRAME_TEST(ACamerasAmbientOcclusionIsMadeSound) {
    RAWFRAME_EXPECT(!occlusionOf(std::nullopt).enabled);
    const SceneOcclusion kAsked = occlusionOf(AmbientOcclusion{.radius = 0.5F, .intensity = 1.5F});
    RAWFRAME_EXPECT(kAsked.enabled && kAsked.radius == 0.5F && kAsked.intensity == 1.5F);
    // Out of range, kept in it; not finite, or not above nought, none.
    const SceneOcclusion kFar = occlusionOf(AmbientOcclusion{.radius = 50, .intensity = 9});
    RAWFRAME_EXPECT(kFar.enabled && kFar.radius == 10 && kFar.intensity == 4);
    RAWFRAME_EXPECT(!occlusionOf(AmbientOcclusion{.radius = 0, .intensity = 1}).enabled &&
                    !occlusionOf(AmbientOcclusion{.radius = 1, .intensity = -1}).enabled &&
                    !occlusionOf(AmbientOcclusion{.radius = std::nanf(""), .intensity = 1}).enabled);
    // A camera that asks has it in its frame.
    Rig rig;
    RAWFRAME_EXPECT(rig.frame({.occlusion = AmbientOcclusion{.radius = 1, .intensity = 1}}).occlusion.enabled &&
                    !rig.frame({}).occlusion.enabled);
}

RAWFRAME_TEST(ACamerasPostProcessesRunInItsOrder) {
    // The game's two post processes, a warm one and a fade.
    material::PostProcess warm{.insertion = material::Insertion::BeforeTonemap, .scene = {1, 0.9F, 0.8F}};
    warm.constant[3] = 1;
    const material::PostProcess kFade{.constant = {0, 0, 0, 1}};
    const auto kSchema = registry();
    auto scene =
        *Scene::create(*kSchema,
                       {.models = {kModelId},
                        .postProcesses = {{.id = 0xa1, .insertion = warm.insertion, .blob = material::blobOf(warm)},
                                          {.id = 0xa2, .insertion = kFade.insertion, .blob = material::blobOf(kFade)}},
                        .limits = {.maximumPostProcesses = 3}});
    SceneCamera camera;
    camera.postProcesses = {{.material = 0, .weight = 1},
                            {.material = 0xa2, .weight = 0.25F},
                            {.material = 0xbad, .weight = 1},
                            {.material = 0xa1, .weight = 0},
                            {.material = 0xa1, .weight = std::numeric_limits<float>::quiet_NaN()},
                            {.material = 0xa1, .weight = 3},
                            {.material = 0xa2, .weight = 1},
                            {.material = 0xa2, .weight = 1}};
    world::World world{kSchema};
    scene->extract(world);
    const SceneFrame& kFrame = scene->queue(camera);
    // The fade at a quarter, the warmth at most whole, the fade again; the
    // unknown, the NaN, and the one past the limit left out; material
    // nought and the one at nought run nothing.
    RAWFRAME_EXPECT(kFrame.postProcesses.size() == 3 && kFrame.postProcessesLeftOut == 3);
    if (kFrame.postProcesses.size() == 3) {
        RAWFRAME_EXPECT(kFrame.postProcesses[0].weight == 0.25F &&
                        kFrame.postProcesses[0].insertion == material::Insertion::AfterTonemap &&
                        kFrame.postProcesses[0].blob[3] == 1);
        RAWFRAME_EXPECT(kFrame.postProcesses[1].weight == 1 &&
                        kFrame.postProcesses[1].insertion == material::Insertion::BeforeTonemap &&
                        kFrame.postProcesses[1].blob[5] == 0.9F);
        RAWFRAME_EXPECT(kFrame.postProcesses[2].blob == material::blobOf(kFade));
    }
    // Read again: the warmth made cooler and moved past the
    // tonemapper, the fade gone; the frames from the next run the new
    // warmth, and the fade is left out as unknown.
    material::PostProcess cool = warm;
    cool.insertion = material::Insertion::AfterTonemap;
    cool.scene = {0.8F, 0.9F, 1};
    scene->replaceMaterials({}, {{.id = 0xa1, .insertion = cool.insertion, .blob = material::blobOf(cool)}});
    scene->extract(world);
    camera.postProcesses = {{.material = 0xa1, .weight = 1}, {.material = 0xa2, .weight = 1}};
    const SceneFrame& kAgain = scene->queue(camera);
    RAWFRAME_EXPECT(kAgain.postProcesses.size() == 1 && kAgain.postProcessesLeftOut == 1);
    if (kAgain.postProcesses.size() == 1) {
        RAWFRAME_EXPECT(kAgain.postProcesses[0].insertion == material::Insertion::AfterTonemap &&
                        kAgain.postProcesses[0].blob == material::blobOf(cool));
    }
}

RAWFRAME_TEST(AFixedCameraStaysPutWhereverItsPlayerIs) {
    // A following camera is placed from its entity's pose; a fixed one
    // is its offsets in the World, whatever the pose, or none.
    const physics3d::Pose3D kPose{.x = 7, .y = 1, .z = -3};
    Camera camera{.offsetX = 0, .offsetY = 42, .offsetZ = 36};
    const auto kEyeOf = [&camera](const physics3d::Pose3D* pose) {
        return placeOf(camera, pose).value_or(CameraPlace{}).eye;
    };
    RAWFRAME_EXPECT((kEyeOf(&kPose) == std::array<double, 3>{7, 43, 33}));
    RAWFRAME_EXPECT(!placeOf(camera, nullptr).has_value());
    camera.anchor = kCameraFixed;
    RAWFRAME_EXPECT((kEyeOf(&kPose) == std::array<double, 3>{0, 42, 36}));
    RAWFRAME_EXPECT((kEyeOf(nullptr) == std::array<double, 3>{0, 42, 36}));
}

RAWFRAME_TEST(ACameraLeansAndRidesInTheTurnOfWhatItIsOn) {
    const auto kNear = [](double value, double expected) {
        return std::abs(value - expected) < 1e-5;
    };
    const auto kUpOf = [](const CameraPlace& place) {
        const CameraMatrices kMade =
            matricesOf(SceneCamera{.yaw = place.yaw, .pitch = place.pitch, .orientation = place.orientation});
        return std::array<float, 3>{kMade.view[1], kMade.view[5], kMade.view[9]};
    };
    constexpr float kQuarter = std::numbers::pi_v<float> / 2;
    const float kHalf = std::sqrt(0.5F);
    // Upright it is told by its yaw and pitch alone; its head leans to its
    // right, here the World's X.
    Camera camera{.offsetX = 0, .offsetY = 2, .offsetZ = 1, .yaw = 0, .anchor = kCameraFixed};
    const CameraPlace kUpright = placeOf(camera, nullptr).value_or(CameraPlace{});
    RAWFRAME_EXPECT(!kUpright.orientation.has_value());
    camera.roll = kQuarter;
    const std::array<float, 3> kLeaned = kUpOf(placeOf(camera, nullptr).value_or(CameraPlace{}));
    RAWFRAME_EXPECT(kNear(kLeaned[0], 1) && kNear(kLeaned[1], 0) && kNear(kLeaned[2], 0));
    // On a deck that lies on its left side: what is above the deck's middle is
    // beside it, and the eye lies with it.
    camera = {.offsetY = 2, .offsetZ = 1, .anchor = kCameraRide};
    const physics3d::Pose3D kDeck{.x = 7, .y = 1, .z = -3, .qx = 0, .qy = 0, .qz = kHalf, .qw = kHalf};
    const CameraPlace kLying = placeOf(camera, &kDeck).value_or(CameraPlace{});
    const std::array<float, 3> kOver = kUpOf(kLying);
    RAWFRAME_EXPECT(kNear(kLying.eye[0], 5) && kNear(kLying.eye[1], 1) && kNear(kLying.eye[2], -2));
    RAWFRAME_EXPECT(kNear(kOver[0], -1) && kNear(kOver[1], 0) && kNear(kOver[2], 0));
    // A turned one turns the way the eye looks, which a headset's play space
    // goes by: its picture leans no more than the head does.
    camera.yaw = 0.3F;
    const physics3d::Pose3D kTurned{.qx = 0, .qy = std::sin(0.5F), .qz = 0, .qw = std::cos(0.5F)};
    const CameraPlace kAhead = placeOf(camera, &kTurned).value_or(CameraPlace{});
    RAWFRAME_EXPECT(kNear(kAhead.yaw, 1.3) && kNear(kAhead.pitch, 0));
    // A pose whose rotation is all noughts has none.
    const physics3d::Pose3D kUnturned{.x = 7, .qx = 0, .qy = 0, .qz = 0, .qw = 0};
    const CameraPlace kStill = placeOf(camera, &kUnturned).value_or(CameraPlace{});
    RAWFRAME_EXPECT(kNear(kStill.eye[0], 7) && kNear(kStill.eye[1], 2) && kNear(kStill.yaw, 0.3));
    RAWFRAME_EXPECT(!placeOf(camera, nullptr).has_value());
}

RAWFRAME_TEST(AHeadsetsEyeSeesFromItsPoseInThePlaySpace) {
    // The player's camera is the play space's origin and heading: a
    // quarter turn, so the headset's forward (-Z) looks along -X, and its
    // place is turned with it; the camera's pitch is not the head's.
    const SceneCamera kPlayer{.eye = {10, 2, 5}, .yaw = std::numbers::pi_v<float> / 2, .pitch = -0.4F, .fovY = 1};
    const view::HeadsetEye kEye{.position = {0.1F, 1.6F, -0.2F},
                                .angleLeft = -0.5F,
                                .angleRight = 0.5F,
                                .angleUp = 0.6F,
                                .angleDown = -0.6F,
                                .width = 100,
                                .height = 80};
    const auto kView = eyeViewOf(kPlayer, kEye);
    RAWFRAME_EXPECT(kView.has_value());
    if (!kView.has_value()) {
        return;
    }
    const auto kNear = [](double value, double expected) {
        return std::abs(value - expected) < 1e-4;
    };
    RAWFRAME_EXPECT(kNear(kView->camera.eye[0], 9.8) && kNear(kView->camera.eye[1], 3.6) &&
                    kNear(kView->camera.eye[2], 4.9));
    // The view matrix's third row is the eye's backward: +X.
    const CameraMatrices kMatrices = matricesOf(kView->camera);
    RAWFRAME_EXPECT(kNear(kMatrices.view[2], 1) && kNear(kMatrices.view[6], 0) && kNear(kMatrices.view[10], 0));
    // A field as wide each way: drawn at the image's size, over all of it.
    RAWFRAME_EXPECT(kView->width == 100 && kView->height == 80);
    RAWFRAME_EXPECT(kNear(kView->viewport[0], 0) && kNear(kView->viewport[1], 0) && kNear(kView->viewport[2], 100) &&
                    kNear(kView->viewport[3], 80));
    RAWFRAME_EXPECT(kNear(kView->camera.fovY, 1.2) && kNear(kView->camera.aspect, std::tan(0.5) / std::tan(0.6)));
}

RAWFRAME_TEST(AnEyesNarrowerSideOverhangsItsImage) {
    // A lens that sees farther to the left than to the right: the
    // picture is drawn as wide to the right as to the left, its left edge
    // on the image's and its right past it; the vertical as wide as the
    // image.
    const auto kNear = [](double value, double expected) {
        return std::abs(value - expected) < 1e-3;
    };
    const SceneCamera kPlayer{.fovY = 1};
    const view::HeadsetEye kWideLeft{
        .angleLeft = -0.8F, .angleRight = 0.4F, .angleUp = 0.6F, .angleDown = -0.6F, .width = 200, .height = 100};
    const auto kLeftward = eyeViewOf(kPlayer, kWideLeft);
    RAWFRAME_EXPECT(kLeftward.has_value());
    if (!kLeftward.has_value()) {
        return;
    }
    const double kSpan = std::tan(0.8) + std::tan(0.4);
    RAWFRAME_EXPECT(kNear(kLeftward->viewport[0], 0) && kNear(kLeftward->viewport[2], 2 * std::tan(0.8) / kSpan * 200));
    RAWFRAME_EXPECT(kLeftward->width == static_cast<std::uint32_t>(std::ceil(2 * std::tan(0.8) / kSpan * 200)));
    RAWFRAME_EXPECT(kNear(kLeftward->viewport[1], 0) && kNear(kLeftward->viewport[3], 100));
    // Mirrored, the picture's left edge lies before the image's.
    const view::HeadsetEye kWideRight{
        .angleLeft = -0.4F, .angleRight = 0.8F, .angleUp = 0.6F, .angleDown = -0.6F, .width = 200, .height = 100};
    const auto kRightward = eyeViewOf(kPlayer, kWideRight);
    RAWFRAME_EXPECT(kRightward.has_value() && kRightward->viewport[0] < 0 &&
                    kNear(kRightward->viewport[0] + kRightward->viewport[2], 200));
    // A rolled head rolls the eye: a quarter turn about its forward puts
    // its right where up was.
    view::HeadsetEye rolled = kWideLeft;
    rolled.orientation = {0, 0, std::sin(std::numbers::pi_v<float> / 4), std::cos(std::numbers::pi_v<float> / 4)};
    const auto kRolled = eyeViewOf(kPlayer, rolled);
    RAWFRAME_EXPECT(kRolled.has_value() && kNear(matricesOf(kRolled->camera).view[4], 1));
    // An eye that sees nothing, or has no image, has no view.
    view::HeadsetEye blind = kWideLeft;
    blind.angleRight = -0.9F;
    RAWFRAME_EXPECT(!eyeViewOf(kPlayer, blind).has_value());
    view::HeadsetEye imageless = kWideLeft;
    imageless.width = 0;
    RAWFRAME_EXPECT(!eyeViewOf(kPlayer, imageless).has_value());
}
