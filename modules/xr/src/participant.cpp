#include "rawframe/composition/composition.h"
#include "rawframe/composition/configuration.h"
#include "rawframe/input/feed.h"
#include "rawframe/input_kest/sources.h"
#include "rawframe/render/headset.h"
#include "rawframe/view/headset.h"
#include "rawframe/view/pointing.h"
#include "rawframe/xr/registrar.h"
#include "rawframe/xr/runtime.h"
#include "rawframe/xr/session.h"

#include <array>
#include <memory>
#include <optional>
#include <string>

namespace rawframe::xr {

namespace {

constexpr diagnostics::EventIdentity kReady{"xr", "xr_ready"};
constexpr diagnostics::EventIdentity kUnavailable{"xr", "xr_unavailable"};
constexpr diagnostics::EventIdentity kIgnored{"xr", "xr_overrides_ignored"};
constexpr diagnostics::EventIdentity kState{"xr", "xr_session_state"};
constexpr diagnostics::EventIdentity kProfiles{"xr", "xr_profiles"};
constexpr diagnostics::EventIdentity kFailed{"xr", "xr_failed"};
constexpr diagnostics::EventIdentity kSummary{"xr", "xr_summary"};
constexpr std::string_view kProvided[] = {
    render::kHeadset.name, view::kHeadsetEyes.name, view::kHeadsetHands.name, input_kest::kTrackedHands.name};
constexpr std::string_view kMayUse[] = {input_kest::kFeed.name, view::kUiPointing.name, view::kHeadsetAway.name};
constexpr std::uint32_t kServer = composition::only(composition::TargetRole::DedicatedServer);

/// The headset's controllers, both hands one device of the controller
/// class, numbered far past the window's devices (its keyboard,
/// mouse, and touch screen, then its gamepads counted up from four).
constexpr input::DeviceId kHands{0x7852'0000};

/// Each hand's controls, the left hand's first.
struct HandControls {
    input::Control select;
    input::Control menu;
    input::Control grip;
    input::Control aim;
    input::Control pointer;
};

/// A hand's pointer while its aim misses the panel: far outside it, where
/// no UI is.
constexpr std::array<float, 2> kAway = {-1'000'000, -1'000'000};

HandControls handControls(std::string_view side) noexcept {
    const auto kNamed = [side](std::string_view control) {
        return *input::controlNamed(input::DeviceClass::Controller, std::string{control} + "_" + std::string{side});
    };
    return {.select = kNamed("select"),
            .menu = kNamed("menu"),
            .grip = kNamed("grip"),
            .aim = kNamed("aim"),
            .pointer = kNamed("pointer")};
}

constexpr std::array<std::string_view, 9> kStateNames = {
    "unknown", "idle", "ready", "synchronized", "visible", "focused", "stopping", "loss_pending", "exiting"};

/// The headset, as the render module draws for it: the runtime's system,
/// opened at load so the device is made by it, and a session made on the
/// device the first time a frame is planned on it. Each Host iteration it
/// begins the session's frame in `presentation_extract`, before anything
/// draws, and tells the eyes the frame shows; the frame is ended
/// once drawn, or undrawn in `frame_end`.
class HeadsetParticipant final : public composition::Participant, public render::Headset {
public:
    result::Status load(composition::ParticipantContext& context) {
        const std::optional<std::string_view> kWanted = context.configuration().text("xr.headset");
        if (!kWanted.has_value() || *kWanted == "false") {
            return {};
        }
        if (*kWanted != "true") {
            return std::unexpected<result::Error>{result::fail(result::ErrorClass::InvalidArgument,
                                                               composition::kCompositionDomain,
                                                               code(composition::CompositionError::BadConfiguration),
                                                               "xr.headset is true or false")
                                                      .error()};
        }
        asked_ = true;
        // The UI's panel: 1280 by 720 pixels unless configured; a
        // side of nought shows none, the UI drawn over the eyes' mirror.
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kPanelWidth,
                            context.configuration().unsignedInteger("xr.panel_width", 1280));
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kPanelHeight,
                            context.configuration().unsignedInteger("xr.panel_height", 720));
        if (kPanelWidth > 4096 || kPanelHeight > 4096) {
            return std::unexpected<result::Error>{result::fail(result::ErrorClass::InvalidArgument,
                                                               composition::kCompositionDomain,
                                                               code(composition::CompositionError::BadConfiguration),
                                                               "xr.panel_width and xr.panel_height are 0 to 4096")
                                                      .error()};
        }
        panel_ = {.width = static_cast<std::uint32_t>(kPanelWidth), .height = static_cast<std::uint32_t>(kPanelHeight)};
        if (context.has(input_kest::kFeed.name)) {
            RAWFRAME_TRY_ASSIGN(feed_, context.capability(input_kest::kFeed));
        }
        if (context.has(view::kUiPointing.name)) {
            RAWFRAME_TRY_ASSIGN(pointing_, context.capability(view::kUiPointing));
        }
        if (context.has(view::kHeadsetAway.name)) {
            RAWFRAME_TRY_ASSIGN(away_, context.capability(view::kHeadsetAway));
        }
        // The system's active runtime, or one a trusted configuration names;
        // never one an environment variable names.
        const std::string kManifest = context.configuration().path("xr.runtime").value_or("");
        auto runtime = Runtime::open({.manifest = kManifest});
        if (!runtime.has_value()) {
            // Played flat: the headset is not present.
            unavailable_ = std::string{runtime.error().description()};
            for (const result::ContextField& kField : runtime.error().context()) {
                if (kField.key == "ignored") {
                    ignored_ = std::string{kField.value};
                }
            }
            return {};
        }
        runtime_ = std::move(*runtime);
        ignored_ = runtime_->system().overridesIgnored;
        return {};
    }

