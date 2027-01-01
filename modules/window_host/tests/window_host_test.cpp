// A Host driven from a window's frames: a frame whose iteration is slow
// runs that one and returns, so the input that came meanwhile is read
// before the next, instead of after several more. An editor's file
// dialog is answered with what the window chose: the paths, whether
// chosen files were left out, and why a dialog gave none.

#include "rawframe/base/platform.h"
#include "rawframe/composition/composition.h"
#include "rawframe/composition/configuration.h"
#include "rawframe/execution/time.h"
#include "rawframe/host/host.h"
#include "rawframe/input/feed.h"
#include "rawframe/input/mapper.h"
#include "rawframe/input_kest/sources.h"
#include "rawframe/test/test.h"
#include "rawframe/view/cursor.h"
#include "rawframe/view/dialogs.h"
#include "rawframe/view/headset.h"
#include "rawframe/view/locales.h"
#include "rawframe/view/preview.h"
#include "rawframe/view/typing.h"
#include "rawframe/view/view.h"
#include "rawframe/window/testing.h"
#include "rawframe/window_host/pen.h"
#include "rawframe/window_host/window_host.h"
#include "rawframe/world_tooling/forwarding.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#if RAWFRAME_THREADS
#include <thread>
#endif

using namespace rawframe;

namespace {

/// Has each frame run one iteration, however late it comes: what the programs
/// below do goes by both.
constexpr std::string_view kOneAFrame = "host.step_rate = 60\n";

/// Whether the system tells a program that its window gains or loses the focus. iOS
/// tells of none: it suspends the program that its player leaves.
#if defined(__APPLE__) && TARGET_OS_IPHONE
constexpr bool kTellsFocus = false;
#else
constexpr bool kTellsFocus = true;
#endif

/// The WindowHost's frames, counted; the second comes `late`, as a
/// platform's frame held up comes.
struct Counted final : window::Program {
    window_host::WindowHost& host;
    std::chrono::milliseconds late{};
    int frames = 0;

    explicit Counted(window_host::WindowHost& player) : host(player) {
    }

    result::Status start(window::Windows& windows) override {
        return host.start(windows);
    }
    window::FrameOutcome frame(window::Windows& windows) override {
#if RAWFRAME_THREADS
        if (++frames == 2) {
            std::this_thread::sleep_for(late);
        }
#else
        ++frames;
#endif
        return host.frame(windows);
    }
    void stop(window::Windows& windows, const result::Status& status) override {
        host.stop(windows, status);
    }
};

// A shipping build refuses `host.drawing_ms`, which every use sets.
#if !RAWFRAME_SHIPPING
/// The frames a client of `text`'s configuration took to end.
std::optional<int> framesOf(std::string_view text, std::chrono::milliseconds late) {
    auto configuration = composition::Configuration::parse(text);
    RAWFRAME_EXPECT(configuration.has_value());
    if (!configuration.has_value()) {
        return std::nullopt;
    }
    window_host::WindowHost player{
        host::HostRequest{.role = composition::TargetRole::Client, .configuration = &*configuration}};
    Counted counted{player};
    counted.late = late;
    RAWFRAME_EXPECT(window::testing::run(counted, window::RunSettings{}).has_value());
    RAWFRAME_EXPECT(player.exit() == std::optional{host::HostExit::Stopped});
    return counted.frames;
}
#endif

/// The answers the editor below was given, oldest first.
std::vector<view::FileDialogs::Answer> answers;

/// An editor that asks for one file dialog as it first runs, and keeps
/// every answer.
class Asking final : public composition::Participant {
public:
    result::Status start(composition::ParticipantContext& context) noexcept override {
        RAWFRAME_TRY_ASSIGN(dialogs_, context.capability(view::kFileDialogs));
        return {};
    }
    void stop() noexcept override {
    }
    void runHostPhase(composition::HostPhase /*phase*/, const composition::HostFrame& /*frame*/) noexcept override {
        if (!asked_) {
            asked_ = true;
            dialogs_->ask(view::FileDialogs::Asked{.ticket = 7, .kind = view::FileDialogs::Kind::OpenMany});
        }
        while (std::optional<view::FileDialogs::Answer> answer = dialogs_->take()) {
            answers.push_back(std::move(*answer));
        }
    }

private:
    view::FileDialogs* dialogs_ = nullptr;
    bool asked_ = false;
};

result::Result<composition::ParticipantOwner> makeAsking(composition::ParticipantContext&) noexcept {
    return composition::ParticipantOwner{new Asking};
}

constexpr std::array<std::string_view, 1> kDialogs = {view::kFileDialogs.name};

void registerAsking(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "test.asking",
        .factory = &makeAsking,
        .scope = composition::LifetimeScope::Runtime,
        .requiredCapabilities = kDialogs,
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
        .hostPhases = composition::hostPhaseBit(composition::HostPhase::RunWorlds),
    });
}

const std::array<composition::RegistrarEntry, 1> kAsking = {composition::RegistrarEntry{
    "window_host_test", &registerAsking, composition::scopeBit(composition::LifetimeScope::Runtime)}};

/// The window host, the test platform choosing `files` for its dialogs
/// and answering them `outcome`.
struct Choosing final : window::Program {
    window_host::WindowHost& host;
    std::string_view files;
    window::Outcome outcome;

    Choosing(window_host::WindowHost& player, std::string_view chosen, window::Outcome answer)
        : host(player), files(chosen), outcome(answer) {
    }

    result::Status start(window::Windows& windows) override {
        RAWFRAME_TRY(window::testing::chooseFiles(windows, files));
        RAWFRAME_TRY(window::testing::answer(windows, window::RequestKind::FileDialog, outcome));
        return host.start(windows);
    }
    window::FrameOutcome frame(window::Windows& windows) override {
        return host.frame(windows);
    }
    void stop(window::Windows& windows, const result::Status& status) override {
        host.stop(windows, status);
    }
};

