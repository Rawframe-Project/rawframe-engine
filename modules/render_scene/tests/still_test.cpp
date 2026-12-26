// Whether a view's frames draw the same picture: what changes with
// time alone leaves it still, anything drawn otherwise does not; a frame
// that moves with time is never still; and a temporal resolve or an
// adapting exposure waits until it has settled.

#include "rawframe/render_scene/still.h"
#include "rawframe/test/test.h"

#include <memory>

using namespace rawframe;
using namespace rawframe::render_scene;

namespace {

SceneFrame aFrame(double seconds) {
    SceneFrame frame;
    frame.time = {seconds, seconds - (1.0 / 60.0)};
    frame.eye = {0, 2, 5};
    frame.temporal.jitter = {0.25F * static_cast<float>(seconds), 0};
    frame.draws.push_back(SceneDraw{.mesh = 1, .material = 0});
    frame.materials.push_back(noMaterial());
    frame.programs.resize(1);
    return frame;
}

} // namespace

RAWFRAME_TEST(AFrameThatChangesWithTimeAloneStandsStill) {
    Stillness stillness;
    RAWFRAME_EXPECT(!stillness.still(aFrame(1), true));
    RAWFRAME_EXPECT(stillness.still(aFrame(2), true) && stillness.still(aFrame(3), true) && stillness.stood() == 2);
    // So does one that moves where the view does not see it.
    SceneFrame behind = aFrame(3);
    behind.named.push_back({.mesh = 2, .size = 0.5F});
    RAWFRAME_EXPECT(stillness.still(behind, true) && stillness.stood() == 3);
    // A model moved, or the eye: drawn again, and counted afresh.
    SceneFrame moved = aFrame(4);
    moved.draws[0].model[12] = 1;
    RAWFRAME_EXPECT(!stillness.still(moved, true) && stillness.stood() == 0);
    RAWFRAME_EXPECT(stillness.still(moved, true));
    SceneFrame looked = moved;
    looked.eye[0] = 1;
    RAWFRAME_EXPECT(!stillness.still(looked, true));
}

RAWFRAME_TEST(AFrameThatMovesWithTimeIsNeverStill) {
    // An emitter's particles, a post process, a model drawn with a program
    // material (which may read the World's time), or stars that flicker.
    SceneFrame emitting = aFrame(1);
    emitting.particles.emitters.emplace_back();
    SceneFrame processed = aFrame(1);
    processed.postProcesses.emplace_back();
    SceneFrame programmed = aFrame(1);
    programmed.programs[0] = std::make_shared<const material::ProgramMaterial>();
    SceneFrame starry = aFrame(1);
    starry.stars = {.luminance = 1, .side = 9, .twinkle = 0.5F};
    // One that only casts, whose program moves its vertices.
    material::ProgramMaterial swaying;
    swaying.moves = true;
    SceneFrame shaded = aFrame(1);
    shaded.programs.push_back(std::make_shared<const material::ProgramMaterial>(swaying));
    shaded.shadows.casters.push_back({.material = 1});
    // And one that lets light through, which its shadow is cut by.
    material::ProgramMaterial glass;
    glass.transmits = true;
    SceneFrame paned = aFrame(1);
    paned.programs.push_back(std::make_shared<const material::ProgramMaterial>(glass));
    paned.shadows.casters.push_back({.material = 1});
    for (const SceneFrame& kFrame : {emitting, processed, programmed, shaded, paned, starry}) {
        Stillness stillness;
        RAWFRAME_EXPECT(movesWithTime(kFrame));
        for (int frame = 0; frame < 4; ++frame) {
            RAWFRAME_EXPECT(!stillness.still(kFrame, true));
        }
    }
    // A program the game has that nothing draws moves nothing, nor does one
    // that only works out the color of what casts; a trail's or beam's points
    // are the frame's own.
    SceneFrame unused = aFrame(1);
    unused.programs.push_back(std::make_shared<const material::ProgramMaterial>());
    unused.shadows.casters.push_back({.material = 1});
    unused.particles.ribbons.emplace_back();
    RAWFRAME_EXPECT(!movesWithTime(unused));
}

