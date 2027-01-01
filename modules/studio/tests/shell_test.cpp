// Studio's shell as its window drives it: a pointer, a keyboard and the
// windows of its panels, lent as the window host lends them, over a game of
// the test's own.

#include "rawframe/composition/composition.h"
#include "rawframe/composition/configuration.h"
#include "rawframe/execution/cancellation.h"
#include "rawframe/execution/time.h"
#include "rawframe/studio/registrar.h"
#include "rawframe/test/executors.h"
#include "rawframe/test/scratch.h"
#include "rawframe/test/test.h"
#include "rawframe/ui/access.h"
#include "rawframe/ui/frames.h"
#include "rawframe/view/asides.h"
#include "rawframe/view/pointing.h"
#include "rawframe/view/typing.h"
#include "rawframe/world_tooling/forwarding.h"

#include <array>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

using namespace rawframe;

namespace {

/// Studio's frames, found through a participant of the test's own.
ui::UiFrames* frames = nullptr;

constexpr std::string_view kNeeds[] = {ui::kUiFrames.name};

result::Result<composition::ParticipantOwner> makeFinder(composition::ParticipantContext& context) noexcept {
    RAWFRAME_TRY_ASSIGN(frames, context.capability(ui::kUiFrames));
    struct Finder final : composition::Participant {};
    return composition::ParticipantOwner{new Finder{}};
}

void registerFinder(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "test.frames_finder",
        .factory = &makeFinder,
        .scope = composition::LifetimeScope::World,
        .requiredCapabilities = kNeeds,
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
    });
}

const std::array<composition::RegistrarEntry, 2> kRegistrars = {
    composition::RegistrarEntry{"studio", &studio::registerParticipants, studio::kScopes},
    composition::RegistrarEntry{"test", &registerFinder, studio::kScopes},
};

constexpr std::array<std::string_view, 5> kLent = {view::kUiPointing.name,
                                                   view::kUiTyping.name,
                                                   view::kWindowAsides.name,
                                                   ui::kAccessSeat.name,
                                                   world_tooling::kForwarding.name};

using Kind = view::WindowAsides::Happened::Kind;
using Point = std::array<float, 2>;

constexpr float kApartWidth = 1200;
constexpr float kApartHeight = 400;

/// The two numbers at `at` in `line`, one character between them. Read by
/// `from_chars`, since `scanf` takes `0x24` for one number.
bool pairAt(const std::string& line, std::size_t at, Point& read) {
    const char* const kEnd = line.data() + line.size();
    const auto kFirst = std::from_chars(line.data() + at, kEnd, read[0]);
    return kFirst.ec == std::errc{} && kFirst.ptr != kEnd &&
           std::from_chars(kFirst.ptr + 1, kEnd, read[1]).ec == std::errc{};
}

/// Studio on a copy of a sample game, its Assets in a window of their own or under the
/// scene, after `prepare` has changed the copy.
class Studio {
public:
    explicit Studio(bool assetsApart,
                    std::string sample = "runners",
                    void (*prepare)(const std::filesystem::path& game) = nullptr)
        : sample_{std::move(sample)} {
        std::error_code error;
        std::filesystem::remove_all(directory_, error);
        std::filesystem::create_directories(directory_, error);
        std::filesystem::copy(std::filesystem::path{RAWFRAME_SAMPLE_GAMES} / sample_,
                              game(),
                              std::filesystem::copy_options::recursive,
                              error);
        if (prepare != nullptr) {
            prepare(game());
        }
        std::ofstream{directory_ / "studio.preferences", std::ios::binary}
            << (assetsApart
                    ? R"({"kind":"rawframe.studio.preferences","formatVersion":1,"apartPanels":[{"name":"Assets"}]})"
                    : R"({"kind":"rawframe.studio.preferences","formatVersion":1})");
        auto settings = composition::Configuration::parse(
            "studio.game = " + (game() / (sample_ + ".game")).generic_string() +
            "\nstudio.preferences = " + (directory_ / "studio.preferences").generic_string() +
            "\nstudio.play.directory = " + (directory_ / "play").generic_string() + "\n");
        std::vector<composition::Problem> problems;
        auto plan = composition::compose({.registrars = kRegistrars,
                                          .lent = kLent,
                                          .shutdownBudget = execution::MonotonicDuration::fromMilliseconds(9000)},
                                         problems);
        for (const composition::Problem& kProblem : problems) {
            std::fprintf(stderr, "problem: %s: %s\n", kProblem.subject.c_str(), kProblem.detail.c_str());
        }
        RAWFRAME_EXPECT(plan.has_value() && settings.has_value() && seat_.open({}).has_value());
        if (!plan.has_value() || !settings.has_value()) {
            return;
        }
        plan_.emplace(std::move(*plan));
        settings_.emplace(std::move(*settings));
        composition_.emplace(*plan_,
                             composition::HostServices{.clock = &clock_,
                                                       .scope = &root_,
                                                       .cpu = &test::cpuExecutor(),
                                                       .blockingIo = &test::blockingIoExecutor(),
                                                       .configuration = &*settings_,
                                                       .lent = lent_});
        RAWFRAME_EXPECT(composition_->start().has_value() && frames != nullptr);
        if (frames != nullptr) {
            frames->resize(1600, 900, false);
        }
        run(8);
    }
    Studio(const Studio&) = delete;
    Studio& operator=(const Studio&) = delete;
    ~Studio() {
        if (composition_.has_value()) {
            composition_->stop();
        }
        frames = nullptr;
        std::error_code error;
        std::filesystem::remove_all(directory_, error);
    }

