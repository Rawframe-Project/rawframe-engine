// The contract tests, on the headless test platform: the two-phase
// close with a refusal, requests answered after the notifications they
// caused and superseded when replaced, stale ids refused, input reset on
// focus loss, raw input and drops carried whole, a file dialog's choice
// with a file that is no path given without it, an icon past its bounds
// refused as over the limit, gamepads about no window, a program whose
// start fails, and the seam's window side: a surface generation's handles
// given once, none while the surface is lost, and its display's facts as
// the platform tells them.

#include "rawframe/test/test.h"
#include "rawframe/window/errors.h"
#include "rawframe/window/surfaces.h"
#include "rawframe/window/testing.h"
#include "rawframe/window/windows.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::window;

namespace {

/// A program that opens one window, drains every frame's records into
/// `events`, and after frame i runs step i; it stops when the steps run
/// out. What a step posts or asks is answered in the next frame.
class Script final : public Program {
public:
    using Step = std::function<void(Windows&, Script&)>;

    explicit Script(std::vector<Step> steps) : steps_(std::move(steps)) {
    }

    result::Status start(Windows& windows) override {
        if (failStart) {
            return result::fail(
                result::ErrorClass::FailedPrecondition, kWindowDomain, code(WindowError::State), "refused");
        }
        RAWFRAME_TRY_ASSIGN(window, windows.create(WindowSettings{.title = "Rawframe"}));
        return {};
    }

    FrameOutcome frame(Windows& windows) override {
        while (std::optional<Event> event = windows.next()) {
            events.push_back(std::move(*event));
        }
        if (frames_ == steps_.size()) {
            return FrameOutcome::Stop;
        }
        steps_[frames_++](windows, *this);
        return FrameOutcome::Continue;
    }

    void stop(Windows& /*windows*/, const result::Status& status) override {
        stopped = true;
        stoppedWell = status.has_value();
    }

    [[nodiscard]] std::size_t count(EventKind kind) const {
        return static_cast<std::size_t>(std::ranges::count(events, kind, &Event::kind));
    }

    /// The position of the first record of a kind at or after `from`.
    [[nodiscard]] std::size_t find(EventKind kind, std::size_t from = 0) const {
        for (std::size_t index = from; index < events.size(); ++index) {
            if (events[index].kind == kind) {
                return index;
            }
        }
        return events.size();
    }

    bool failStart = false;
    WindowId window;
    std::vector<Event> events;
    bool stopped = false;
    bool stoppedWell = false;

private:
    std::vector<Step> steps_;
    std::size_t frames_ = 0;
};

Event report(EventKind kind, WindowId window) {
    Event event;
    event.kind = kind;
    event.window = window;
    return event;
}

bool failsWith(const result::Status& status, WindowError error) {
    return !status.has_value() && status.error().domain() == kWindowDomain && status.error().code() == code(error);
}

template <typename T> bool failsWith(const result::Result<T>& outcome, WindowError error) {
    return !outcome.has_value() && outcome.error().domain() == kWindowDomain && outcome.error().code() == code(error);
}

} // namespace