/// The answers an editor's one dialog got, the platform choosing `files`
/// and answering `outcome`.
std::vector<view::FileDialogs::Answer> answersOf(std::string_view files,
                                                 window::Outcome outcome = window::Outcome::Done) {
    answers.clear();
    auto configuration = composition::Configuration::parse("host.maximum_iterations = 30\n");
    RAWFRAME_EXPECT(configuration.has_value());
    if (!configuration.has_value()) {
        return {};
    }
    window_host::WindowHost player{host::HostRequest{
        .role = composition::TargetRole::Client, .registrars = kAsking, .configuration = &*configuration}};
    Choosing choosing{player, files, outcome};
    RAWFRAME_EXPECT(window::testing::run(choosing, window::RunSettings{}).has_value());
    return std::exchange(answers, {});
}

/// A game that asks for an image cursor from its third frame, and for a
/// crosshair from its sixth, as a present system would.
class Cursoring final : public composition::Participant {
public:
    result::Status start(composition::ParticipantContext& context) noexcept override {
        RAWFRAME_TRY_ASSIGN(cursor_, context.capability(view::kCursor));
        return {};
    }
    void stop() noexcept override {
    }
    void runHostPhase(composition::HostPhase /*phase*/, const composition::HostFrame& /*frame*/) noexcept override {
        ++frames_;
        if (frames_ == 3) {
            cursor_->mode = view::CursorMode::Hidden;
            cursor_->images.assign(
                1, view::CursorImage{.width = 2, .height = 2, .pixels = std::vector<std::uint8_t>(16, 255)});
            cursor_->hotspotX = 1;
            cursor_->hotspotY = 1;
            ++cursor_->revision;
        } else if (frames_ == 6) {
            cursor_->images.clear();
            cursor_->shape = view::CursorShape::Crosshair;
            ++cursor_->revision;
        }
    }

private:
    view::Cursor* cursor_ = nullptr;
    int frames_ = 0;
};

result::Result<composition::ParticipantOwner> makeCursoring(composition::ParticipantContext&) noexcept {
    return composition::ParticipantOwner{new Cursoring};
}

constexpr std::array<std::string_view, 1> kCursors = {view::kCursor.name};

void registerCursoring(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "test.cursoring",
        .factory = &makeCursoring,
        .scope = composition::LifetimeScope::Runtime,
        .requiredCapabilities = kCursors,
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
        .hostPhases = composition::hostPhaseBit(composition::HostPhase::RunWorlds),
    });
}

const std::array<composition::RegistrarEntry, 1> kCursoring = {composition::RegistrarEntry{
    "window_host_test", &registerCursoring, composition::scopeBit(composition::LifetimeScope::Runtime)}};

/// The window host, and whether its window showed an image cursor after
/// each frame.
struct Watching final : window::Program {
    window_host::WindowHost& host;
    std::vector<bool> imaged;

    explicit Watching(window_host::WindowHost& player) : host(player) {
    }

    result::Status start(window::Windows& windows) override {
        return host.start(windows);
    }
    window::FrameOutcome frame(window::Windows& windows) override {
        const window::FrameOutcome kOutcome = host.frame(windows);
        if (host.window().valid()) {
            const auto kImage = window::testing::cursorImageOf(windows, host.window());
            imaged.push_back(kImage.has_value() && kImage->has_value());
        }
        return kOutcome;
    }
    void stop(window::Windows& windows, const result::Status& status) override {
        host.stop(windows, status);
    }
};

/// A UI with a field that has the focus from the third frame, is tapped again
/// in the ninth, and loses it in the fifteenth.
class Tapping final : public composition::Participant {
public:
    result::Status start(composition::ParticipantContext& context) noexcept override {
        RAWFRAME_TRY_ASSIGN(typing_, context.capability(view::kUiTyping));
        typing_->answer([](const view::Typing&) {});
        return {};
    }
    void stop() noexcept override {
        typing_->answer({});
    }
    void runHostPhase(composition::HostPhase /*phase*/, const composition::HostFrame& /*frame*/) noexcept override {
        ++frames_;
        typing_->focus(frames_ >= 3 && frames_ < 15 ? std::optional{view::UiTyping::Caret{10, 10, 1, 20}}
                                                    : std::nullopt,
                       view::KeyboardKind::Text,
                       frames_ >= 9 ? 2 : 1);
    }

private:
    view::UiTyping* typing_ = nullptr;
    int frames_ = 0;
};

result::Result<composition::ParticipantOwner> makeTapping(composition::ParticipantContext&) noexcept {
    return composition::ParticipantOwner{new Tapping};
}

constexpr std::array<std::string_view, 1> kTyped = {view::kUiTyping.name};

void registerTapping(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "test.tapping",
        .factory = &makeTapping,
        .scope = composition::LifetimeScope::Runtime,
        .requiredCapabilities = kTyped,
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
        .hostPhases = composition::hostPhaseBit(composition::HostPhase::RunWorlds),
    });
}

const std::array<composition::RegistrarEntry, 1> kTapping = {composition::RegistrarEntry{
    "window_host_test", &registerTapping, composition::scopeBit(composition::LifetimeScope::Runtime)}};

/// The window host, whose player closes the on-screen keyboard as soon as it
/// shows; and how often it showed.
struct Closing final : window::Program {
    window_host::WindowHost& host;
    int shown = 0;
    bool shows = false;

    explicit Closing(window_host::WindowHost& player) : host(player) {
    }

    result::Status start(window::Windows& windows) override {
        return host.start(windows);
    }
    window::FrameOutcome frame(window::Windows& windows) override {
        const window::FrameOutcome kOutcome = host.frame(windows);
        const auto kState = windows.state(host.window());
        const bool kShows = kState.has_value() && kState->virtualKeyboard.height > 0;
        if (kShows && !shows) {
            ++shown;
            RAWFRAME_EXPECT(windows.requestVirtualKeyboard(host.window(), false).has_value());
        }
        shows = kShows;
        return kOutcome;
    }
    void stop(window::Windows& windows, const result::Status& status) override {
        host.stop(windows, status);
    }
};

/// What an editor's viewport was handed, oldest first.
std::vector<world_tooling::WindowInput::Kind> handed;
/// Whether the pointer was over the window at each press its UI heard let go of.
std::vector<bool> letGoOver;