    /// Frames as the window host runs them, its panels' windows opened as
    /// they are asked for.
    void run(int count) {
        for (int each = 0; each < count; ++each) {
            for (const view::WindowAsides::Asked& kAsked : asides_.asked()) {
                if (kAsked.close) {
                    apart_.reset();
                    continue;
                }
                apart_ = kAsked.key;
                asides_.happened({.key = kAsked.key, .kind = Kind::Opened, .window = kAsked.key + 1});
                pending_ = kAsked.key + 1;
            }
            clock_.advance(execution::MonotonicDuration::fromMilliseconds(17));
            for (std::size_t phase = 0; phase < composition::kHostPhaseCount; ++phase) {
                composition_->runHostPhase(static_cast<composition::HostPhase>(phase),
                                           {.iteration = iteration_, .now = clock_.now()});
            }
            ++iteration_;
            if (pending_ != 0) {
                frames->resizeAside(std::exchange(pending_, 0),
                                    static_cast<std::uint32_t>(kApartWidth),
                                    static_cast<std::uint32_t>(kApartHeight));
            }
            static_cast<void>(seat_.update());
        }
    }

    /// Whether what lands on the viewport is handed to the scene there.
    [[nodiscard]] bool viewportTakesInput() const {
        return forwarding_.area().has_value();
    }
    [[nodiscard]] std::optional<std::uint64_t> apart() const {
        return apart_;
    }

    /// The panel's window told what its pointer did there.
    void tell(Kind kind, Point at = {}, bool secondary = false) {
        asides_.happened({.key = apart_.value_or(0),
                          .kind = kind,
                          .x = at[0],
                          .y = at[1],
                          .mainX = at[0] + 1700,
                          .mainY = at[1],
                          .secondary = secondary});
    }
    /// Presses along the panel's first row of cards from its right end, where no
    /// scene lies, until one is held.
    bool holdAnAsset() {
        for (float x = kApartWidth - 20; x > 0; x -= 40) {
            tell(Kind::Pressed, {x, 150});
            run(2);
            if (!viewportTakesInput()) {
                return true;
            }
            tell(Kind::Released, {x, 150});
            run(2);
        }
        return false;
    }

    void chord(std::string_view keys) {
        typing_.type({.kind = view::Typing::Kind::Chord, .text = std::string{keys}});
        run(3);
    }
    void press(Point at) {
        pointing_.pointAt(at[0], at[1]);
        pointing_.pressed(at[0], at[1]);
        run(1);
    }
    /// A finger put on the first control named `name` and lifted; the keyboard
    /// a field asks for by then, none where none is edited.
    std::optional<std::uint64_t> touch(std::string_view name) {
        const std::optional<Point> kAt = middleOf(name);
        RAWFRAME_EXPECT(kAt.has_value());
        for (const auto kTouching : {view::UiPointing::Touching::Down, view::UiPointing::Touching::Up}) {
            pointing_.touched(kTouching, 1, kAt.value_or(Point{})[0], kAt.value_or(Point{})[1]);
            run(1);
        }
        return typing_.editing() ? std::optional{typing_.asked()} : std::nullopt;
    }
    void moveTo(Point at) {
        pointing_.pointAt(at[0], at[1]);
        run(1);
    }
    void release() {
        pointing_.released();
        run(2);
    }