RAWFRAME_TEST(CloseIsTwoPhaseAndARefusalKeepsTheWindow) {
    bool refusedStillThere = false;
    bool staleAfter = false;
    Script script{{
        [](Windows& windows, Script& self) {
            RAWFRAME_EXPECT(testing::post(windows, report(EventKind::CloseRequested, self.window)).has_value());
        },
        // Refused: nothing closes by itself.
        [&](Windows& windows, Script& self) {
            refusedStillThere = windows.state(self.window).has_value();
            RAWFRAME_EXPECT(testing::post(windows, report(EventKind::CloseRequested, self.window)).has_value());
        },
        [](Windows& windows, Script& self) {
            RAWFRAME_EXPECT(windows.destroy(self.window).has_value());
        },
        [&](Windows& windows, Script& self) {
            staleAfter = failsWith(windows.requestTitle(self.window, "again"), WindowError::Stale) &&
                         failsWith(windows.state(self.window), WindowError::Stale) &&
                         failsWith(windows.destroy(self.window), WindowError::Stale);
        },
    }};
    RAWFRAME_EXPECT(testing::run(script, RunSettings{}).has_value());
    RAWFRAME_EXPECT(script.stopped && script.stoppedWell);
    RAWFRAME_EXPECT(script.find(EventKind::WindowCreated) < script.find(EventKind::CloseRequested));
    RAWFRAME_EXPECT(script.count(EventKind::CloseRequested) == 2);
    RAWFRAME_EXPECT(refusedStillThere && staleAfter);
    RAWFRAME_EXPECT(script.count(EventKind::WindowDestroyed) == 1 &&
                    script.find(EventKind::WindowDestroyed) > script.find(EventKind::CloseRequested));
}

RAWFRAME_TEST(ARequestIsAnsweredAfterWhatItCausedAndSupersededWhenReplaced) {
    RequestId size;
    RequestId firstTitle;
    RequestId secondTitle;
    RequestId mode;
    bool sizeSeen = false;
    Script script{{
        [&](Windows& windows, Script& self) {
            size = *windows.requestSize(self.window, {.width = 640, .height = 480});
        },
        [&](Windows& windows, Script& self) {
            sizeSeen = windows.state(self.window)->size.width == 640;
            RAWFRAME_EXPECT(testing::hold(windows, true).has_value());
            firstTitle = *windows.requestTitle(self.window, "one");
            secondTitle = *windows.requestTitle(self.window, "two");
            RAWFRAME_EXPECT(testing::answer(windows, RequestKind::Mode, Outcome::Denied).has_value());
            mode = *windows.requestMode(self.window, Mode::BorderlessFullscreen);
            RAWFRAME_EXPECT(testing::hold(windows, false).has_value());
        },
        [](Windows&, Script&) {},
    }};
    RAWFRAME_EXPECT(testing::run(script, RunSettings{}).has_value());
    RAWFRAME_EXPECT(sizeSeen);
    const auto completion = [&](RequestId request) -> std::optional<std::pair<std::size_t, Outcome>> {
        for (std::size_t index = 0; index < script.events.size(); ++index) {
            const Event& event = script.events[index];
            if (event.kind == EventKind::RequestCompleted && event.completion.request == request) {
                return std::pair{index, event.completion.outcome};
            }
        }
        return std::nullopt;
    };
    const auto sized = completion(size);
    RAWFRAME_EXPECT(sized && sized->second == Outcome::Done);
    RAWFRAME_EXPECT(sized && script.find(EventKind::Resized) < sized->first);
    const auto first = completion(firstTitle);
    const auto second = completion(secondTitle);
    const auto denied = completion(mode);
    RAWFRAME_EXPECT(first && first->second == Outcome::Superseded);
    RAWFRAME_EXPECT(second && second->second == Outcome::Done);
    RAWFRAME_EXPECT(denied && denied->second == Outcome::Denied);
    if (!sized || !first || !second || !denied) {
        // What came instead, for a platform where this fails.
        std::fprintf(stderr,
                     "  asked: size %u.%u, titles %u.%u and %u.%u, mode %u.%u\n",
                     size.index,
                     size.generation,
                     firstTitle.index,
                     firstTitle.generation,
                     secondTitle.index,
                     secondTitle.generation,
                     mode.index,
                     mode.generation);
        for (const Event& event : script.events) {
            std::fprintf(stderr,
                         "  record %u: request %u.%u kind %u outcome %u\n",
                         static_cast<unsigned>(event.kind),
                         event.completion.request.index,
                         event.completion.request.generation,
                         static_cast<unsigned>(event.completion.kind),
                         static_cast<unsigned>(event.completion.outcome));
        }
    }
    // Refused: the mode the window was created in is the only one it had.
    RAWFRAME_EXPECT(std::ranges::none_of(script.events, [](const Event& event) {
        return event.kind == EventKind::ModeChanged && event.mode != Mode::Windowed;
    }));
}

