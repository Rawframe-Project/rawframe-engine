#include "rawframe/test/test.h"
#include "rawframe/view/control.h"
#include "rawframe/view/preview.h"
#include "rawframe/view/view.h"
#include "rawframe/world_tooling/window_input.h"

#include <cstdint>
#include <optional>

using namespace rawframe;
using Input = world_tooling::WindowInput;

namespace {

constexpr view::ViewSize kSize{.width = 800, .height = 600};

void lookAtTheOrigin(view::PreviewCamera& camera) {
    camera.look(view::lookingAt({0, 5, 10}, {0, 0, 0}, 1.0F));
}

Input press(std::uint8_t button, float x, float y, std::uint16_t modifiers = 0) {
    return Input{.kind = Input::Kind::Press, .x = x, .y = y, .button = button, .modifiers = modifiers};
}

Input release(std::uint8_t button, float x, float y) {
    return Input{.kind = Input::Kind::Release, .x = x, .y = y, .button = button};
}

Input move(float x, float y, std::uint16_t modifiers = 0) {
    return Input{.kind = Input::Kind::Move, .x = x, .y = y, .modifiers = modifiers};
}

Input key(bool down, std::uint16_t usage) {
    return Input{.kind = down ? Input::Kind::KeyDown : Input::Kind::KeyUp, .usage = usage};
}

} // namespace

RAWFRAME_TEST(ALeftPressPicksAndItsReleaseLetsGoThere) {
    view::PreviewCamera camera;
    lookAtTheOrigin(camera);
    view::PreviewControl control;
    RAWFRAME_EXPECT(!control.take(camera, press(0, 400, 300, 2), kSize));
    RAWFRAME_EXPECT(camera.clicks() == 1 && camera.lastClick().has_value() && camera.clickModifiers() == 2);
    RAWFRAME_EXPECT(!control.take(camera, release(0, 420, 310), kSize));
    RAWFRAME_EXPECT(camera.releases() == 1 && camera.lastRelease().has_value());
    // The pointer lights what it is over, and nothing once it has left.
    RAWFRAME_EXPECT(!control.take(camera, move(100, 100), kSize));
    RAWFRAME_EXPECT(camera.pointing().has_value());
    RAWFRAME_EXPECT(!control.take(camera, Input{.kind = Input::Kind::Leave}, kSize));
    RAWFRAME_EXPECT(!camera.pointing().has_value());
}

RAWFRAME_TEST(AViewNotFlownOrbitsAndZoomsAndTurnsAboutItsEyeWithShift) {
    view::PreviewCamera camera;
    lookAtTheOrigin(camera);
    view::PreviewControl control;
    RAWFRAME_EXPECT(!control.take(camera, press(1, 100, 100), kSize));
    RAWFRAME_EXPECT(!control.take(camera, move(130, 90), kSize));
    RAWFRAME_EXPECT(camera.orbit()[0] == 30 && camera.orbit()[1] == -10);
    // With Shift held, the drag turns the view about its eye.
    RAWFRAME_EXPECT(!control.take(camera, move(140, 90, 1), kSize));
    RAWFRAME_EXPECT(camera.look()[0] == 10);
    RAWFRAME_EXPECT(!control.take(camera, release(1, 140, 90), kSize));
    // The wheel turned toward the author zooms in; nothing is the camera's
    // alone.
    RAWFRAME_EXPECT(!control.take(camera, Input{.kind = Input::Kind::Wheel, .deltaY = -2}, kSize));
    RAWFRAME_EXPECT(camera.wheel() == 2);
}

RAWFRAME_TEST(AFlownViewTakesItsInputAloneAndFliesWhileTheRightButtonTurns) {
    view::PreviewCamera camera;
    lookAtTheOrigin(camera);
    view::PreviewControl control{true};
    constexpr std::uint16_t kW = 0x1A;
    // W alone is the editor's, a tool's key.
    RAWFRAME_EXPECT(!control.take(camera, key(true, kW), kSize));
    RAWFRAME_EXPECT(!camera.steering().forward);
    // Held with the right button, the keys fly the view and the drag turns it.
    RAWFRAME_EXPECT(control.take(camera, press(1, 200, 200), kSize));
    RAWFRAME_EXPECT(control.take(camera, key(true, kW), kSize));
    RAWFRAME_EXPECT(camera.steering().forward);
    RAWFRAME_EXPECT(!control.take(camera, move(210, 195), kSize));
    RAWFRAME_EXPECT(camera.steering().turn[0] == 10 && camera.steering().turn[1] == -5);
    const auto kBefore = camera.looking();
    camera.fly(0.5, kSize.height);
    RAWFRAME_EXPECT(camera.looking().has_value() && kBefore.has_value() && camera.looking()->eye != kBefore->eye);
    // The wheel, with the right button held, sets the speed.
    RAWFRAME_EXPECT(control.take(camera, Input{.kind = Input::Kind::Wheel, .deltaY = -1}, kSize));
    RAWFRAME_EXPECT(camera.steering().speedWheel == 1);
    // Let go, the keys fly no more.
    RAWFRAME_EXPECT(control.take(camera, release(1, 210, 195), kSize));
    RAWFRAME_EXPECT(!camera.steering().forward);
    // A left press still picks in a flown view.
    RAWFRAME_EXPECT(!control.take(camera, press(0, 400, 300), kSize));
    RAWFRAME_EXPECT(camera.clicks() == 1);
}