    /// The middle of the first control the window names `name`, from the tree
    /// a screen reader is given: a line a node, its size and its place in the
    /// one it is indented under.
    [[nodiscard]] std::optional<Point> middleOf(std::string_view name) const {
        std::istringstream lines{seat_.access() != nullptr ? seat_.access()->written() : std::string{}};
        const std::string kLabel = "label=\"" + std::string{name} + "\"";
        std::vector<Point> places;
        for (std::string line; std::getline(lines, line);) {
            const std::size_t kDepth = line.find_first_not_of(' ') / 2;
            const std::size_t kAt = line.find(" @");
            const std::size_t kSize = line.rfind(' ', kAt - 1);
            Point at{};
            Point size{};
            if (kAt == std::string::npos || !pairAt(line, kAt + 2, at) || !pairAt(line, kSize + 1, size)) {
                return std::nullopt;
            }
            places.resize(kDepth);
            if (kDepth != 0) {
                at = {at[0] + places.back()[0], at[1] + places.back()[1]};
            }
            places.push_back(at);
            if (line.find(kLabel) != std::string::npos) {
                return Point{at[0] + (size[0] / 2), at[1] + (size[1] / 2)};
            }
        }
        return std::nullopt;
    }
    /// The copy's folder, and a file of it as Studio wrote it.
    [[nodiscard]] std::filesystem::path game() const {
        return directory_ / sample_;
    }
    [[nodiscard]] std::string written(std::string_view file) const {
        std::ifstream stream{game() / file, std::ios::binary};
        return {std::istreambuf_iterator<char>{stream}, {}};
    }

private:
    std::string sample_;
    std::filesystem::path directory_ = test::scratchDirectory("studio-shell");
    view::UiPointing pointing_;
    view::UiTyping typing_;
    view::WindowAsides asides_;
    ui::AccessSeat seat_;
    world_tooling::Forwarding forwarding_;
    std::array<composition::LentCapability, 5> lent_ = {{
        {view::kUiPointing.name, composition::provideAs(pointing_)},
        {view::kUiTyping.name, composition::provideAs(typing_)},
        {view::kWindowAsides.name, composition::provideAs(asides_)},
        {ui::kAccessSeat.name, composition::provideAs(seat_)},
        {world_tooling::kForwarding.name, composition::provideAs(forwarding_)},
    }};
    execution::ManualClock clock_;
    execution::CancellationScope root_{clock_};
    std::optional<composition::Configuration> settings_;
    std::optional<composition::Plan> plan_;
    std::optional<composition::Composition> composition_;
    std::uint64_t iteration_ = 0;
    std::uint64_t pending_ = 0;
    std::optional<std::uint64_t> apart_;
};

/// The runner's clip in the air with its keys at `times`, as Studio writes one.
void writeClip(const std::filesystem::path& game, std::initializer_list<std::string_view> times) {
    std::string text;
    {
        std::ifstream file{std::filesystem::path{RAWFRAME_SAMPLE_GAMES} / "runners" / "runner" / "air.rfanim",
                           std::ios::binary};
        text.assign(std::istreambuf_iterator<char>{file}, {});
    }
    std::erase(text, '\r');
    const std::size_t kFirst = text.find("        {");
    const std::string kKey = text.substr(kFirst, text.find("        }", kFirst) + 9 - kFirst);
    std::string keys;
    for (const std::string_view kTime : times) {
        std::string key = kKey;
        key.replace(key.find("0,"), 1, kTime);
        keys += (keys.empty() ? "" : ",\n") + key;
    }
    std::ofstream{game / "runner" / "air.rfanim", std::ios::binary} << text.replace(kFirst, kKey.size(), keys);
}

} // namespace

RAWFRAME_TEST(ThePanelsWindowGivesTheViewportItsInputBackHoweverItCloses) {
    Studio studio{true};
    RAWFRAME_EXPECT(studio.apart().has_value() && studio.viewportTakesInput());
    // By the tree made anew, which closes every panel's window and opens it
    // again.
    RAWFRAME_EXPECT(studio.holdAnAsset());
    studio.chord("Ctrl+Alt+R");
    studio.run(4);
    RAWFRAME_EXPECT(studio.apart().has_value() && studio.viewportTakesInput());
    // And by its own close button.
    RAWFRAME_EXPECT(studio.holdAnAsset());
    studio.tell(Kind::Closed);
    studio.run(4);
    RAWFRAME_EXPECT(!studio.apart().has_value() && studio.viewportTakesInput());
}

RAWFRAME_TEST(AGameWithNoSceneKeepsItsViewportThroughAnotherLayout) {
    Studio studio{false, "crates"};
    RAWFRAME_EXPECT(studio.middleOf("Viewport").has_value());
    studio.chord("Ctrl+Alt+R");
    studio.run(4);
    RAWFRAME_EXPECT(studio.middleOf("Viewport").has_value());
}