RAWFRAME_TEST(RawInputArrivesWholeAndFocusLossResetsIt) {
    Script script{{
        [](Windows& windows, Script& self) {
            Event key = report(EventKind::KeyDown, self.window);
            key.key = {.usage = 26, .meaning = 'w', .modifiers = 1, .repeat = false};
            RAWFRAME_EXPECT(testing::post(windows, key).has_value());
            Event text = report(EventKind::TextInput, self.window);
            text.text = "\xc3\xa7";
            RAWFRAME_EXPECT(testing::post(windows, text).has_value());
            Event button = report(EventKind::ButtonDown, self.window);
            button.pointer = {.position = {.x = 10, .y = 20}, .buttons = 1, .button = MouseButton::Left, .clicks = 2};
            RAWFRAME_EXPECT(testing::post(windows, button).has_value());
            Event delta = report(EventKind::RawPointerDelta, self.window);
            delta.motion = {.x = 3, .y = -4};
            RAWFRAME_EXPECT(testing::post(windows, delta).has_value());
            Event pen = report(EventKind::PenButtonDown, self.window);
            pen.pen = {.position = {.x = 7, .y = 8},
                       .pressure = 0.5F,
                       .tiltX = 10,
                       .tiltY = -20,
                       .touching = true,
                       .barrel = true};
            RAWFRAME_EXPECT(testing::post(windows, pen).has_value());
            // Text that is not UTF-8 never enters the stream.
            Event bad = report(EventKind::TextInput, self.window);
            bad.text = "\xff";
            RAWFRAME_EXPECT(failsWith(testing::post(windows, bad), WindowError::Invalid));
            RAWFRAME_EXPECT(testing::post(windows, report(EventKind::FocusLost, self.window)).has_value());
        },
        [](Windows&, Script&) {},
    }};
    RAWFRAME_EXPECT(testing::run(script, RunSettings{}).has_value());
    const std::size_t down = script.find(EventKind::KeyDown);
    RAWFRAME_EXPECT(down < script.events.size());
    if (down < script.events.size()) {
        const Key& key = script.events[down].key;
        RAWFRAME_EXPECT(key.usage == 26 && key.meaning == 'w' && key.modifiers == 1 && !key.repeat);
    }
    const std::size_t text = script.find(EventKind::TextInput);
    RAWFRAME_EXPECT(text < script.events.size() && script.events[text].text == "\xc3\xa7");
    RAWFRAME_EXPECT(script.count(EventKind::TextInput) == 1);
    const std::size_t button = script.find(EventKind::ButtonDown);
    RAWFRAME_EXPECT(button < script.events.size() && script.events[button].pointer.button == MouseButton::Left &&
                    script.events[button].pointer.clicks == 2 && script.events[button].pointer.position.y == 20);
    const std::size_t delta = script.find(EventKind::RawPointerDelta);
    RAWFRAME_EXPECT(delta < script.events.size() && script.events[delta].motion.y == -4);
    const std::size_t pen = script.find(EventKind::PenButtonDown);
    RAWFRAME_EXPECT(pen < script.events.size());
    if (pen < script.events.size()) {
        const Pen& held = script.events[pen].pen;
        RAWFRAME_EXPECT(held.position.x == 7 && held.position.y == 8 && held.pressure == 0.5F);
        RAWFRAME_EXPECT(held.tiltX == 10 && held.tiltY == -20 && held.touching && held.barrel && !held.eraser);
    }
    const std::size_t lost = script.find(EventKind::FocusLost);
    RAWFRAME_EXPECT(lost < script.events.size() &&
                    script.find(EventKind::InputStateReset, lost) < script.events.size());
    RAWFRAME_EXPECT(down < text && text < button && button < lost);
}