/// An editor that shows a game over its window's top left hundred pixels
/// each way, and keeps what lands there.
class Showing final : public composition::Participant {
public:
    result::Status start(composition::ParticipantContext& context) noexcept override {
        RAWFRAME_TRY_ASSIGN(forwarding_, context.capability(world_tooling::kForwarding));
        forwarding_->forwardOver(std::array<float, 4>{0, 0, 100, 100});
        RAWFRAME_TRY_ASSIGN(pointing_, context.capability(view::kUiPointing));
        pointing_->onRelease([this] {
            letGoOver.push_back(pointing_->pointer().has_value());
        });
        return {};
    }
    void stop() noexcept override {
    }
    void runHostPhase(composition::HostPhase /*phase*/, const composition::HostFrame& /*frame*/) noexcept override {
        for (const world_tooling::WindowInput& kEach : forwarding_->take()) {
            handed.push_back(kEach.kind);
        }
    }

private:
    world_tooling::Forwarding* forwarding_ = nullptr;
    view::UiPointing* pointing_ = nullptr;
};

result::Result<composition::ParticipantOwner> makeShowing(composition::ParticipantContext&) noexcept {
    return composition::ParticipantOwner{new Showing};
}

constexpr std::array<std::string_view, 2> kForwarded = {world_tooling::kForwarding.name, view::kUiPointing.name};

void registerShowing(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "test.showing",
        .factory = &makeShowing,
        .scope = composition::LifetimeScope::Runtime,
        .requiredCapabilities = kForwarded,
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
        .hostPhases = composition::hostPhaseBit(composition::HostPhase::RunWorlds),
    });
}

const std::array<composition::RegistrarEntry, 1> kShowing = {composition::RegistrarEntry{
    "window_host_test", &registerShowing, composition::scopeBit(composition::LifetimeScope::Runtime)}};

/// Where the pointer was first seen, and then each press.
std::vector<std::array<float, 2>> pressedAt;
/// How often the game below ran.
int iterationsRun = 0;
/// How the window stood, each time that changed.
std::vector<composition::Shown> stood;
/// What its player's stick and triggers read then.
std::array<float, 4> held{};
/// Whether a headset shows it.
bool headset = false;

/// A stick and the triggers, as they are.
input::ActionSet stickAndTrigger() {
    input::ActionSet set;
    for (const std::string_view kName : {"stick_left", "trigger_right", "trigger_left"}) {
        input::Binding binding;
        binding.controls[0] = *input::controlNamed(input::DeviceClass::Gamepad, kName);
        binding.device = input::DeviceClass::Gamepad;
        binding.deadzoneLower = 0;
        set.actions.push_back({.id = set.actions.size() + 1,
                               .name = std::string{kName},
                               .type = kName == "stick_left" ? input::ValueType::Axis2D : input::ValueType::Axis1D,
                               .bindings = {binding}});
    }
    set.contexts.push_back({.id = 1, .name = "playing", .actions = {0, 1, 2}});
    return set;
}

/// A game covered from its first iteration on, for a few.
class Covering final : public composition::Participant {
public:
    result::Status start(composition::ParticipantContext& context) noexcept override {
        RAWFRAME_TRY_ASSIGN(covering_, context.capability(view::kCovering));
        RAWFRAME_TRY_ASSIGN(pointing_, context.capability(view::kUiPointing));
        RAWFRAME_TRY_ASSIGN(feed_, context.capability(input_kest::kFeed));
        RAWFRAME_TRY_ASSIGN(view::HeadsetAway * away, context.capability(view::kHeadsetAway));
        away->tell(false, headset);
        RAWFRAME_TRY_ASSIGN(mapper_, input::Mapper::create(stickAndTrigger(), {.players = 1}));
        RAWFRAME_TRY(mapper_->activate(input::PlayerSlot{0}, 0));
        pointing_->onPress([](float x, float y) {
            pressedAt.push_back({x, y});
        });
        return {};
    }
    void stop() noexcept override {
        pointing_->onPress({});
    }
    void runHostPhase(composition::HostPhase /*phase*/, const composition::HostFrame& frame) noexcept override {
        covering_->tell(++iterationsRun < 6, 0);
        if (stood.empty() || stood.back() != frame.shown) {
            stood.push_back(frame.shown);
        }
        feed_->deliver(*mapper_, input::PlayerSlot{0});
        mapper_->update();
        const input::ActionState& kStick = mapper_->current(input::PlayerSlot{0}, 0);
        held = {kStick.x,
                kStick.y,
                mapper_->current(input::PlayerSlot{0}, 1).x,
                mapper_->current(input::PlayerSlot{0}, 2).x};
        if (const auto kAt = pointing_->pointer(); kAt.has_value() && pressedAt.empty()) {
            pressedAt.push_back(*kAt);
        }
    }

private:
    view::Covering* covering_ = nullptr;
    view::UiPointing* pointing_ = nullptr;
    input::Feed* feed_ = nullptr;
    std::unique_ptr<input::Mapper> mapper_;
};

/// The languages the platform gives, as the game is made.
std::string preferred;

result::Result<composition::ParticipantOwner> makeCovering(composition::ParticipantContext& context) noexcept {
    RAWFRAME_TRY_ASSIGN(const view::PreferredLocales* locales, context.capability(view::kPreferredLocales));
    preferred = locales->tags;
    return composition::ParticipantOwner{new Covering};
}

constexpr std::array<std::string_view, 5> kCovers = {view::kCovering.name,
                                                     view::kUiPointing.name,
                                                     input_kest::kFeed.name,
                                                     view::kPreferredLocales.name,
                                                     view::kHeadsetAway.name};

void registerCovering(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "test.covering",
        .factory = &makeCovering,
        .scope = composition::LifetimeScope::Runtime,
        .requiredCapabilities = kCovers,
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
        .hostPhases = composition::hostPhaseBit(composition::HostPhase::RunWorlds),
    });
}

const std::array<composition::RegistrarEntry, 1> kCovering = {composition::RegistrarEntry{
    "window_host_test", &registerCovering, composition::scopeBit(composition::LifetimeScope::Runtime)}};