    result::Status start(composition::ParticipantContext& context) noexcept override {
        emitter_ = context.emitter();
        // A headset's frame is waited for, begun and ended in an order of its
        // own, by phases on both sides of `present`.
        context.keepInRow(runtime_ != nullptr);
        if (!ignored_.empty()) {
            emitter_.log(diagnostics::Severity::Warning,
                         kIgnored,
                         "the OpenXR loader's environment overrides were ignored: the runtime is the system's or "
                         "xr.runtime's",
                         {diagnostics::field("variables", ignored_)});
        }
        if (runtime_ != nullptr) {
            const SystemDescription& kSystem = runtime_->system();
            emitter_.log(diagnostics::Severity::Info,
                         kReady,
                         "a runtime's headset answered: the game is shown on it",
                         {diagnostics::field("system", kSystem.name),
                          diagnostics::field("runtime", kSystem.runtime),
                          diagnostics::field("views", kSystem.views.size()),
                          diagnostics::field("width", kSystem.views.empty() ? 0U : kSystem.views[0].width),
                          diagnostics::field("height", kSystem.views.empty() ? 0U : kSystem.views[0].height),
                          diagnostics::field("handTracking", kSystem.handTracking)});
        } else if (asked_) {
            emitter_.log(diagnostics::Severity::Warning,
                         kUnavailable,
                         "no runtime's headset answered: the game is played flat",
                         {diagnostics::field("reason", unavailable_)});
        }
        return {};
    }

    void stop() noexcept override {
        close();
        if (runtime_ == nullptr) {
            return;
        }
        emitter_.log(diagnostics::Severity::Info,
                     kSummary,
                     "what the headset showed",
                     {diagnostics::field("sessions", sessions_),
                      diagnostics::field("framesEnded", totals_.framesEnded),
                      diagnostics::field("framesShown", totals_.framesShown),
                      diagnostics::field("framesLocated", totals_.framesLocated),
                      diagnostics::field("framesTracked", totals_.framesTracked),
                      diagnostics::field("framesSubmitted", totals_.framesSubmitted),
                      diagnostics::field("framesPanelSubmitted", totals_.framesPanelSubmitted),
                      diagnostics::field("framesHandTracked", totals_.framesHandTracked),
                      diagnostics::field("framesHandsRead", totals_.framesHandsRead),
                      diagnostics::field("framesHandLocated", totals_.framesHandLocated),
                      diagnostics::field("controllerEvents", controllerEvents_),
                      diagnostics::field("handsPointing", handsPointing_),
                      diagnostics::field("hapticsFelt", hapticsFelt_),
                      diagnostics::field("hapticsUnfelt", hapticsUnfelt_),
                      diagnostics::field("away", timesAway_),
                      diagnostics::field("failed", failed_)});
    }

    composition::CapabilityObject provide(std::string_view capability) noexcept override {
        if (capability == render::kHeadset.name) {
            return composition::provideAs<render::Headset>(*this);
        }
        if (capability == view::kHeadsetEyes.name) {
            return composition::provideAs(eyes_);
        }
        if (capability == view::kHeadsetHands.name) {
            return composition::provideAs(held_);
        }
        if (capability == input_kest::kTrackedHands.name) {
            return composition::provideAs(hands_);
        }
        return {};
    }