RAWFRAME_TEST(DroppedFilesArriveAsInertPaths) {
    Script script{{
        [](Windows& windows, Script& self) {
            using namespace std::string_view_literals;
            RAWFRAME_EXPECT(
                testing::drop(windows, self.window, {.x = 5, .y = 6}, "/tmp/a.png\0/tmp/b c.txt\0"sv).has_value());
        },
        [](Windows&, Script&) {},
    }};
    RAWFRAME_EXPECT(testing::run(script, RunSettings{}).has_value());
    const std::size_t dropped = script.find(EventKind::FilesDropped);
    RAWFRAME_EXPECT(dropped < script.events.size());
    if (dropped < script.events.size()) {
        const Event& event = script.events[dropped];
        RAWFRAME_EXPECT((event.paths == std::vector<std::string>{"/tmp/a.png", "/tmp/b c.txt"}));
        RAWFRAME_EXPECT(!event.truncated && event.position.x == 5 && event.window == script.window);
    }
}

RAWFRAME_TEST(AFileDialogGivesWhatItChoseAndSaysWhatItLeftOut) {
    using namespace std::string_view_literals;
    RequestId whole;
    RequestId partial;
    std::optional<DialogFiles> wholeFiles;
    std::optional<DialogFiles> partialFiles;
    Script script{{
        [&](Windows& windows, Script& self) {
            RAWFRAME_EXPECT(testing::chooseFiles(windows, "/tmp/a.png\0/tmp/b c.txt\0"sv).has_value());
            whole = *windows.requestFileDialog(self.window, FileDialog{.kind = FileDialog::Kind::OpenMany});
        },
        // Read before the next dialog completes, which replaces them.
        [&](Windows& windows, Script& self) {
            if (auto files = windows.dialogFiles(whole); files.has_value()) {
                wholeFiles = std::move(*files);
            }
            // A file the platform cannot give as a path, here not UTF-8.
            RAWFRAME_EXPECT(testing::chooseFiles(windows, "/tmp/a.png\0/tmp/\xff.png\0"sv).has_value());
            partial = *windows.requestFileDialog(self.window, FileDialog{.kind = FileDialog::Kind::OpenMany});
        },
        [&](Windows& windows, Script&) {
            if (auto files = windows.dialogFiles(partial); files.has_value()) {
                partialFiles = std::move(*files);
            }
        },
    }};
    RAWFRAME_EXPECT(testing::run(script, RunSettings{}).has_value());
    RAWFRAME_EXPECT(wholeFiles.has_value() &&
                    wholeFiles->paths == (std::vector<std::string>{"/tmp/a.png", "/tmp/b c.txt"}) &&
                    !wholeFiles->truncated);
    RAWFRAME_EXPECT(partialFiles.has_value() && partialFiles->paths == std::vector<std::string>{"/tmp/a.png"} &&
                    partialFiles->truncated);
}

RAWFRAME_TEST(AnIconPastItsBoundsIsOverLimit) {
    bool tooMany = false;
    bool tooLarge = false;
    Script script{{
        [&](Windows& windows, Script& self) {
            const std::vector<std::uint8_t> kPixel(4, 255);
            const std::vector<IconImage> kFive(5, IconImage{.width = 1, .height = 1, .pixels = kPixel});
            tooMany = failsWith(windows.requestIcon(self.window, kFive), WindowError::OverLimit);
            const std::vector<std::uint8_t> kRow(std::size_t{257} * 4, 255);
            const IconImage kWide{.width = 257, .height = 1, .pixels = kRow};
            tooLarge = failsWith(windows.requestIcon(self.window, std::span{&kWide, 1}), WindowError::OverLimit);
        },
        [](Windows&, Script&) {},
    }};
    RAWFRAME_EXPECT(testing::run(script, RunSettings{}).has_value());
    RAWFRAME_EXPECT(tooMany);
    RAWFRAME_EXPECT(tooLarge);
}