/// Starts the host, and has its window take the focus as a platform gives it one.
result::Status startedInFront(window_host::WindowHost& host, window::Windows& windows) {
    RAWFRAME_TRY(host.start(windows));
    return window::testing::post(windows, {.kind = window::EventKind::FocusGained, .window = host.window()});
}

/// The window host, its platform reporting a press, the pointer moved, a stick
/// pushed to the right and a trigger held while the game is covered, and another
/// press and the stick a little further up once it no longer is; and a tool's
/// press at both times. At last what lets go of all that is held, while the
/// stick and the trigger stay where they are.
constexpr std::array kLettingGo = {window::EventKind::FocusLost, window::EventKind::FocusGained};
struct Covered final : window::Program {
    window_host::WindowHost& host;
    world_tooling::Injection& injection;
    int frames = 0;
    bool pressedAgain = false;
    std::size_t lettingGo = 0;
    /// What the game read before any of it.
    std::array<float, 4> uncovered{};
    window::GamepadId pad;
    std::vector<bool> injected;

    Covered(window_host::WindowHost& player, world_tooling::Injection& tool) : host(player), injection(tool) {
    }

    void inject() {
        injected.push_back(injection.inject({{.kind = world_tooling::WindowInput::Kind::Press, .x = 80, .y = 90}}));
    }

    void push(window::Windows& windows, window::GamepadAxis axis, float value) {
        RAWFRAME_EXPECT(window::testing::moveGamepad(windows, pad, axis, value).has_value());
    }

    result::Status start(window::Windows& windows) override {
        // Held since before the game was covered, and let go of meanwhile.
        pad = window::testing::addGamepad(windows).value_or(window::GamepadId{});
        push(windows, window::GamepadAxis::TriggerLeft, 1);
        RAWFRAME_EXPECT(window::testing::setLocales(windows, "tr-TR,en-US").has_value());
        return startedInFront(host, windows);
    }
    window::FrameOutcome frame(window::Windows& windows) override {
        ++frames;
        window::Event event{.window = host.window()};
        event.pointer = {.position = {.x = 10, .y = 10}, .buttons = 1, .button = window::MouseButton::Left};
        if (frames == 3) {
            event.kind = window::EventKind::ButtonDown;
            inject();
        } else if (frames == 4) {
            event.kind = window::EventKind::CursorMoved;
            event.pointer.position = {.x = 30, .y = 40};
            push(windows, window::GamepadAxis::StickLeftX, 0.5F);
            push(windows, window::GamepadAxis::StickLeftX, 0.75F);
            push(windows, window::GamepadAxis::TriggerRight, 1);
            push(windows, window::GamepadAxis::TriggerLeft, 0);
        } else if (iterationsRun >= 9 && !std::exchange(pressedAgain, true)) {
            event.kind = window::EventKind::ButtonDown;
            event.pointer.position = {.x = 60, .y = 70};
            push(windows, window::GamepadAxis::StickLeftY, 0.25F);
            inject();
        } else if (pressedAgain && lettingGo < kLettingGo.size() && iterationsRun >= 11) {
            uncovered = lettingGo == 0 ? held : uncovered;
            event.kind = kLettingGo[lettingGo++];
        }
        if (event.kind != window::EventKind::None && host.window().valid()) {
            RAWFRAME_EXPECT(window::testing::post(windows, event).has_value());
        }
        return host.frame(windows);
    }
    void stop(window::Windows& windows, const result::Status& status) override {
        host.stop(windows, status);
    }
};

/// The window host, a stick pushed while its window has the focus, further once it
/// has lost it, and what the game reads after each and once it has it again.
struct Behind final : window::Program {
    window_host::WindowHost& host;
    window::GamepadId pad;
    std::size_t step = 0;
    int since = 0;
    std::vector<float> read;

    explicit Behind(window_host::WindowHost& player) : host(player) {
    }

    result::Status start(window::Windows& windows) override {
        pad = window::testing::addGamepad(windows).value_or(window::GamepadId{});
        return startedInFront(host, windows);
    }
    window::FrameOutcome frame(window::Windows& windows) override {
        // Past the cover, and two of the game's turns after each step.
        if (iterationsRun >= 7 && iterationsRun >= since + 2 && step < 5) {
            since = iterationsRun;
            if (step > 0) {
                read.push_back(held[0]);
            }
            if (step == 0 || step == 2) {
                RAWFRAME_EXPECT(
                    window::testing::moveGamepad(windows, pad, window::GamepadAxis::StickLeftX, step == 0 ? 0.5F : 1.0F)
                        .has_value());
            } else if (step < 4) {
                RAWFRAME_EXPECT(window::testing::post(
                                    windows,
                                    {.kind = step == 1 ? window::EventKind::FocusLost : window::EventKind::FocusGained,
                                     .window = host.window()})
                                    .has_value());
            }
            ++step;
        }
        return host.frame(windows);
    }
    void stop(window::Windows& windows, const result::Status& status) override {
        host.stop(windows, status);
    }
};

/// The window host, its window left, covered by another, minimized, brought back and
/// then given the focus while something still lies over it.
struct Leaving final : window::Program {
    window_host::WindowHost& host;
    std::size_t told = 0;
    int frames = 0;

    explicit Leaving(window_host::WindowHost& player) : host(player) {
    }

    result::Status start(window::Windows& windows) override {
        return startedInFront(host, windows);
    }
    window::FrameOutcome frame(window::Windows& windows) override {
        constexpr std::array kTold = {std::pair{window::EventKind::FocusLost, window::Mode::Windowed},
                                      std::pair{window::EventKind::Occluded, window::Mode::Windowed},
                                      std::pair{window::EventKind::ModeChanged, window::Mode::Minimized},
                                      std::pair{window::EventKind::ModeChanged, window::Mode::Windowed},
                                      std::pair{window::EventKind::FocusGained, window::Mode::Windowed}};
        if (++frames % 4 == 0 && told < kTold.size()) {
            const auto& [kKind, kMode] = kTold[told++];
            if (kKind == window::EventKind::ModeChanged) {
                // X11 takes a minimized window off the screen, and says so first.
                const auto kTaken =
                    kMode == window::Mode::Minimized ? window::EventKind::Hidden : window::EventKind::Shown;
                RAWFRAME_EXPECT(window::testing::post(windows, {.kind = kTaken, .window = host.window()}).has_value());
            }
            RAWFRAME_EXPECT(
                window::testing::post(windows, {.kind = kKind, .window = host.window(), .mode = kMode}).has_value());
        }
        return host.frame(windows);
    }
    void stop(window::Windows& windows, const result::Status& status) override {
        host.stop(windows, status);
    }
};