RAWFRAME_TEST(APreviewNotLookingTakesNothing) {
    view::PreviewCamera camera;
    view::PreviewControl control{true};
    RAWFRAME_EXPECT(!control.take(camera, press(1, 10, 10), kSize));
    RAWFRAME_EXPECT(!control.take(camera, press(0, 10, 10), kSize));
    RAWFRAME_EXPECT(camera.clicks() == 0);
}

RAWFRAME_TEST(APressWithNoPlaceItWasLetGoIsCalledOff) {
    view::PreviewCamera camera;
    lookAtTheOrigin(camera);
    view::PreviewControl control;
    // Nothing held: the pointer gone calls nothing off.
    RAWFRAME_EXPECT(!control.take(camera, Input{.kind = Input::Kind::Leave}, kSize));
    RAWFRAME_EXPECT(camera.calledOff() == 0);
    // Pressed, not yet moved, and the window lost: that press is over.
    RAWFRAME_EXPECT(!control.take(camera, press(0, 400, 300), kSize));
    RAWFRAME_EXPECT(!control.take(camera, Input{.kind = Input::Kind::Leave}, kSize));
    RAWFRAME_EXPECT(camera.calledOff() == 1 && camera.releases() == 0);
    // Let go outside the view: over too, and nothing was let go there.
    RAWFRAME_EXPECT(!control.take(camera, press(0, 400, 300), kSize));
    RAWFRAME_EXPECT(!control.take(camera, release(0, -20, 300), kSize));
    RAWFRAME_EXPECT(camera.calledOff() == 2 && camera.releases() == 0);
    // One let go in the view is not called off by the pointer leaving after.
    RAWFRAME_EXPECT(!control.take(camera, press(0, 400, 300), kSize));
    RAWFRAME_EXPECT(!control.take(camera, release(0, 410, 300), kSize));
    RAWFRAME_EXPECT(!control.take(camera, Input{.kind = Input::Kind::Leave}, kSize));
    RAWFRAME_EXPECT(camera.calledOff() == 2 && camera.releases() == 3);
}

RAWFRAME_TEST(AFlightEndsWhenTheWindowIsLost) {
    view::PreviewCamera camera;
    lookAtTheOrigin(camera);
    constexpr std::uint16_t kW = 0x1A;
    // The right button turning with W held, the middle panning, and Alt
    // with the left orbiting: each ended with no release told.
    view::PreviewControl flown{true};
    RAWFRAME_EXPECT(flown.take(camera, press(1, 200, 200), kSize));
    RAWFRAME_EXPECT(flown.take(camera, key(true, kW), kSize));
    RAWFRAME_EXPECT(flown.take(camera, press(2, 200, 200), kSize));
    RAWFRAME_EXPECT(flown.take(camera, press(0, 200, 200, 4), kSize));
    RAWFRAME_EXPECT(!flown.take(camera, move(210, 200), kSize));
    RAWFRAME_EXPECT(!flown.take(camera, Input{.kind = Input::Kind::Leave}, kSize));
    RAWFRAME_EXPECT(!camera.steering().forward);
    const view::Steering kLeft = camera.steering();
    RAWFRAME_EXPECT(kLeft.turn[0] == 10 && kLeft.pan[0] == 10 && kLeft.orbit[0] == 10);
    // Back over the view with no button held, it turns nothing.
    RAWFRAME_EXPECT(!flown.take(camera, move(300, 260), kSize));
    RAWFRAME_EXPECT(camera.steering().turn == kLeft.turn && camera.steering().pan == kLeft.pan &&
                    camera.steering().orbit == kLeft.orbit);
    // Nor does a view not flown orbit.
    view::PreviewControl orbiting;
    const auto kBefore = camera.orbit();
    RAWFRAME_EXPECT(!orbiting.take(camera, press(1, 200, 200), kSize));
    RAWFRAME_EXPECT(!orbiting.take(camera, Input{.kind = Input::Kind::Leave}, kSize));
    RAWFRAME_EXPECT(!orbiting.take(camera, move(300, 260), kSize));
    RAWFRAME_EXPECT(camera.orbit() == kBefore);
}