RAWFRAME_TEST(GamepadsAreAboutNoWindowAndRumble) {
    GamepadId pad;
    Script script{{
        [&](Windows& windows, Script&) {
            pad = *testing::addGamepad(windows);
            RAWFRAME_EXPECT(testing::pressGamepad(windows, pad, GamepadButton::FaceSouth, true).has_value());
            RAWFRAME_EXPECT(testing::moveGamepad(windows, pad, GamepadAxis::StickLeftX, -0.5f).has_value());
            RAWFRAME_EXPECT(testing::pressGamepad(windows, pad, GamepadButton::FaceSouth, false).has_value());
            // Its motors run as asked; the latest wins.
            RAWFRAME_EXPECT(windows.rumble(pad, 1.0f, 0.25f, 200).has_value() &&
                            windows.rumble(pad, 0.5f, 0.0f, 80).has_value());
            const auto kRumble = testing::rumbleOf(windows, pad);
            RAWFRAME_EXPECT(kRumble.has_value() && kRumble->low == 0.5f && kRumble->high == 0.0f &&
                            kRumble->milliseconds == 80 && kRumble->count == 2);
            RAWFRAME_EXPECT(!windows.rumble(pad, 2.0f, 0.0f, 80).has_value());
            RAWFRAME_EXPECT(testing::removeGamepad(windows, pad).has_value());
            RAWFRAME_EXPECT(!windows.rumble(pad, 1.0f, 0.0f, 80).has_value());
        },
        [](Windows&, Script&) {},
    }};
    RAWFRAME_EXPECT(testing::run(script, RunSettings{}).has_value());
    const std::size_t added = script.find(EventKind::GamepadAdded);
    const std::size_t down = script.find(EventKind::GamepadButtonDown);
    const std::size_t axis = script.find(EventKind::GamepadAxisMoved);
    const std::size_t up = script.find(EventKind::GamepadButtonUp);
    const std::size_t removed = script.find(EventKind::GamepadRemoved);
    RAWFRAME_EXPECT(added < down && down < axis && axis < up && up < removed && removed < script.events.size());
    if (removed < script.events.size()) {
        for (const std::size_t index : {added, down, axis, up, removed}) {
            RAWFRAME_EXPECT(script.events[index].gamepad == pad && !script.events[index].window.valid());
        }
        const GamepadInput& press = script.events[down].gamepadInput;
        RAWFRAME_EXPECT(press.control == static_cast<std::uint8_t>(GamepadButton::FaceSouth) && !press.raw &&
                        press.value == 1.0f);
        RAWFRAME_EXPECT(script.events[axis].gamepadInput.value == -0.5f &&
                        script.events[up].gamepadInput.value == 0.0f);
    }
}

RAWFRAME_TEST(AFailedStartSkipsTheFramesAndReachesStop) {
    Script script{{[](Windows&, Script&) {
        RAWFRAME_EXPECT(false);
    }}};
    script.failStart = true;
    const result::Status status = testing::run(script, RunSettings{});
    RAWFRAME_EXPECT(failsWith(status, WindowError::State));
    RAWFRAME_EXPECT(script.stopped && !script.stoppedWell && script.events.empty());
}

RAWFRAME_TEST(AZeroLimitIsRefused) {
    Script script{{}};
    RunSettings settings;
    settings.limits.windows = 0;
    RAWFRAME_EXPECT(failsWith(testing::run(script, settings), WindowError::Invalid));
    RAWFRAME_EXPECT(!script.stopped);
}