RAWFRAME_TEST(AnEditedWorldStandsWhileTimeAloneMovesIt) {
    // An editor's edited World, its emitters, post processes, and
    // program materials moving with time alone, stands; a change of its
    // own still draws.
    SceneFrame frame = aFrame(1);
    frame.particles.emitters.emplace_back();
    frame.postProcesses.emplace_back();
    frame.programs[0] = std::make_shared<const material::ProgramMaterial>();
    Stillness stillness;
    stillness.holdTime(true);
    RAWFRAME_EXPECT(!stillness.still(frame, true));
    for (int at = 2; at < 5; ++at) {
        SceneFrame later = frame;
        later.time = {static_cast<double>(at), at - (1.0 / 60.0)};
        later.particles.records.resize(static_cast<std::size_t>(at));
        RAWFRAME_EXPECT(stillness.still(later, true));
    }
    SceneFrame moved = frame;
    moved.eye = {1, 2, 5};
    RAWFRAME_EXPECT(!stillness.still(moved, true));
    // The wind its document names is a change, how far it carried the gusts
    // is not.
    RAWFRAME_EXPECT(stillness.still(moved, true));
    SceneFrame blown = moved;
    blown.wind[0].drift = {4, 0};
    blown.wind[1].drift = {3, 0};
    RAWFRAME_EXPECT(stillness.still(blown, true));
    blown.wind[0].velocity = {12, 0};
    RAWFRAME_EXPECT(!stillness.still(blown, true));
    blown.wind[1].velocity = {12, 0};
    RAWFRAME_EXPECT(!stillness.still(blown, true) && stillness.still(blown, true));
}

RAWFRAME_TEST(AResolvingOrAdaptingFrameWaitsUntilItSettles) {
    const auto kStoodAfter = [](SceneFrame frame) {
        Stillness stillness;
        for (int at = 0; at < 1000; ++at) {
            frame.time[0] += 1.0 / 60.0;
            if (stillness.still(frame, true)) {
                return at;
            }
        }
        return -1;
    };
    SceneFrame resolving = aFrame(1);
    resolving.temporal.enabled = true;
    SceneFrame adapting = aFrame(1);
    adapting.metering.enabled = true;
    adapting.metering.elapsed = 1.0F / 60.0F;
    // A device drawing four frames a second steps the exposure a quarter
    // of a second each.
    SceneFrame slow = adapting;
    slow.metering.elapsed = 0.25F;
    RAWFRAME_EXPECT(kStoodAfter(aFrame(1)) == 1);
    RAWFRAME_EXPECT(kStoodAfter(resolving) == 32);
    // A mirror that rests may be told to come back by the frames that stood.
    SceneFrame resting = aFrame(1);
    resting.mirrorsAsked = {{.rests = true}};
    RAWFRAME_EXPECT(kStoodAfter(resting) == 8);
    RAWFRAME_EXPECT(kStoodAfter(adapting) >= 179 && kStoodAfter(adapting) <= 181);
    RAWFRAME_EXPECT(kStoodAfter(slow) == 12);
    // An exposure that takes no step, and an edited World's, are not waited
    // for.
    SceneFrame stepless = adapting;
    stepless.metering.elapsed = 0;
    RAWFRAME_EXPECT(kStoodAfter(stepless) == 1);
    Stillness held;
    held.holdTime(true);
    RAWFRAME_EXPECT(!held.still(adapting, true) && held.still(adapting, true));
}

RAWFRAME_TEST(AFrameTheDeviceCouldNotDrawWholeHasNotStood) {
    // The same frame, its uploads unfinished: drawn again each time, and
    // counted from the first drawn whole.
    Stillness stillness;
    for (int at = 1; at < 5; ++at) {
        RAWFRAME_EXPECT(!stillness.still(aFrame(at), false));
    }
    RAWFRAME_EXPECT(stillness.still(aFrame(5), true));
    // Something it draws arrived since: drawn again.
    RAWFRAME_EXPECT(!stillness.still(aFrame(6), false) && stillness.stood() == 0);
    RAWFRAME_EXPECT(stillness.still(aFrame(7), true));
}