    void runHostPhase(composition::HostPhase phase, const composition::HostFrame& /*frame*/) noexcept override {
        if (phase == composition::HostPhase::FrameEnd) {
            end(false);
            return;
        }
        if (phase == composition::HostPhase::PresentationExtract) {
            begin();
        }
    }

    bool present() const noexcept override {
        return runtime_ != nullptr;
    }

    result::Result<void*> instance(const void* createInfo, void* getInstanceProcAddr) override {
        return runtime_->instance(createInfo, getInstanceProcAddr);
    }

    result::Result<void*> physicalDevice(void* instance) override {
        return runtime_->physicalDevice(instance);
    }

    result::Result<void*> device(void* physicalDevice, const void* createInfo, void* getInstanceProcAddr) override {
        return runtime_->device(physicalDevice, createInfo, getInstanceProcAddr);
    }

    std::optional<Views> views(render::Device& device) noexcept override {
        if (runtime_ == nullptr || failed_ || over_) {
            return std::nullopt;
        }
        if (session_ == nullptr) {
            auto made = Session::create(*runtime_, device, panel_);
            if (!made.has_value()) {
                fail(made.error());
                return std::nullopt;
            }
            session_ = std::move(*made);
            ++sessions_;
            return std::nullopt;
        }
        if (!open_ || session_->images().empty()) {
            return std::nullopt;
        }
        return Views{.images = images_,
                     .width = session_->images().front().width,
                     .height = session_->images().front().height,
                     .panel = session_->panel().has_value()};
    }

    void end(bool drawn) noexcept override {
        if (session_ == nullptr || !open_) {
            return;
        }
        open_ = false;
        images_.clear();
        if (const result::Status kEnded = session_->end(drawn); !kEnded.has_value()) {
            fail(kEnded.error());
        }
    }

    void close() noexcept override {
        eyes_.tell({});
        hands_.tell({});
        letGo();
        if (session_ == nullptr) {
            return;
        }
        end(false);
        const SessionStatistics& kSession = session_->statistics();
        totals_.framesEnded += kSession.framesEnded;
        totals_.framesShown += kSession.framesShown;
        totals_.framesLocated += kSession.framesLocated;
        totals_.framesTracked += kSession.framesTracked;
        totals_.framesSubmitted += kSession.framesSubmitted;
        totals_.framesPanelSubmitted += kSession.framesPanelSubmitted;
        totals_.framesHandsRead += kSession.framesHandsRead;
        totals_.framesHandLocated += kSession.framesHandLocated;
        totals_.framesHandTracked += kSession.framesHandTracked;
        session_.reset();
        told_ = SessionState::Unknown;
        profiles_ = {};
        tellAway(false);
    }

private:
    /// This iteration's frame begun, as the runtime paces it, its views'
    /// images acquired and its eyes told; or none, and no eyes.
    void begin() noexcept {
        eyes_.tell({});
        held_.tell({});
        hands_.tell({});
        if (session_ == nullptr || failed_ || over_ || open_) {
            return;
        }
        auto frame = session_->begin();
        told();
        profiled();
        if (!frame.has_value()) {
            fail(frame.error());
            return;
        }
        if (session_->over()) {
            // The runtime ended it: shown no more, the window plays on.
            close();
            over_ = true;
            return;
        }
        if (!frame->begun) {
            return;
        }
        feedHands(frame->hands);
        hands_.tell(frame->joints);
        feel();
        if (!frame->shown || frame->views.size() != session_->images().size()) {
            if (const result::Status kEnded = session_->end(false); !kEnded.has_value()) {
                fail(kEnded.error());
            }
            return;
        }
        open_ = true;
        images_ = std::move(frame->images);
        if (frame->panel.has_value()) {
            images_.push_back(*frame->panel);
        }
        std::vector<view::HeadsetEye> eyes;
        for (std::size_t at = 0; at < frame->views.size(); ++at) {
            const ViewPose& kPose = frame->views[at];
            eyes.push_back({.position = kPose.position,
                            .orientation = kPose.orientation,
                            .angleLeft = kPose.angleLeft,
                            .angleRight = kPose.angleRight,
                            .angleUp = kPose.angleUp,
                            .angleDown = kPose.angleDown,
                            .width = session_->images()[at].width,
                            .height = session_->images()[at].height});
        }
        eyes_.tell(eyes);
        // Where each hand is for the frame's display time: its
        // controller's grip, else its tracked palm.
        std::array<std::optional<view::HeadsetHand>, 2> held;
        for (std::size_t side = 0; side < held.size(); ++side) {
            const SpacePose& kGrip = frame->hands[side].grip;
            const input::HandJoint& kPalm = frame->joints[side].joints[0];
            if (frame->hands[side].active && kGrip.located) {
                held[side] = view::HeadsetHand{.position = kGrip.position, .orientation = kGrip.orientation};
            } else if (frame->joints[side].tracked && kPalm.located) {
                held[side] = view::HeadsetHand{.position = kPalm.position, .orientation = kPalm.orientation};
            }
        }
        held_.tell(held);
    }