RAWFRAME_TEST(EachSurfaceGenerationsHandlesAreGivenOnce) {
    Surfaces surfaces;
    std::uint32_t first = 0;
    Script script{{
        [&](Windows& windows, Script& self) {
            surfaces.watch(self.window);
            RAWFRAME_EXPECT(testing::setLocales(windows, "tr-TR,en-US").has_value());
            surfaces.update(windows);
            RAWFRAME_EXPECT(surfaces.states().size() == 1 && surfaces.locales() == "tr-TR,en-US");
            first = surfaces.states()[0].generation;
            RAWFRAME_EXPECT(first != 0);
            const auto kBundle = surfaces.take(self.window);
            RAWFRAME_EXPECT(kBundle.has_value() && kBundle->generation == first &&
                            std::holds_alternative<TestHandles>(kBundle->handles));
            RAWFRAME_EXPECT(!surfaces.take(self.window).has_value());
            // Updated again without a new generation, nothing more is given.
            surfaces.update(windows);
            RAWFRAME_EXPECT(!surfaces.take(self.window).has_value());
            RAWFRAME_EXPECT(testing::post(windows, report(EventKind::SurfaceLost, self.window)).has_value());
        },
        [&](Windows& windows, Script& self) {
            surfaces.update(windows);
            RAWFRAME_EXPECT(surfaces.states()[0].generation == 0 && !surfaces.take(self.window).has_value());
            RAWFRAME_EXPECT(testing::post(windows, report(EventKind::SurfaceRestored, self.window)).has_value());
        },
        [&](Windows& windows, Script& self) {
            surfaces.update(windows);
            const std::uint32_t kSecond = surfaces.states()[0].generation;
            RAWFRAME_EXPECT(kSecond != 0 && kSecond != first);
            const auto kBundle = surfaces.take(self.window);
            RAWFRAME_EXPECT(kBundle.has_value() && kBundle->generation == kSecond);
            RAWFRAME_EXPECT(windows.destroy(self.window).has_value());
        },
        [&](Windows& windows, Script& self) {
            // A window gone is no longer watched.
            surfaces.update(windows);
            RAWFRAME_EXPECT(surfaces.states().empty() && !surfaces.take(self.window).has_value());
        },
    }};
    RAWFRAME_EXPECT(testing::run(script, RunSettings{}).has_value());
    RAWFRAME_EXPECT(script.stoppedWell);
}

RAWFRAME_TEST(AWindowsDisplayFactsAreReadAsThePlatformTellsThem) {
    // A window made on a monitor that says nothing of HDR reads no facts;
    // once its facts change, they are what the window's display reads, and
    // what the device side's surface state carries.
    Surfaces surfaces;
    MonitorId monitor;
    WindowId shown;
    Script script{{
        [&](Windows& windows, Script&) {
            const auto kAdded = testing::addMonitor(windows, {});
            RAWFRAME_EXPECT(kAdded.has_value());
            monitor = kAdded.value_or(MonitorId{});
            shown = windows.create(WindowSettings{.title = "Shown"}).value_or(WindowId{});
        },
        [](Windows&, Script&) {},
        [&](Windows& windows, Script&) {
            const auto kState = windows.state(shown);
            RAWFRAME_EXPECT(kState.has_value() && kState->monitor == monitor);
            RAWFRAME_EXPECT(!windows.display(shown).reported);
            RAWFRAME_EXPECT(
                testing::changeMonitor(
                    windows, monitor, {.reported = true, .hdrOn = true, .peakNits = 1000, .sdrWhiteNits = 240})
                    .has_value());
            const DisplayFacts kFacts = windows.display(shown);
            RAWFRAME_EXPECT(kFacts.reported && kFacts.hdrOn && kFacts.peakNits == 1000 && kFacts.sdrWhiteNits == 240);
            surfaces.watch(shown);
            surfaces.update(windows);
            RAWFRAME_EXPECT(surfaces.states().size() == 1 && surfaces.states()[0].display == kFacts);
        },
    }};
    RAWFRAME_EXPECT(testing::run(script, RunSettings{}).has_value());
}