/// The window host, its platform reporting a press over the viewport, then `end`,
/// at which the window forgets all that is held, then the pointer moved; and the
/// same of a press beside the viewport. No press is ever told let go of.
struct Pressing final : window::Program {
    window_host::WindowHost& host;
    window::EventKind end;
    /// Whether a pen does it, and not the mouse.
    bool pen;
    int frames = 0;

    Pressing(window_host::WindowHost& player, window::EventKind ending, bool withPen)
        : host(player), end(ending), pen(withPen) {
    }

    result::Status start(window::Windows& windows) override {
        return host.start(windows);
    }
    window::FrameOutcome frame(window::Windows& windows) override {
        ++frames;
        window::Event event{.window = host.window()};
        if (frames == 3) {
            event.kind = window::EventKind::ButtonDown;
            event.pointer = {.position = {.x = 10, .y = 10}, .buttons = 1, .button = window::MouseButton::Left};
        } else if (frames == 5) {
            event.kind = window::EventKind::CursorMoved;
            event.pointer = {.position = {.x = 20, .y = 10}, .buttons = 1};
        } else if (frames == 7 || frames == 11) {
            event.kind = end;
        } else if (end == window::EventKind::Suspending && (frames == 8 || frames == 12)) {
            event.kind = window::EventKind::Resumed;
        } else if (frames == 9 || frames == 13) {
            event.kind = window::EventKind::CursorMoved;
            event.pointer = {.position = {.x = 200, .y = 200}};
        } else if (frames == 10) {
            event.kind = window::EventKind::ButtonDown;
            event.pointer = {.position = {.x = 200, .y = 200}, .buttons = 1, .button = window::MouseButton::Left};
        }
        if (pen && (event.kind == window::EventKind::ButtonDown || event.kind == window::EventKind::CursorMoved)) {
            event.kind =
                event.kind == window::EventKind::ButtonDown ? window::EventKind::PenDown : window::EventKind::PenMoved;
            event.pen = {.position = event.pointer.position, .touching = event.pointer.buttons != 0};
        }
        if (event.kind != window::EventKind::None && host.window().valid()) {
            RAWFRAME_EXPECT(window::testing::post(windows, event).has_value());
        }
        return host.frame(windows);
    }
    void stop(window::Windows& windows, const result::Status& status) override {
        host.stop(windows, status);
    }
};

/// A preview's window, its platform reporting a press in it, the pointer
/// gone from the window with the button still held, as X11 and macOS say
/// it, then the focus lost; and which press was called off after each.
struct Previewing final : window::Program {
    window_host::WindowHost& host;
    const view::PreviewCamera& camera;
    int frames = 0;
    std::vector<std::uint64_t> calledOff;

    Previewing(window_host::WindowHost& player, const view::PreviewCamera& looking) : host(player), camera(looking) {
    }

    result::Status start(window::Windows& windows) override {
        return host.start(windows);
    }
    window::FrameOutcome frame(window::Windows& windows) override {
        ++frames;
        window::Event event{.window = host.window()};
        if (frames == 3) {
            event.kind = window::EventKind::ButtonDown;
            event.pointer = {.position = {.x = 10, .y = 10}, .buttons = 1, .button = window::MouseButton::Left};
        } else if (frames == 5) {
            event.kind = window::EventKind::CursorLeft;
            event.pointer = {.position = {.x = -5, .y = 10}, .buttons = 1};
        } else if (frames == 8) {
            event.kind = window::EventKind::FocusLost;
        }
        if (event.kind != window::EventKind::None && host.window().valid()) {
            RAWFRAME_EXPECT(window::testing::post(windows, event).has_value());
        }
        const window::FrameOutcome kOutcome = host.frame(windows);
        if (frames == 4 || frames == 7 || frames == 10) {
            calledOff.push_back(camera.calledOff());
        }
        return kOutcome;
    }
    void stop(window::Windows& windows, const result::Status& status) override {
        host.stop(windows, status);
    }
};

} // namespace

RAWFRAME_TEST(a_dialog_answers_its_paths_and_what_it_left_out) {
    using namespace std::string_view_literals;
    using Failure = view::FileDialogs::Failure;
    const auto kWhole = answersOf("/tmp/a.png\0/tmp/b c.txt\0"sv);
    RAWFRAME_EXPECT(kWhole.size() == 1 && kWhole[0].ticket == 7 &&
                    kWhole[0].paths == (std::vector<std::string>{"/tmp/a.png", "/tmp/b c.txt"}) &&
                    !kWhole[0].truncated && kWhole[0].failure == Failure::None && !kWhole[0].unsupported);
    // A file the platform cannot give as a path, here not UTF-8, left out.
    const auto kPartial = answersOf("/tmp/a.png\0/tmp/\xff.png\0"sv);
    RAWFRAME_EXPECT(kPartial.size() == 1 && kPartial[0].paths == std::vector<std::string>{"/tmp/a.png"} &&
                    kPartial[0].truncated && kPartial[0].failure == Failure::None);
}

RAWFRAME_TEST(a_dialog_that_gives_no_paths_says_why) {
    using namespace std::string_view_literals;
    using Failure = view::FileDialogs::Failure;
    // No file it could give: the dialog failed, which is no closing of it.
    const auto kNone = answersOf("/tmp/\xff.png\0"sv);
    RAWFRAME_EXPECT(kNone.size() == 1 && kNone[0].paths.empty() && kNone[0].failure == Failure::Failed &&
                    !kNone[0].unsupported);
    // Refused by the platform.
    const auto kRefused = answersOf("/tmp/a.png\0"sv, window::Outcome::Denied);
    RAWFRAME_EXPECT(kRefused.size() == 1 && kRefused[0].paths.empty() && kRefused[0].failure == Failure::Denied);
    // One file more than a dialog takes, 256, refused as a whole.
    std::string many;
    for (int each = 0; each < 257; ++each) {
        many += "/a";
        many += '\0';
    }
    const auto kMany = answersOf(many);
    RAWFRAME_EXPECT(kMany.size() == 1 && kMany[0].paths.empty() && kMany[0].failure == Failure::TooMany);
}