    /// The hands, as the client's controller device: connected to
    /// the feed with the first frame, its buttons told as they change, its
    /// poses each frame they are located and once as they are lost. Hands
    /// the runtime does not bind, or a session without the input focus,
    /// hold nothing.
    void feedHands(const std::array<Hand, 2>& hands) noexcept {
        if (feed_ == nullptr) {
            return;
        }
        if (!connected_) {
            feed_->connect(kHands, input::DeviceClass::Controller);
            connected_ = true;
        }
        for (std::size_t at = 0; at < hands.size(); ++at) {
            Hand hand = hands[at];
            if (!hand.active) {
                hand = {};
            }
            Hand& fed = fed_[at];
            const HandControls& kControls = controls_[at];
            pose(kControls.grip, hand.grip, fed.grip);
            pose(kControls.aim, hand.aim, fed.aim);
            // Where it points on the panel, told before its select, so a
            // press there is the UI's.
            if (session_ != nullptr && session_->panel().has_value()) {
                const std::array<float, 2> kPointed = pointOnPanel(hand.aim, panel_).value_or(kAway);
                pointed(kControls.pointer, kPointed, pointed_[at]);
                handsPointing_ += kPointed != kAway ? 1U : 0U;
            }
            button(kControls.select, hand.select, fed.select);
            button(kControls.menu, hand.menu, fed.menu);
        }
        hover();
    }

    /// The UI's pointer, where a hand points on the panel: the right
    /// hand's, else the left's, and away once neither points at it. While a
    /// headset shows the panel, the hands point; a mouse moved over the
    /// window points too until a hand next moves.
    void hover() noexcept {
        if (pointing_ == nullptr) {
            return;
        }
        const std::array<float, 2>& kAt = pointed_[1] != kAway ? pointed_[1] : pointed_[0];
        if (kAt != kAway) {
            if (!hovering_ || kAt != hovered_) {
                pointing_->pointAt(kAt[0], kAt[1]);
                hovered_ = kAt;
                hovering_ = true;
            }
        } else if (hovering_) {
            pointing_->left();
            hovering_ = false;
        }
    }

    /// What the game has the controllers feel, taken from the feed
    /// each frame: felt in both hands, the one device being both.
    void feel() noexcept {
        if (feed_ == nullptr || !connected_) {
            return;
        }
        constexpr std::array kMine{kHands};
        feed_->takeFelt(felt_, kMine);
        for (const input::HapticCommand& kCommand : felt_) {
            for (std::size_t hand = 0; hand < 2; ++hand) {
                const result::Status kFelt = session_->vibrate(
                    hand, kCommand.haptic.amplitude, kCommand.haptic.frequency, kCommand.haptic.milliseconds);
                ++(kFelt.has_value() ? hapticsFelt_ : hapticsUnfelt_);
            }
        }
    }

    void pointed(input::Control control, std::array<float, 2> at, std::array<float, 2>& fed) noexcept {
        if (at == fed) {
            return;
        }
        fed = at;
        feed_->submit({.device = kHands, .control = control, .x = at[0], .y = at[1]});
        ++controllerEvents_;
    }

    void button(input::Control control, bool held, bool& fed) noexcept {
        if (held == fed) {
            return;
        }
        fed = held;
        feed_->submit({.device = kHands, .control = control, .x = held ? 1.0F : 0.0F});
        ++controllerEvents_;
    }

    void pose(input::Control control, const SpacePose& at, SpacePose& fed) noexcept {
        if (!at.located && !fed.located) {
            return;
        }
        fed = at;
        feed_->submit({.device = kHands,
                       .control = control,
                       .pose = {.position = at.position,
                                .orientation = at.orientation,
                                .located = at.located,
                                .tracked = at.tracked}});
        ++controllerEvents_;
    }

    /// The session's hands are gone: what they held is let go, and the
    /// device leaves the feed.
    void letGo() noexcept {
        if (!connected_) {
            return;
        }
        feedHands({});
        feed_->disconnect(kHands);
        connected_ = false;
        pointed_ = {kAway, kAway};
    }