RAWFRAME_TEST(OnlyAFingerOnTheFieldAsksForItsKeyboardAgain) {
    Studio studio{false};
    const auto kFirst = studio.touch("Search assets");
    RAWFRAME_EXPECT(kFirst.has_value());
    // One whose press leaves the field edited.
    RAWFRAME_EXPECT(studio.touch("Handles: World") == kFirst);
    const auto kAgain = studio.touch("Search assets");
    RAWFRAME_EXPECT(kAgain.has_value() && kAgain != kFirst);
}

RAWFRAME_TEST(AMenuOpenInAPanelsWindowClosesWithIt) {
    Studio studio{true};
    studio.tell(Kind::Pressed, {20, 20}, true);
    studio.run(2);
    RAWFRAME_EXPECT(studio.apart().has_value() && !studio.viewportTakesInput());
    studio.tell(Kind::Closed);
    studio.run(4);
    RAWFRAME_EXPECT(!studio.apart().has_value() && studio.viewportTakesInput());
}

RAWFRAME_TEST(ARowHeldThroughAnUndoIsTheEntityThatWasPressed) {
    Studio studio{false};
    const auto kCard = studio.middleOf("level.scene");
    RAWFRAME_EXPECT(kCard.has_value());
    studio.press(kCard.value_or(Point{}));
    studio.release();
    const auto kWall = studio.middleOf("west wall");
    RAWFRAME_EXPECT(kWall.has_value());
    if (!kWall.has_value()) {
        return;
    }
    studio.press(*kWall);
    studio.release();
    studio.chord("Delete");
    const auto kSlope = studio.middleOf("west slope");
    const auto kLast = studio.middleOf("steep slope");
    RAWFRAME_EXPECT(!studio.middleOf("west wall").has_value() && kSlope.has_value() && kLast.has_value());
    if (!kSlope.has_value() || !kLast.has_value()) {
        return;
    }
    // Held, the wall comes back before it, and every row moves down by one.
    studio.press(*kSlope);
    studio.chord("Ctrl+Z");
    const auto kGround = studio.middleOf("ground");
    RAWFRAME_EXPECT(studio.middleOf("west wall").has_value() && kGround.has_value());
    studio.moveTo(kGround.value_or(Point{}));
    studio.release();
    // What follows the ground now is the slope that was pressed, not what
    // stands in its place.
    const std::string kScene = studio.written("level.scene");
    const std::size_t kAttached = kScene.find("\"rawframe.physics2d.attach\": {");
    RAWFRAME_EXPECT(kAttached != std::string::npos &&
                    kScene.rfind("\"name\": \"", kAttached) == kScene.find("\"name\": \"west slope\""));
}

RAWFRAME_TEST(AKeyHeldWhileItsClipChangesIsNotAnotherOne) {
    Studio studio{false, "runners", [](const std::filesystem::path& game) {
                      writeClip(game, {"0", "0.5"});
                  }};
    // Its folder chosen, so that its card is the first.
    for (const std::string_view kNext : {"runner", "runner/air.rfanim"}) {
        const auto kAt = studio.middleOf(kNext);
        RAWFRAME_EXPECT(kAt.has_value());
        studio.press(kAt.value_or(Point{}));
        studio.release();
    }
    const auto kFirst = studio.middleOf("track 1 discrete at 0");
    const auto kKey = studio.middleOf("track 1 discrete at 0.5");
    RAWFRAME_EXPECT(kFirst.has_value() && kKey.has_value());
    if (!kFirst.has_value() || !kKey.has_value()) {
        return;
    }
    // Carried a tenth of a second back, with another key put before it from
    // outside meanwhile: neither moves.
    const Point kTo{(*kKey)[0] - (((*kKey)[0] - (*kFirst)[0]) / 5), (*kKey)[1]};
    studio.press(*kKey);
    writeClip(studio.game(), {"0", "0.25", "0.5"});
    const std::string kOutside = studio.written("runner/air.rfanim");
    studio.moveTo(kTo);
    studio.release();
    RAWFRAME_EXPECT(studio.written("runner/air.rfanim") == kOutside);
    // Pressed again, it is the one that moves.
    const auto kNow = studio.middleOf("track 1 discrete at 0.5");
    RAWFRAME_EXPECT(kNow.has_value());
    studio.press(kNow.value_or(Point{}));
    studio.moveTo(kTo);
    studio.release();
    RAWFRAME_EXPECT(studio.middleOf("track 1 discrete at 0.4").has_value() &&
                    studio.middleOf("track 1 discrete at 0.25").has_value());
}