RAWFRAME_TEST(a_window_background_is_a_color) {
    for (const auto& [kValue, kTaken] :
         {std::pair{"#a9a2a3", true}, std::pair{"a9a2a3", false}, std::pair{"#a9a2a3ff", false}}) {
        auto configuration = composition::Configuration::parse(
            std::string{"host.maximum_iterations = 1\nwindow.background = "} + kValue + "\n");
        RAWFRAME_EXPECT(configuration.has_value());
        if (!configuration.has_value()) {
            return;
        }
        window_host::WindowHost player{
            host::HostRequest{.role = composition::TargetRole::Client, .configuration = &*configuration}, {}};
        Counted counted{player};
        RAWFRAME_EXPECT(window::testing::run(counted, window::RunSettings{}).has_value() == kTaken);
    }
}

// A shipping build refuses `host.drawing_ms`.
#if !RAWFRAME_SHIPPING
RAWFRAME_TEST(slow_iterations_one_a_frame) {
    // Each iteration holds 50 ms before it presents, longer than a frame
    // catches up for and than the Host's period, so each is due again as
    // it ends. Eight iterations take eight frames, not two of four.
    const auto kFrames = framesOf("host.drawing_ms = 50\nhost.maximum_iterations = 8\n", {});
    RAWFRAME_EXPECT(kFrames.has_value() && *kFrames >= 8);
}

// Without threads nothing holds an iteration, and every one is quick.
#if RAWFRAME_THREADS
RAWFRAME_TEST(slow_iterations_due_together_one_a_frame) {
    // Two iterations a second, each holding 50 ms. The first runs in the
    // first frame, the second frame begins 1.2 s after the Host started,
    // 0.7 s behind: more than a period, so the second and third
    // iterations are both due as it begins, and too little for the Host to
    // give up catching up (more than 0.95 s). The frame runs the second
    // only, which took longer than a frame catches up for, and the third,
    // which finds the bound of two reached, falls to a third frame.
    const auto kFrames = framesOf("host.iteration_rate = 2\nhost.drawing_ms = 50\nhost.maximum_iterations = 2\n",
                                  std::chrono::milliseconds{1150});
    RAWFRAME_EXPECT(kFrames.has_value() && *kFrames >= 3);
}
#endif
#endif

RAWFRAME_TEST(a_games_cursor_image_is_shown_until_it_asks_for_a_shape) {
    auto configuration = composition::Configuration::parse(std::string{kOneAFrame} + "host.maximum_iterations = 12\n");
    RAWFRAME_EXPECT(configuration.has_value());
    if (!configuration.has_value()) {
        return;
    }
    window_host::WindowHost player{host::HostRequest{
        .role = composition::TargetRole::Client, .registrars = kCursoring, .configuration = &*configuration}};
    Watching watching{player};
    RAWFRAME_EXPECT(window::testing::run(watching, window::RunSettings{}).has_value());
    // The image shows from the frame after it was asked, and goes with the
    // shape asked for after it.
    const auto kShown = std::ranges::find(watching.imaged, true);
    RAWFRAME_EXPECT(kShown != watching.imaged.end());
    RAWFRAME_EXPECT(kShown != watching.imaged.end() &&
                    std::find(kShown, watching.imaged.end(), false) != watching.imaged.end());
    RAWFRAME_EXPECT(!watching.imaged.empty() && !watching.imaged.back());
}

RAWFRAME_TEST(a_keyboard_the_player_closed_comes_back_at_a_tap) {
    auto configuration = composition::Configuration::parse(std::string{kOneAFrame} + "host.maximum_iterations = 20\n");
    RAWFRAME_EXPECT(configuration.has_value());
    if (!configuration.has_value()) {
        return;
    }
    window_host::WindowHost player{host::HostRequest{
        .role = composition::TargetRole::Client, .registrars = kTapping, .configuration = &*configuration}};
    Closing closing{player};
    RAWFRAME_EXPECT(window::testing::run(closing, window::RunSettings{}).has_value());
    // As the field took the focus, and as it was tapped; in between it stayed
    // closed.
    RAWFRAME_EXPECT(closing.shown == 2 && !closing.shows);
}

RAWFRAME_TEST(a_press_is_called_off_when_the_window_loses_focus_or_forgets_it) {
    auto configuration = composition::Configuration::parse(std::string{kOneAFrame} + "host.maximum_iterations = 18\n");
    RAWFRAME_EXPECT(configuration.has_value());
    if (!configuration.has_value()) {
        return;
    }
    // A suspending application is told of what its window forgot alone, as
    // Windows does when a menu takes a held button.
    for (const auto& [kEnd, kPen] : {std::pair{window::EventKind::FocusLost, false},
                                     std::pair{window::EventKind::Suspending, false},
                                     std::pair{window::EventKind::FocusLost, true}}) {
#if (defined(__APPLE__) && TARGET_OS_IPHONE) || defined(__ANDROID__)
        // A finger there, which no viewport is handed.
        if (kPen) {
            continue;
        }
#endif
        handed.clear();
        letGoOver.clear();
        window_host::WindowHost player{host::HostRequest{
            .role = composition::TargetRole::Client, .registrars = kShowing, .configuration = &*configuration}};
        Pressing pressing{player, kEnd, kPen};
        RAWFRAME_EXPECT(window::testing::run(pressing, window::RunSettings{}).has_value());
        // The press is handed over. Its end tells the viewport the pointer left,
        // so it calls off what the press held, and the pointer moved outside it
        // after is no longer its, as no press is held.
        using Kind = world_tooling::WindowInput::Kind;
        // A pen set down comes there first.
        std::vector<Kind> expected{Kind::Press, Kind::Move, Kind::Leave};
        if (kPen) {
            expected.insert(expected.begin(), Kind::Move);
        }
        RAWFRAME_EXPECT(handed == expected);
        // The UI hears its press let go of over nothing, so that it drops
        // nothing.
        RAWFRAME_EXPECT(!letGoOver.empty() && !std::ranges::contains(letGoOver, true));
    }
}