    /// The session's state, said when it changed.
    void told() noexcept {
        if (session_ == nullptr || session_->state() == told_) {
            return;
        }
        told_ = session_->state();
        emitter_.log(diagnostics::Severity::Info,
                     kState,
                     "the headset's session changed state",
                     {diagnostics::field("state", std::string{kStateNames.at(static_cast<std::size_t>(told_))})});
        tellAway(told_ != SessionState::Visible && told_ != SessionState::Focused);
    }

    /// The profiles the runtime presents the hands' controllers as, said
    /// when they changed.
    void profiled() noexcept {
        if (session_ == nullptr || session_->profiles() == profiles_) {
            return;
        }
        profiles_ = session_->profiles();
        emitter_.log(diagnostics::Severity::Info,
                     kProfiles,
                     "the runtime presents the hands' controllers as these",
                     {diagnostics::field("left", profiles_[0]), diagnostics::field("right", profiles_[1])});
    }

    /// Whether the headset shows the person nothing, told the
    /// program where it lends a place for it.
    void tellAway(bool away) noexcept {
        if (away && !awayTold_) {
            ++timesAway_;
        }
        awayTold_ = away;
        if (away_ != nullptr) {
            away_->tell(away, told_ == SessionState::Visible || told_ == SessionState::Focused);
        }
    }

    /// The session failed: said once, and shown no more.
    void fail(const result::Error& error) noexcept {
        close();
        failed_ = true;
        emitter_.log(diagnostics::Severity::Error,
                     kFailed,
                     "the headset's session failed: it shows nothing more",
                     {diagnostics::field("reason", std::string{error.description()})});
    }

    view::HeadsetEyes eyes_;
    /// Where the hands are each frame shown.
    view::HeadsetHands held_;
    /// The hands the runtime tracks, told each frame.
    input::TrackedHands hands_;
    /// The client's devices, where its host lends them, and what the hands
    /// last told them.
    input::Feed* feed_ = nullptr;
    bool connected_ = false;
    std::array<Hand, 2> fed_{};
    std::array<std::array<float, 2>, 2> pointed_{kAway, kAway};
    /// The UI's pointer, where the host lends it, and where a hand last
    /// told it.
    view::UiPointing* pointing_ = nullptr;
    bool hovering_ = false;
    /// Where the host lends it, what tells the program the headset shows
    /// nothing; what it was last told, and how often it went away.
    view::HeadsetAway* away_ = nullptr;
    bool awayTold_ = false;
    std::uint64_t timesAway_ = 0;
    std::array<float, 2> hovered_{};
    /// Hands' frames pointing at the panel.
    std::uint64_t handsPointing_ = 0;
    std::vector<input::HapticCommand> felt_;
    /// Hands' vibrations the runtime took, and refused.
    std::uint64_t hapticsFelt_ = 0;
    std::uint64_t hapticsUnfelt_ = 0;
    std::array<HandControls, 2> controls_{handControls("left"), handControls("right")};
    std::uint64_t controllerEvents_ = 0;
    /// This iteration's frame begun and not yet ended, and its images.
    bool open_ = false;
    std::vector<std::uint64_t> images_;
    bool asked_ = false;
    PanelSettings panel_;
    std::string unavailable_;
    /// The loader's environment overrides ignored, if any.
    std::string ignored_;
    std::unique_ptr<Runtime> runtime_;
    std::unique_ptr<Session> session_;
    SessionState told_ = SessionState::Unknown;
    std::array<std::string, 2> profiles_;
    SessionStatistics totals_;
    std::uint64_t sessions_ = 0;
    bool failed_ = false;
    bool over_ = false;
    diagnostics::Emitter emitter_;
};

result::Result<composition::ParticipantOwner> make(composition::ParticipantContext& context) noexcept {
    auto participant = std::make_unique<HeadsetParticipant>();
    RAWFRAME_TRY(participant->load(context));
    return composition::ParticipantOwner{participant.release()};
}

} // namespace

void registerParticipants(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "rawframe.xr.headset",
        .factory = &make,
        .scope = composition::LifetimeScope::Runtime,
        .providedCapabilities = kProvided,
        .optionalCapabilities = kMayUse,
        .eligibility = {.roles = ~kServer},
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
        .observabilityIdentity = "xr.headset",
        .budgetOwner = "xr",
        .hostPhases =
            static_cast<std::uint16_t>(composition::hostPhaseBit(composition::HostPhase::PresentationExtract) |
                                       composition::hostPhaseBit(composition::HostPhase::FrameEnd)),
        // What draws ahead asks it for its device.
        .ahead = true,
    });
}

} // namespace rawframe::xr