RAWFRAME_TEST(ACursorTakesAShapeOrAnImageWithItsHotspot) {
    std::optional<std::uint32_t> imageShown;
    std::optional<std::uint32_t> shapeShown{7};
    bool badHotspot = false;
    bool tooLarge = false;
    RequestId shape;
    RequestId image;
    Script script{{
        [&](Windows& windows, Script& self) {
            // A 2 by 2 cursor and the same at 4 by 4, its hotspot in the
            // first image's pixels.
            const std::vector<std::uint8_t> kSmall(std::size_t{2} * 2 * 4, 255);
            const std::vector<std::uint8_t> kLarge(std::size_t{4} * 4 * 4, 255);
            const std::array<IconImage, 2> kImages{IconImage{.width = 2, .height = 2, .pixels = kSmall},
                                                   IconImage{.width = 4, .height = 4, .pixels = kLarge}};
            image = *windows.requestCursorImage(self.window, kImages, 1, 1);
            badHotspot = !windows.requestCursorImage(self.window, kImages, 2, 0).has_value();
            const std::vector<std::uint8_t> kRow(std::size_t{129} * 4, 255);
            const IconImage kWide{.width = 129, .height = 1, .pixels = kRow};
            tooLarge = !windows.requestCursorImage(self.window, std::span{&kWide, 1}, 0, 0).has_value();
        },
        [&](Windows& windows, Script& self) {
            imageShown = *testing::cursorImageOf(windows, self.window);
            shape = *windows.requestCursorShape(self.window, CursorShape::Crosshair);
        },
        [&](Windows& windows, Script& self) {
            shapeShown = *testing::cursorImageOf(windows, self.window);
        },
    }};
    RAWFRAME_EXPECT(testing::run(script, RunSettings{}).has_value());
    // The test platform's scale is 1: the first image.
    RAWFRAME_EXPECT(imageShown.has_value() && *imageShown == 0);
    RAWFRAME_EXPECT(!shapeShown.has_value());
    RAWFRAME_EXPECT(badHotspot && tooLarge);
    const auto done = [&](RequestId request, RequestKind kind) {
        return std::ranges::any_of(script.events, [&](const Event& event) {
            return event.kind == EventKind::RequestCompleted && event.completion.request == request &&
                   event.completion.kind == kind && event.completion.outcome == Outcome::Done;
        });
    };
    RAWFRAME_EXPECT(done(image, RequestKind::CursorImage) && done(shape, RequestKind::CursorShape));
}

RAWFRAME_TEST(AnOnScreenKeyboardIsAskedForByWhatTheFieldTakes) {
    RequestId shown;
    RequestId hidden;
    std::optional<Rect> covered;
    std::optional<Rect> uncovered;
    std::optional<LogicalSize> size;
    Script script{{
        [&](Windows& windows, Script& self) {
            shown = *windows.requestVirtualKeyboard(self.window, true, InputPurpose::Email);
        },
        [&](Windows& windows, Script& self) {
            covered = windows.state(self.window)->virtualKeyboard;
            size = windows.state(self.window)->size;
            hidden = *windows.requestVirtualKeyboard(self.window, false);
        },
        [&](Windows& windows, Script& self) {
            uncovered = windows.state(self.window)->virtualKeyboard;
        },
    }};
    RAWFRAME_EXPECT(testing::run(script, RunSettings{}).has_value());
    const auto kAnswered = [&](RequestId request) {
        return std::ranges::any_of(script.events, [&](const Event& event) {
            return event.kind == EventKind::RequestCompleted && event.completion.request == request &&
                   event.completion.kind == RequestKind::VirtualKeyboard;
        });
    };
    RAWFRAME_EXPECT(kAnswered(shown) && kAnswered(hidden));
    // Shown, the test platform's keyboard covers the window's lower two
    // fifths; hidden, nothing.
    RAWFRAME_EXPECT(covered.has_value() && size.has_value() && covered->x == 0 && covered->width == size->width &&
                    covered->height == size->height * 0.4F && covered->y == size->height * 0.6F);
    RAWFRAME_EXPECT(uncovered.has_value() && uncovered->width == 0 && uncovered->height == 0);
}