RAWFRAME_TEST(a_press_while_the_game_is_covered_reaches_nobody) {
    auto configuration = composition::Configuration::parse(std::string{kOneAFrame} + "host.maximum_iterations = 16\n");
    RAWFRAME_EXPECT(configuration.has_value());
    if (!configuration.has_value()) {
        return;
    }
    pressedAt.clear();
    iterationsRun = 0;
    world_tooling::Injection injection;
    window_host::WindowHost player{host::HostRequest{.role = composition::TargetRole::Client,
                                                     .registrars = kCovering,
                                                     .configuration = &*configuration},
                                   window_host::WindowHostSettings{.injection = &injection}};
    Covered covered{player, injection};
    RAWFRAME_EXPECT(window::testing::run(covered, window::RunSettings{}).has_value());
    // The pointer is where it went meanwhile, once the cover is off, and what is
    // held since then counts, also after the window had lost the focus. A tool is
    // told that its press was refused.
    RAWFRAME_EXPECT((covered.injected == std::vector<bool>{false, true}));
    RAWFRAME_EXPECT(preferred == "tr-TR,en-US");
    RAWFRAME_EXPECT((pressedAt == std::vector<std::array<float, 2>>{{30, 40}, {80, 90}, {60, 70}}));
    RAWFRAME_EXPECT(covered.lettingGo == kLettingGo.size() && covered.uncovered == held);
    RAWFRAME_EXPECT(std::abs(held[0] - 0.75F) < 0.001F && std::abs(held[1] + 0.25F) < 0.001F && held[2] == 1 &&
                    held[3] == 0);
}

RAWFRAME_TEST(a_gamepad_plays_the_game_its_player_is_at) {
    enum class Without : std::uint8_t {
        Nothing,
        Setting,
        Headset
    };
    for (const Without kWithout : {Without::Nothing, Without::Setting, Without::Headset}) {
        auto configuration = composition::Configuration::parse(
            std::string{kOneAFrame} + "host.maximum_iterations = 24\n" +
            (kWithout == Without::Setting ? "input.gamepads_unfocused = true\n" : ""));
        RAWFRAME_EXPECT(configuration.has_value());
        if (!configuration.has_value()) {
            return;
        }
        pressedAt.clear();
        iterationsRun = 0;
        held = {};
        headset = kWithout == Without::Headset;
        window_host::WindowHost player{host::HostRequest{
            .role = composition::TargetRole::Client, .registrars = kCovering, .configuration = &*configuration}};
        Behind behind{player};
        RAWFRAME_EXPECT(window::testing::run(behind, window::RunSettings{}).has_value());
        headset = false;
        // Once its window has lost the focus, nothing, but where a setting has it
        // play on, a headset shows the game, or the system tells of no focus.
        const std::vector<float> kExpected = kTellsFocus && kWithout == Without::Nothing
                                                 ? std::vector<float>{0.5F, 0, 0, 1}
                                                 : std::vector<float>{0.5F, 0.5F, 1, 1};
        RAWFRAME_EXPECT(std::ranges::equal(behind.read, kExpected, [](float one, float other) {
            return std::abs(one - other) < 0.001F;
        }));
    }
}

RAWFRAME_TEST(a_window_left_is_behind_under_another_too_until_it_is_minimized) {
    const auto kConfiguration =
        composition::Configuration::parse(std::string{kOneAFrame} + "host.maximum_iterations = 30\n");
    RAWFRAME_EXPECT(kConfiguration.has_value());
    if (!kConfiguration.has_value()) {
        return;
    }
    using composition::Shown;
    for (const bool kHeadset : {false, true}) {
        stood.clear();
        headset = kHeadset;
        window_host::WindowHost player{host::HostRequest{
            .role = composition::TargetRole::Client, .registrars = kCovering, .configuration = &*kConfiguration}};
        Leaving leaving{player};
        RAWFRAME_EXPECT(window::testing::run(leaving, window::RunSettings{}).has_value());
        headset = false;
        // The platform's word of the focus comes after the first frame. A player in a
        // headset is at the game however its window stands, and so is one on iOS, whose
        // system tells that the program is left by suspending it.
        stood.erase(stood.begin(), std::ranges::find(stood, Shown::InFront));
        const std::vector<Shown> kExpected =
            kTellsFocus && !kHeadset
                ? std::vector<Shown>{Shown::InFront, Shown::Behind, Shown::Minimized, Shown::Behind, Shown::InFront}
                : std::vector<Shown>{Shown::InFront};
        RAWFRAME_EXPECT(stood == kExpected);
    }
}

RAWFRAME_TEST(a_press_outlives_the_pointer_leaving_a_previews_window_but_not_its_focus) {
    auto configuration = composition::Configuration::parse(std::string{kOneAFrame} + "host.maximum_iterations = 14\n");
    RAWFRAME_EXPECT(configuration.has_value());
    if (!configuration.has_value()) {
        return;
    }
    view::PreviewCamera camera;
    camera.look(view::lookingAt({0, 5, 10}, {0, 0, 0}, 1.0F));
    window_host::WindowHost player{host::HostRequest{.role = composition::TargetRole::Client,
                                                     .registrars = kCursoring,
                                                     .configuration = &*configuration},
                                   window_host::WindowHostSettings{.preview = &camera}};
    Previewing previewing{player, camera};
    RAWFRAME_EXPECT(window::testing::run(previewing, window::RunSettings{}).has_value());
    RAWFRAME_EXPECT(camera.clicks() == 1);
    RAWFRAME_EXPECT((previewing.calledOff == std::vector<std::uint64_t>{0, 0, 1}));
}

namespace {

/// What `pen` makes of a record of its own at `x`, `milliseconds` in.
std::vector<window::Event>
penAt(window_host::Pen& pen, window::EventKind kind, float x, std::uint64_t milliseconds, bool captured = false) {
    return pen.played({.kind = kind, .timeNs = milliseconds * 1'000'000, .pen = {.position = {.x = x, .y = 5}}},
                      captured);
}

std::vector<window::EventKind> kindsOf(const std::vector<window::Event>& made) {
    std::vector<window::EventKind> kinds;
    for (const window::Event& kEach : made) {
        kinds.push_back(kEach.kind);
    }
    return kinds;
}

} // namespace

RAWFRAME_TEST(a_pen_is_the_mouse_on_a_desktop) {
    using enum window::EventKind;
    using Kinds = std::vector<window::EventKind>;
    window_host::Pen pen{window_host::Pen::As::Mouse};
    RAWFRAME_EXPECT(pen.played({.kind = KeyDown, .key = {.modifiers = 1}}, false).empty());
    // It comes in, and hovers.
    RAWFRAME_EXPECT((kindsOf(penAt(pen, PenMoved, 10, 0)) == Kinds{CursorEntered, CursorMoved}));
    const auto kDown = penAt(pen, PenDown, 10, 10);
    RAWFRAME_EXPECT(kindsOf(kDown) == Kinds{ButtonDown});
    RAWFRAME_EXPECT(kDown.back().pointer.button == window::MouseButton::Left && kDown.back().pointer.buttons == 1 &&
                    kDown.back().pointer.modifiers == 1);
    // Held still for long, it is still there.
    const auto kBarrel = penAt(pen, PenButtonDown, 12, 900);
    RAWFRAME_EXPECT((kindsOf(kBarrel) == Kinds{CursorMoved, ButtonDown}));
    RAWFRAME_EXPECT(kBarrel.back().pointer.button == window::MouseButton::Right && kBarrel.back().pointer.buttons == 3);
    RAWFRAME_EXPECT(kindsOf(penAt(pen, PenUp, 12, 910)) == Kinds{ButtonUp});
    RAWFRAME_EXPECT(kindsOf(penAt(pen, PenButtonUp, 12, 920)) == Kinds{ButtonUp});
    // The window forgot a press: its end is nobody's.
    RAWFRAME_EXPECT(!penAt(pen, PenDown, 12, 930).empty());
    RAWFRAME_EXPECT(pen.played({.kind = FocusLost}, false).empty());
    RAWFRAME_EXPECT((kindsOf(penAt(pen, PenUp, 12, 940)) == Kinds{CursorEntered, CursorMoved}));
}

RAWFRAME_TEST(a_pen_held_in_one_window_is_let_go_there_whatever_another_forgets) {
    using enum window::EventKind;
    constexpr window::WindowId kFirst{.index = 1, .generation = 1};
    constexpr window::WindowId kSecond{.index = 2, .generation = 1};
    for (const auto& [kAs, kEnd] :
         {std::pair{window_host::Pen::As::Mouse, ButtonUp}, std::pair{window_host::Pen::As::Finger, TouchUp}}) {
        window_host::Pen pen{kAs};
        const auto kPen = [&pen](window::EventKind kind, window::WindowId window) {
            return pen.played({.kind = kind, .window = window, .pen = {.position = {.x = 3, .y = 4}}}, false);
        };
        RAWFRAME_EXPECT(!kPen(PenDown, kSecond).empty());
        for (const window::EventKind kForgets : {FocusLost, InputStateReset, WindowDestroyed}) {
            RAWFRAME_EXPECT(kPen(kForgets, kFirst).empty());
        }
        const auto kUp = kPen(PenUp, kSecond);
        RAWFRAME_EXPECT(kindsOf(kUp) == std::vector<window::EventKind>{kEnd} && kUp.back().window == kSecond);
        // Its own it does forget.
        RAWFRAME_EXPECT(!kPen(PenDown, kSecond).empty());
        RAWFRAME_EXPECT(kPen(FocusLost, kSecond).empty());
        RAWFRAME_EXPECT(!std::ranges::contains(kindsOf(kPen(PenUp, kSecond)), kEnd));
    }
}

RAWFRAME_TEST(a_pen_turns_a_view_that_holds_the_pointer) {
    using enum window::EventKind;
    using Kinds = std::vector<window::EventKind>;
    window_host::Pen pen{window_host::Pen::As::Mouse};
    RAWFRAME_EXPECT(kindsOf(penAt(pen, PenMoved, 10, 0, true)) == Kinds{CursorEntered});
    const auto kMoved = penAt(pen, PenMoved, 14, 10, true);
    RAWFRAME_EXPECT(kindsOf(kMoved) == Kinds{RawPointerDelta});
    RAWFRAME_EXPECT(kMoved.back().motion.x == 4 && kMoved.back().motion.y == 0);
    // Lifted away and set down elsewhere, it turns nothing by the way between.
    RAWFRAME_EXPECT((kindsOf(penAt(pen, PenDown, 500, 400, true)) == Kinds{CursorEntered, ButtonDown}));
}

RAWFRAME_TEST(a_pen_is_a_finger_on_glass) {
    using enum window::EventKind;
    using Kinds = std::vector<window::EventKind>;
    window_host::Pen pen{window_host::Pen::As::Finger};
    RAWFRAME_EXPECT(penAt(pen, PenMoved, 10, 0).empty());
    const auto kDown = penAt(pen, PenDown, 10, 10);
    RAWFRAME_EXPECT(kindsOf(kDown) == Kinds{TouchDown});
    RAWFRAME_EXPECT(penAt(pen, PenButtonDown, 10, 15).empty());
    const auto kMoved = penAt(pen, PenMoved, 20, 20);
    RAWFRAME_EXPECT(kindsOf(kMoved) == Kinds{TouchMoved});
    RAWFRAME_EXPECT(kMoved.back().touch.id == kDown.back().touch.id && kMoved.back().touch.position.x == 20);
    RAWFRAME_EXPECT(kindsOf(penAt(pen, PenUp, 20, 30)) == Kinds{TouchUp});
    RAWFRAME_EXPECT(penAt(pen, PenMoved, 20, 40).empty());
}
