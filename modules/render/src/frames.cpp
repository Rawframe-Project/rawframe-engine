#include "frames.h"

#include "film.h"
#include "rawframe/base/platform.h"
#include "rawframe/composition/composition.h"
#include "rawframe/composition/configuration.h"
#include "rawframe/execution/parallelism.h"
#include "rawframe/render/builds.h"
#include "rawframe/render/capture.h"
#include "rawframe/render/frame.h"
#include "rawframe/render/headset.h"
#include "rawframe/render/pace.h"
#include "rawframe/render/registrar.h"
#include "shared_ring.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#if RAWFRAME_FILE_SYSTEM
#include <filesystem>
#include <fstream>
#endif

namespace rawframe::render {

namespace {

constexpr diagnostics::EventIdentity kFrameSummary{"render", "frame_summary"};
constexpr diagnostics::EventIdentity kFramesMade{"render", "frames_made"};
constexpr diagnostics::EventIdentity kPipelineSlow{"render", "pipeline_slow"};
constexpr diagnostics::EventIdentity kFailed{"render", "frame_failed"};
constexpr diagnostics::EventIdentity kLeftOut{"render", "frame_left_out"};
constexpr diagnostics::EventIdentity kLeftOutSummary{"render", "frames_left_out"};
constexpr diagnostics::EventIdentity kEmpty{"render", "frame_empty"};
constexpr diagnostics::EventIdentity kEmptySummary{"render", "frames_empty"};
constexpr diagnostics::EventIdentity kPartLeftOut{"render", "part_left_out"};
constexpr diagnostics::EventIdentity kPartsLeftOut{"render", "parts_left_out"};
#if RAWFRAME_FILE_SYSTEM
constexpr diagnostics::EventIdentity kFrameShare{"render", "frame_share"};
constexpr diagnostics::EventIdentity kFilmSummary{"render", "film_summary"};
#endif
constexpr std::string_view kProvided[] = {kFrames.name};
/// The device's limit for what its readbacks hold, as a refused frame names it.
constexpr std::string_view kReadbackLimit = "readbackBytes";

/// Why a Host stops whose frames failed.
constexpr std::string_view kPresentationFailed = "presentation_failed";
/// Of the pictures read back only to be streamed, the one in this many
/// scanned for the records: the first, then one a second at 60.
constexpr std::uint64_t kScannedEvery = 60;

/// How long one pipeline may be compiled before it is told: far past what any
/// takes, so that a driver that never ends one is known from a server that does
/// not answer.
constexpr execution::MonotonicDuration kLongestForAPipeline = execution::MonotonicDuration::fromSeconds(60);

/// A frame's budget where `render.frame_rate` sets none.
constexpr execution::MonotonicDuration kSixtieth{1'000'000'000 / 60};
constexpr std::string_view kMaybe[] = {kDevice.name, window::kSurfaces.name, kHeadset.name};
constexpr std::uint32_t kServer = composition::only(composition::TargetRole::DedicatedServer);
/// How long stopping waits for the last frame: lavapipe draws a view in
/// milliseconds.
constexpr std::uint64_t kFinishNanoseconds = 100'000'000;
#if RAWFRAME_FILE_SYSTEM
/// How long a film waits for one picture, which a software device may take
/// seconds for.
constexpr std::uint64_t kLongestFilmed = 60'000'000'000;
#endif
/// Colors counted in a picture at most: a lit scene has many shades, an
/// empty picture one.
constexpr std::size_t kMostColors = 4096;

/// What a read-back picture holds: the pixels drawn over, those not the
/// black it was cleared to, and its colors, up to `kMostColors`.
struct PictureScan {
    std::uint64_t covered = 0;
    std::uint64_t colors = 0;
};

/// One pass over the picture, the set of colors asked only where a pixel
/// differs from the one before: a picture is mostly runs (sky, floor, the
/// cleared border), and asking the set of each of 3 million pixels took
/// 6 ms a frame at 2600x1180.
PictureScan scanOf(const std::vector<std::byte>& pixels) {
    PictureScan scan;
    std::unordered_set<std::uint32_t> colors;
    std::optional<std::uint32_t> last;
    for (std::size_t at = 0; at + 3 < pixels.size(); at += 4) {
        const std::uint32_t kColor = std::to_integer<std::uint32_t>(pixels[at]) |
                                     (std::to_integer<std::uint32_t>(pixels[at + 1]) << 8U) |
                                     (std::to_integer<std::uint32_t>(pixels[at + 2]) << 16U);
        scan.covered += kColor != 0 ? 1U : 0U;
        if (kColor != last && colors.size() < kMostColors) {
            colors.insert(kColor);
            last = kColor;
        }
    }
    scan.colors = colors.size();
    return scan;
}

/// The limit the frames came closest to, and the most they took of it in
/// whole percent, rounded up; none where no limit is known.
std::pair<std::string_view, std::uint64_t> fullestOf(const FrameUsage& most, const FrameUsage& limits) noexcept {
    const std::pair<std::string_view, std::pair<std::uint32_t, std::uint32_t>> kEach[] = {
        {"frameResources", {most.resources, limits.resources}},
        {"framePasses", {most.passes, limits.passes}},
        {"frameAccesses", {most.accesses, limits.accesses}},
        {"frameBarriers", {most.barriers, limits.barriers}},
        {"frameCommandBytes", {most.commandBytes, limits.commandBytes}},
        {"frameUploadBytes", {most.uploadBytes, limits.uploadBytes}},
        {"frameIndirectDraws", {most.indirectDraws, limits.indirectDraws}}};
    std::pair<std::string_view, std::uint64_t> fullest{"", 0};
    for (const auto& [kName, kTaken] : kEach) {
        if (kTaken.second == 0) {
            continue;
        }
        const std::uint64_t kShare = (std::uint64_t{kTaken.first} * 100 + kTaken.second - 1) / kTaken.second;
        if (fullest.first.empty() || kShare > fullest.second) {
            fullest = {kName, kShare};
        }
    }
    return fullest;
}

/// A phone takes a window's surface away in a call of its own, within which no
/// frame may be on its way to it still.
#if RAWFRAME_THREADS == 0 || defined(__ANDROID__) || (defined(__APPLE__) && TARGET_OS_IPHONE)
constexpr bool kMaySubmitBeside = false;
#else
constexpr bool kMaySubmitBeside = true;
#endif

/// Owns the frames: at the start of each `present` it plans the
/// Host iteration's frame, at the first window's size where the process
/// has windows, else offscreen when asked; the bridges that joined prepare
/// their parts and say they are ready, and the last makes the frame. Some
/// are read back.
class FrameParticipant final : public composition::Participant, public Frames {
public:
    result::Status load(composition::ParticipantContext& context) {
        timeline_ = context.timeline();
        const composition::Configuration& configuration = context.configuration();
        const std::optional<std::string_view> kOffscreen = configuration.text("render.offscreen");
        if (kOffscreen.has_value() && *kOffscreen != "true" && *kOffscreen != "false") {
            return badConfiguration("render.offscreen is true or false");
        }
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kWidth, configuration.unsignedInteger("render.width", 1280));
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kHeight, configuration.unsignedInteger("render.height", 720));
        if (kWidth == 0 || kHeight == 0 || kWidth > 8192 || kHeight > 8192) {
            return badConfiguration("render.width and render.height are 1 to 8192 pixels");
        }
        width_ = static_cast<std::uint32_t>(kWidth);
        height_ = static_cast<std::uint32_t>(kHeight);
        RAWFRAME_TRY_ASSIGN(readEvery_, configuration.unsignedInteger("render.read_every", 60));
        RAWFRAME_TRY_ASSIGN(submitsBeside_,
                            configuration.truth("render.submitting_beside", execution::effectiveParallelism() >= 3));
        submitsBeside_ = submitsBeside_ && kMaySubmitBeside;
        RAWFRAME_TRY_ASSIGN(leavesPartsOut_, configuration.truth("render.leave_out_parts", false));
        RAWFRAME_TRY_ASSIGN(refuseEvery_, configuration.unsignedInteger("render.refuse_every", 0));
        RAWFRAME_TRY_ASSIGN(tellFrames_, configuration.unsignedInteger("render.tell_frames", 0));
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kFrameRate, configuration.unsignedInteger("render.frame_rate", 0));
        if (kFrameRate > 1000) {
            return badConfiguration("render.frame_rate is 0 for no limit, or 1 to 1000 frames a second");
        }
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kRunning,
                            configuration.unsignedInteger("render.frames_in_flight", kMostFramesRunning));
        if (kRunning == 0 || kRunning > kMostFramesRunning) {
            return badConfiguration("render.frames_in_flight is 1 or 2");
        }
        framesRunning_ = static_cast<std::size_t>(kRunning);
        if (kFrameRate != 0) {
            framePeriod_ = execution::MonotonicDuration{static_cast<std::int64_t>(1'000'000'000 / kFrameRate)};
        }
        capture_ = configuration.path("render.capture");
        const std::optional<std::string> kFilm = configuration.path("render.film");
        if (kFilm.has_value()) {
            RAWFRAME_TRY_ASSIGN(const std::uint64_t kSteps, configuration.unsignedInteger("host.step_rate", 0));
            if (kSteps == 0) {
                return badConfiguration(
                    "render.film takes a picture each step of the Host's time: give host.step_rate");
            }
            if (configuration.path("render.stream").has_value()) {
                return badConfiguration("render.film and render.stream are one or the other");
            }
            // Every picture, one after the other, as fast as they come.
            readEvery_ = 1;
            submitsBeside_ = false;
            framePeriod_.reset();
        }
        stream_ = configuration.path("render.stream");
        // rawframe-bake reads none back but where it is told to, and an exported
        // game neither: the file would never come, without a word.
        if ((capture_.has_value() || stream_.has_value()) && readEvery_ == 0) {
            return badConfiguration("render.capture and render.stream write the pictures that are read back, and "
                                    "render.read_every is 0: give it, 1 for every picture");
        }
        const std::optional<std::string> kShare = configuration.path("render.share");
#if RAWFRAME_FILE_SYSTEM
        if (kFilm.has_value()) {
            RAWFRAME_TRY_ASSIGN(const std::uint64_t kSkipped, configuration.unsignedInteger("render.film_from", 0));
            RAWFRAME_TRY_ASSIGN(film_, Film::into(*kFilm, kSkipped));
        }
        // Shared only offscreen, as an editor shows the picture: a window
        // or a headset shows its own.
        if (kShare.has_value() && kOffscreen == "true") {
            ring_.emplace(*kShare);
        }
#else
        if (capture_.has_value() || stream_.has_value() || kShare.has_value() || kFilm.has_value()) {
            // A capture is a file, and there are none here.
            return std::unexpected<result::Error>{
                result::fail(result::ErrorClass::FailedPrecondition,
                             composition::kCompositionDomain,
                             code(composition::CompositionError::BadConfiguration),
                             "render.capture, render.film, render.stream and render.share name files, and there are "
                             "none here")
                    .error()};
        }
#endif
        if (!context.has(kDevice.name)) {
            return {};
        }
        // A headset that answered is drawn for, with or without a
        // window.
        if (context.has(kHeadset.name)) {
            RAWFRAME_TRY_ASSIGN(headset_, context.capability(kHeadset));
            if (!headset_->present()) {
                headset_ = nullptr;
            }
        }
        // Asked offscreen, it draws offscreen with a window too: a window
        // an editor keeps hidden while it shows the stream.
        if (context.has(window::kSurfaces.name) && kOffscreen != "true") {
            RAWFRAME_TRY_ASSIGN(windows_, context.capability(window::kSurfaces));
        } else if (kOffscreen != "true" && headset_ == nullptr) {
            return {};
        }
        // One at a time for a headset, whose runtime paces the frames; for a
        // picture an editor holds in turns; and where every frame is read
        // back, as the device keeps room for one picture.
        if (headset_ != nullptr || kShare.has_value() || stream_.has_value() || readEvery_ == 1) {
            framesRunning_ = 1;
        }
        RAWFRAME_TRY_ASSIGN(devices_, context.capability(kDevice));
        return {};
    }

    result::Status start(composition::ParticipantContext& context) noexcept override {
        emitter_ = context.emitter();
        context_ = &context;
        return {};
    }

    void runHostPhase(composition::HostPhase /*phase*/, const composition::HostFrame& frame) noexcept override {
        // The last iteration's plan, if a recorder never said it was ready,
        // and the headset's frame begun for it.
        if (planned_.has_value() && !made_) {
            ++framesIncomplete_;
        }
        endHeadset(false);
        planned_.reset();
        plannedPanel_.reset();
        made_ = false;
        ready_.clear();
        unchanged_.clear();
        // Of the iteration before: who draws says it after this, once it is there.
        if (judges_) {
            // A film's loading takes the machine's time.
            loading_.judge(films() ? clock_.now() : frame.now);
        }
        judges_ = !frame.loading;
        turnFilm();
        now_ = frame.now;
        unplanned_ = frame;
        // While the device is still given the last frame, what needs no plan,
        // the choosing of what the scene shows, need not wait for it.
        if (framer_ == nullptr || !framer_->settling()) {
            plan();
        }
    }

    /// Plans this iteration's frame, once.
    void plan() noexcept {
        if (!unplanned_.has_value()) {
            return;
        }
        const composition::HostFrame kFrame = *std::exchange(unplanned_, std::nullopt);
        if (devices_ == nullptr || failed_ || joined_.recorders().empty()) {
            return;
        }
        if (const Handed kHanded = settled(); kHanded != Handed::Taken) {
            framesBusy_ += kHanded == Handed::Underway ? 1 : 0;
            return;
        }
        // How the last frame keeps up with the device, seen in every
        // iteration, the frame limit's too.
        watchPace();
        const Rest kRest = restIn(kFrame);
        if (kRest == Rest::Limited) {
            ++framesLimited_;
            return;
        }
        if (kRest == Rest::Refused) {
            return;
        }
        Device* device = devices_->ready();
        if (device == nullptr) {
            ++framesWithoutDevice_;
            return;
        }
        // Nothing else wants the processor as much until a picture is whole.
        device->compileWide(!loading_.over());
        tellSlowPipelines(*device, kFrame.now);
        if (framer_ == nullptr) {
            auto made = Framer::create(*device, framesRunning_);
            if (!made.has_value()) {
                fail(made.error());
                return;
            }
            framer_ = std::move(*made);
        }
        const auto kDone = framer_->done();
        if (!kDone.has_value()) {
            fail(kDone.error());
            return;
        }
        // One done since it was said to run is taken in the next iteration.
        if (kRest == Rest::Busy || !*kDone) {
            ++framesBusy_;
            return;
        }
        takePixels();
        target_ = FrameTarget{.width = width_,
                              .height = height_,
                              .readBack = readEvery_ != 0 && (submitted_ + 1) % readEvery_ == 0,
                              .surface = std::nullopt,
                              .timed = timed_};
        if (windows_ != nullptr) {
            // Shown on the window, drawn at its size; a window that shows
            // nothing this frame is not drawn for, unless a headset is.
            const std::span<const window::SurfaceState> kWindows = devices_->windows();
            const auto kPrepared =
                kWindows.empty() || kRest == Rest::Hidden ? std::nullopt : devices_->prepare(kWindows[0].window);
            if (kPrepared.has_value() && kPrepared->second.drawable) {
                target_.width = kPrepared->second.size.width;
                target_.height = kPrepared->second.size.height;
                target_.surface = kPrepared->first;
            } else if (headset_ == nullptr) {
                ++framesHidden_;
                return;
            }
            // Each window beside it that shows something, where an editor
            // shows a panel apart: drawn with the picture.
            for (std::size_t at = 1; at < kWindows.size(); ++at) {
                const window::WindowId kWindow = kWindows[at].window;
                const auto kAside = devices_->prepare(kWindow);
                if (kAside.has_value() && kAside->second.drawable) {
                    target_.asides.push_back(
                        FrameTarget::Aside{.surface = kAside->first,
                                           .width = kAside->second.size.width,
                                           .height = kAside->second.size.height,
                                           .window = (std::uint64_t{kWindow.index} << 32U) | kWindow.generation});
                }
            }
        }
        // The headset's frame, waited for as its runtime paces it: the
        // picture is placed into its images, drawn at their size where no
        // window shows it.
        if (headset_ != nullptr) {
            if (std::optional<Headset::Views> views = headset_->views(*device); views.has_value()) {
                headsetOpen_ = true;
                target_.images = std::move(views->images);
                // Its panel, the last image, where it shows the UI apart.
                if (const std::optional<window::PixelSize> kPanel = views->panel && !target_.images.empty()
                                                                        ? device->adoptedSize(target_.images.back())
                                                                        : std::nullopt;
                    kPanel.has_value()) {
                    target_.panel = target_.images.size() - 1;
                    plannedPanel_ = std::pair{kPanel->width, kPanel->height};
                }
                if (!target_.surface.has_value()) {
                    target_.width = views->width;
                    target_.height = views->height;
                }
            } else if (!target_.surface.has_value() && windows_ != nullptr) {
                ++framesHidden_;
                return;
            }
        }
        // A picture past what the device keeps for readbacks is not read
        // back: asked anyway, it failed the frame, and no frame was made
        // again, so a window put on a 4K screen froze. Nor is one that found no
        // room there, until the next is due.
        if (target_.readBack &&
            (readBackRefused_ || pictureReadbackBytes(target_.width, target_.height) > device->readbackBytes())) {
            target_.readBack = false;
            ++readBacksTooLarge_;
            if (films()) {
                fail(result::fail(result::ErrorClass::ResourceExhausted,
                                  composition::kCompositionDomain,
                                  code(composition::CompositionError::BadConfiguration),
                                  "a picture of the film is larger than the device keeps room for")
                         .error());
                return;
            }
        }
        if (!shareFrame(*device)) {
            return;
        }
        parts_.tryAgain(now_);
        target_.leftOut = &parts_;
        planned_ = std::pair{target_.width, target_.height};
        // Until it is made, or found to be the picture that stands.
        lost_ = std::max(lost_, 1U);
    }

    void stop() noexcept override {
        if (devices_ == nullptr) {
            return;
        }
        unplanned_.reset();
        FramerStatistics statistics;
        if (framer_ != nullptr) {
            static_cast<void>(settled(true));
            if (framer_->finish(kFinishNanoseconds).has_value()) {
                takePixels();
            }
            turnFilm();
            statistics = framer_->statistics();
            // Before the device, which the Runtime holds past the World.
            framer_.reset();
        }
#if RAWFRAME_FILE_SYSTEM
        std::string shareRefused;
        std::uint64_t shareGenerations = 0;
        bool shareTaken = false;
        if (ring_.has_value()) {
            shareRefused = ring_->refused();
            shareGenerations = ring_->generation();
            shareTaken = ring_->wasTaken();
            if (Device* device = devices_->ready(); device != nullptr) {
                ring_->close(*device);
            }
        }
#endif
        endHeadset(false);
        if (headset_ != nullptr) {
            headset_->close();
        }
        bool captured = false;
        if (capture_.has_value() && last_.has_value()) {
#if RAWFRAME_FILE_SYSTEM
            const std::vector<std::byte> kImage = tgaOf(*last_, capturedWidth_, capturedHeight_);
            std::ofstream file{*capture_, std::ios::binary};
            file.write(reinterpret_cast<const char*>(kImage.data()), static_cast<std::streamsize>(kImage.size()));
            captured = static_cast<bool>(file);
#endif
        }
#if RAWFRAME_FILE_SYSTEM
        if (film_.has_value()) {
            emitter_.log(
                diagnostics::Severity::Info,
                kFilmSummary,
                "the pictures of the film, and those written though something never came",
                {diagnostics::field("pictures", film_->written()), diagnostics::field("lacking", film_->lacking())});
        }
#endif
        const auto [kFullest, kFullestShare] = fullestOf(statistics.mostUsed, statistics.limits);
        emitter_.log(diagnostics::Severity::Info,
                     kFrameSummary,
                     "the frames made on the device",
                     {diagnostics::field("window", windows_ != nullptr),
                      diagnostics::field("width", lastWidth_),
                      diagnostics::field("height", lastHeight_),
                      diagnostics::field("frames", statistics.frames),
                      diagnostics::field("framesShown", statistics.framesShown),
                      diagnostics::field("framesNotShown", statistics.framesNotShown),
                      diagnostics::field("framesHidden", framesHidden_),
                      diagnostics::field("framesBusy", framesBusy_ + statistics.framesBusy),
                      diagnostics::field("framesWithoutDevice", framesWithoutDevice_),
                      diagnostics::field("framesIncomplete", framesIncomplete_),
                      diagnostics::field("framesUnchanged", framesUnchanged_),
                      diagnostics::field("framesLimited", framesLimited_),
                      diagnostics::field("readBacks", readBacks_),
                      diagnostics::field("coveredPixels", lastCovered_),
                      diagnostics::field("mostCovered", mostCovered_),
                      diagnostics::field("mostColors", mostColors_),
                      diagnostics::field("colors", lastColors_),
                      diagnostics::field("captured", captured),
                      diagnostics::field("readBacksTooLarge", readBacksTooLarge_),
                      diagnostics::field("headsetFrames", headsetFrames_),
                      diagnostics::field("mostResources", statistics.mostUsed.resources),
                      diagnostics::field("mostPasses", statistics.mostUsed.passes),
                      diagnostics::field("mostAccesses", statistics.mostUsed.accesses),
                      diagnostics::field("mostBarriers", statistics.mostUsed.barriers),
                      diagnostics::field("mostCommandBytes", statistics.mostUsed.commandBytes),
                      diagnostics::field("mostUploadBytes", statistics.mostUsed.uploadBytes),
                      diagnostics::field("mostUnnamedBytes", statistics.mostUnnamedBytes),
                      diagnostics::field("mostIndirectDraws", statistics.mostUsed.indirectDraws),
                      diagnostics::field("fullestLimit", std::string{kFullest}),
                      diagnostics::field("fullestShare", kFullestShare),
                      diagnostics::field("streamed", streamed_),
                      diagnostics::field("streamFailures", streamFailures_)});
        // Apart from the summary, which holds as many fields as a record may.
        if (statistics.framesEmpty != 0) {
            emitter_.log(
                diagnostics::Severity::Warning,
                kEmptySummary,
                "nothing was drawn in some frames between others that had a picture",
                {diagnostics::field("empty", statistics.framesEmpty), diagnostics::field("made", statistics.frames)});
        }
        if (refused_ != 0) {
            std::string limits;
            for (const std::string& kLimit : refusedFor_) {
                limits += (limits.empty() ? "" : ", ") + kLimit;
            }
            emitter_.log(diagnostics::Severity::Warning,
                         kLeftOutSummary,
                         "the device had no room for some frames, which were never seen",
                         {diagnostics::field("refused", refused_),
                          diagnostics::field("made", statistics.frames),
                          diagnostics::field("limits", limits)});
        }
        if (!parts_.all().empty()) {
            std::string parts;
            for (const auto& [name, part] : parts_.all()) {
                parts += (parts.empty() ? "" : ", ") + name + " " + std::to_string(part.failures);
            }
            emitter_.log(diagnostics::Severity::Warning,
                         kPartsLeftOut,
                         "parts of the picture failed and were left out, each so many times",
                         {diagnostics::field("parts", parts)});
        }
#if RAWFRAME_FILE_SYSTEM
        if (ring_.has_value()) {
            emitter_.log(diagnostics::Severity::Info,
                         kFrameShare,
                         "the picture shared with an editor",
                         {diagnostics::field("shared", shared_),
                          diagnostics::field("waits", shareWaits_),
                          diagnostics::field("generations", shareGenerations),
                          diagnostics::field("taken", shareTaken),
                          diagnostics::field("refused", shareRefused)});
        }
#endif
    }

    composition::CapabilityObject provide(std::string_view capability) noexcept override {
        if (capability == kFrames.name) {
            return composition::provideAs<Frames>(*this);
        }
        return {};
    }

    Device* device() noexcept override {
        return devices_ != nullptr && !failed_ ? devices_->ready() : nullptr;
    }

    bool resting(const composition::HostFrame& frame) noexcept override {
        return devices_ != nullptr && !failed_ && !joined_.recorders().empty() && restIn(frame) != Rest::None;
    }

    std::optional<std::pair<std::uint32_t, std::uint32_t>> planned() noexcept override {
        plan();
        return made_ ? std::nullopt : planned_;
    }

    std::optional<std::pair<std::uint32_t, std::uint32_t>> plannedPanel() noexcept override {
        plan();
        return made_ || !planned_.has_value() ? std::nullopt : plannedPanel_;
    }

    std::span<const FrameTarget::Aside> plannedAsides() noexcept override {
        plan();
        return made_ || !planned_.has_value() ? std::span<const FrameTarget::Aside>{} : target_.asides;
    }

    void join(FrameRecorder& recorder, std::uint32_t order) override {
        leave(recorder);
        joined_.join(recorder, order);
    }

    void joinLast(FrameRecorder& recorder) override {
        leave(recorder);
        joined_.joinLast(recorder);
    }

    void leave(FrameRecorder& recorder) noexcept override {
        // The frame it was part of may still be on its way to the device.
        static_cast<void>(settled(true));
        joined_.leave(recorder);
        ready_.erase(&recorder);
        unchanged_.erase(&recorder);
        // What it drew is gone from the next frame.
        madeAt_.reset();
    }

    void unchanged(FrameRecorder& recorder) noexcept override {
        plan();
        if (!planned_.has_value() || made_ || failed_) {
            return;
        }
        unchanged_.insert(&recorder);
        ready(recorder);
    }

    void lacks(const Lacking& lacking) noexcept override {
        loading_.lacks(lacking);
#if RAWFRAME_FILE_SYSTEM
        if (film_.has_value()) {
            film_->lacks(lacking);
            tellTime();
        }
#endif
    }

    const Loading& loading() const noexcept override {
        return loading_;
    }

    void ready(FrameRecorder& recorder) noexcept override {
        plan();
        if (!planned_.has_value() || made_ || failed_) {
            return;
        }
        ready_.insert(&recorder);
        if (!std::ranges::all_of(joined_.recorders(), [&](FrameRecorder* joined) {
                return ready_.contains(joined);
            })) {
            return;
        }
        made_ = true;
        // What the last frame made shows still, and it is not old.
        // Never for a headset, whose images are others each frame, nor for
        // a picture read back to be kept or counted; one read back for the
        // stream alone has been streamed already, however old, as no window
        // of its own shows it to be drawn again: a device too slow
        // to draw four frames a second never skipped one.
        const bool kReadForStream = stream_.has_value() && !capture_.has_value();
        // Nor for a picture shared once the last frame made was placed into
        // the ring: the editor holds it, or has it on its way. One streamed
        // while the editor held both, or whose placing waited on its
        // pipeline, is drawn into the ring again.
        const bool kSharedLast = sharing_ && lastShared_;
        if (madeAt_.has_value() &&
            (now_ - *madeAt_ < kLongestUnchanged || kReadForStream || kSharedLast || kWindowsKeepTheirPictures) &&
            (!target_.readBack || kReadForStream) && (target_.images.empty() || kSharedLast) &&
            target_.width == lastWidth_ && target_.height == lastHeight_ && sameAsides() &&
            std::ranges::all_of(joined_.recorders(), [&](FrameRecorder* joined) {
                return unchanged_.contains(joined);
            })) {
            lost_ = 0;
            followed_.reset();
            ++framesUnchanged_;
            tellFrames();
            return;
        }
        const std::uint64_t kPlacedBefore = framer_->statistics().imagesPlaced;
        // A frame may go without what is drawn by a pipeline still compiled, be
        // it the whole UI or the window's own: it never stands for the next. One
        // that is answered while the frame is made may have come too late for
        // it, so what was owed before it counts.
        Device* const kDevice = devices_->ready();
        if (kDevice != nullptr) {
            kDevice->pump();
        }
        const bool kLacked = kDevice != nullptr && kDevice->compiling();
        // The first of them, which has the most to upload.
        target_.refused = refuseEvery_ != 0 && wanted_++ % refuseEvery_ == 0;
        // What the device idles while this one is made is not counted as the
        // frame's: whether the one before still runs is seen at the last.
        const auto kMade = framer_->make(
            joined_.recorders(),
            target_,
            [this] {
                watchPace();
            },
            submitsBeside_ && headset_ == nullptr ? std::function<void()>{[this] {
                takenAt_ = clock_.now();
            }}
                                                  : std::function<void()>{});
        endHeadset(kMade.has_value() && *kMade);
        if (!kMade.has_value()) {
            if (!leftOut(kMade.error()) && !partLeftOut(kMade.error())) {
                fail(kMade.error());
            }
            return;
        }
        tellEmpty();
        if (*kMade) {
            judgePace();
            lost_ = 0;
            ++submitted_;
            readBackRefused_ = false;
            lastShared_ = sharing_ && framer_->statistics().imagesPlaced > kPlacedBefore;
            shared_ += lastShared_ ? 1U : 0U;
            if (kLacked || (kDevice != nullptr && kDevice->compiling())) {
                madeAt_.reset();
            } else {
                madeAt_ = now_;
            }
            if (framePeriod_.has_value()) {
                dueAt_ = dueAt_.has_value() && now_ - *dueAt_ < *framePeriod_ ? *dueAt_ + *framePeriod_
                                                                              : now_ + *framePeriod_;
            }
            // One submitted beside is told once the device has it.
            if (!framer_->settling()) {
                refusedInRow_ = 0;
                if (!films()) {
                    pace_.submitted(clock_.now());
                }
                tellFrames();
            }
            lastWidth_ = target_.width;
            lastHeight_ = target_.height;
            lastAsides_.clear();
            for (const FrameTarget::Aside& kAside : target_.asides) {
                lastAsides_.push_back({kAside.window, kAside.width, kAside.height});
            }
            takeFilmed(kLacked || (kDevice != nullptr && kDevice->compiling()));
        }
    }

private:
    [[nodiscard]] bool films() const noexcept {
#if RAWFRAME_FILE_SYSTEM
        return film_.has_value();
#else
        return false;
#endif
    }

    /// Writes the film's picture of the iteration before, where it is one, and
    /// begins the next.
    void turnFilm() noexcept {
#if RAWFRAME_FILE_SYSTEM
        if (!film_.has_value() || failed_) {
            return;
        }
        if (const result::Status kWritten = film_->begin(clock_.now(), loading_.over()); !kWritten.has_value()) {
            fail(kWritten.error());
            // The last picture is written as the Host stops, past its last look
            // at the health.
            context_->reportUndone("film_not_written");
        }
        tellTime();
#endif
    }

    /// Waits for the picture just made, for the film; `lacked` where a pipeline
    /// was still compiled for it.
    void takeFilmed(bool lacked) noexcept {
#if RAWFRAME_FILE_SYSTEM
        if (!film_.has_value()) {
            return;
        }
        if (lacked) {
            film_->lacks({.things = 1, .making = true});
        }
        if (const result::Status kDone = framer_->finish(kLongestFilmed); !kDone.has_value()) {
            fail(kDone.error());
            return;
        }
        takePixels();
        tellTime();
#else
        static_cast<void>(lacked);
#endif
    }

#if RAWFRAME_FILE_SYSTEM
    /// Whether the game's time stands for the film's next picture.
    void tellTime() noexcept {
        context_->holdTime(!failed_ && film_->holds(clock_.now()));
    }
#endif

    enum class Handed : std::uint8_t {
        /// The device has it, or there was none.
        Taken,
        Refused,
        /// Longer than `kLongestHandingOver`.
        Underway
    };

    /// Ends the frame submitted beside what followed it, if there is one. One
    /// refused was taken for shown since, and the next one's scene may be chosen
    /// after it already, so that one is not made either. `whole` waits however
    /// long it takes.
    Handed settled(bool whole = false) noexcept {
        if (framer_ == nullptr || !framer_->settling()) {
            return Handed::Taken;
        }
        const std::optional<result::Status> kTaken = whole ? std::optional{framer_->settle()} : framer_->settleSoon();
        if (!kTaken.has_value()) {
            return Handed::Underway;
        }
        if (kTaken->has_value()) {
            refusedInRow_ = 0;
            pace_.submitted(takenAt_);
            tellFrames();
            return Handed::Taken;
        }
        --submitted_;
        lost_ = 2;
        if (!leftOut(kTaken->error())) {
            fail(kTaken->error());
        }
        return Handed::Refused;
    }

    static result::Status badConfiguration(std::string_view why) {
        return std::unexpected<result::Error>{result::fail(result::ErrorClass::InvalidArgument,
                                                           composition::kCompositionDomain,
                                                           code(composition::CompositionError::BadConfiguration),
                                                           why)
                                                  .error()};
    }

    FramePace pace() const noexcept override {
        return pace_.pace();
    }

    std::uint32_t lost() const noexcept override {
        return lost_;
    }

    void timePasses(bool timed) noexcept override {
        timed_ = timed;
    }

    std::span<const PassTime> passTimes() const noexcept override {
        return framer_ != nullptr ? framer_->passTimes() : std::span<const PassTime>{};
    }

    /// The headset's frame begun for this iteration's plan, ended: `drawn`
    /// when the picture was made into its images.
    void endHeadset(bool drawn) noexcept {
        if (!headsetOpen_) {
            return;
        }
        headsetOpen_ = false;
        headset_->end(drawn);
        headsetFrames_ += drawn ? 1U : 0U;
    }

    /// Counts a frame made with all it was to show, or left as the last one
    /// is, and says once that as many as asked for were.
    void tellFrames() noexcept {
        if (!loading_.over() || tellFrames_ == 0 || --tellFrames_ != 0) {
            return;
        }
        emitter_.log(diagnostics::Severity::Info,
                     kFramesMade,
                     "as many frames were shown as were asked for",
                     {diagnostics::field("frames", submitted_)});
    }

    /// Why an iteration makes no frame.
    enum class Rest : std::uint8_t {
        None,
        Limited,
        Busy,
        /// The last frame was, so all begin anew with the next.
        Refused,
        /// Nothing shows it: the window is covered or minimized.
        Hidden
    };

    /// Whether `frame`'s iteration makes none, judged once in it.
    Rest restIn(const composition::HostFrame& frame) noexcept {
        if (restJudged_ == frame.iteration) {
            return rest_;
        }
        restJudged_ = frame.iteration;
        rest_ = Rest::None;
        // Not sooner than the frame limit allows: frames are due a period
        // apart, and one is made within a quarter period of its time. A
        // limit measured from the last frame made skipped an iteration
        // whenever the host's came a little early: 60 frames a second at
        // 120 iterations made 35 to 48.
        if (framePeriod_.has_value() && dueAt_.has_value() &&
            frame.now + execution::MonotonicDuration{framePeriod_->nanoseconds / 4} < *dueAt_) {
            rest_ = Rest::Limited;
        } else if (framer_ != nullptr && !framer_->hasRoom()) {
            const Handed kHanded = settled();
            if (kHanded == Handed::Taken) {
                // A failure is told where the frame is planned.
                const auto kDone = framer_->done();
                rest_ = kDone.has_value() && !*kDone ? Rest::Busy : Rest::None;
            } else {
                rest_ = kHanded == Handed::Refused ? Rest::Refused : Rest::Busy;
            }
        }
        if (rest_ == Rest::None && hidden()) {
            rest_ = Rest::Hidden;
            followed_.reset();
        }
        return rest_;
    }

    /// Whether the window shows nothing, and no headset does. Not while the
    /// game loads: what a view lacks is found as it is chosen, so a game left
    /// to load behind another window is there once it is looked at.
    bool hidden() const noexcept {
        if (windows_ == nullptr || headset_ != nullptr || !loading_.over()) {
            return false;
        }
        const std::span<const window::SurfaceState> kWindows = devices_->windows();
        return kWindows.empty() || kWindows[0].generation == 0 || kWindows[0].occluded;
    }

    /// The frames submitted, found running or done: from their
    /// submission on the clock, not the iteration's start, so what the
    /// iteration did before it is not counted as the device's.
    void watchPace() noexcept {
        // A film's pictures are whole however slow the device is.
        if (framer_ == nullptr || films() || pace_.pace().done == submitted_) {
            return;
        }
        // A failure is told where the frame is planned.
        if (!framer_->done().has_value()) {
            return;
        }
        pace_.looked(clock_.now(), framer_->statistics().framesDone, framePeriod_.value_or(kSixtieth));
    }

    void takePixels() {
        while (std::optional<FramePicture> picture = framer_->picture()) {
            std::vector<std::byte>& pixels = picture->pixels;
            readWidth_ = picture->width;
            readHeight_ = picture->height;
            ++readBacks_;
            // What a picture covers and its colors, for a run's records and
            // the capture; a picture read back only to be streamed, each
            // frame, is not scanned twice more over: its 33 MB at 4K.
            if (!stream_.has_value() || capture_.has_value() || readBacks_ % kScannedEvery == 1) {
                const PictureScan kScan = scanOf(pixels);
                lastCovered_ = kScan.covered;
                mostCovered_ = std::max(mostCovered_, lastCovered_);
                lastColors_ = kScan.colors;
                mostColors_ = std::max(mostColors_, lastColors_);
            }
            // A frame of one color, the target as cleared (a stopping
            // host's last, once what drew in it has stopped), does not take
            // the capture's place.
            // Streamed whole to whoever shows it: written apart, then
            // put in the stream's place, so a reader never meets half of
            // one.
            if (stream_.has_value()) {
                stream(pixels);
            }
            const bool kKept = capture_.has_value() && lastColors_ > 1;
#if RAWFRAME_FILE_SYSTEM
            if (film_.has_value()) {
                film_->take(readWidth_, readHeight_, kKept ? std::vector(pixels) : std::move(pixels));
            }
#endif
            if (kKept) {
                last_ = std::move(pixels);
                capturedWidth_ = readWidth_;
                capturedHeight_ = readHeight_;
            }
        }
    }

    void stream(const std::vector<std::byte>& pixels) {
#if RAWFRAME_FILE_SYSTEM
        // Into the one file, written in place.
        if (!streamWriter_.has_value()) {
            streamWriter_.emplace(*stream_);
        }
        if (!streamWriter_->write(readWidth_, readHeight_, pixels)) {
            ++streamFailures_;
            return;
        }
        ++streamed_;
#else
        static_cast<void>(pixels);
#endif
    }

    /// The frame planned placed into a texture of the ring in this side's
    /// turn, where the picture is shared; whether a frame is to be made.
    /// Until the editor has taken the ring's handles the picture is still
    /// streamed, and placed only into a texture in this side's turn, so an
    /// editor that cannot open them is shown the stream; once it has, it is
    /// no longer read back, and no frame is made while the editor holds
    /// both: it gives one back as it shows a newer picture.
    bool shareFrame(Device& device) {
        sharing_ = false;
#if RAWFRAME_FILE_SYSTEM
        if (!ring_.has_value() || headset_ != nullptr || target_.surface.has_value() ||
            !ring_->ensure(device, target_.width, target_.height)) {
            return true;
        }
        const bool kTaken = ring_->taken();
        if (const std::optional<std::uint64_t> kNext = ring_->next(device); kNext.has_value()) {
            target_.images = {*kNext};
            sharing_ = true;
        } else if (kTaken) {
            ++shareWaits_;
            return false;
        }
        if (kTaken && !capture_.has_value()) {
            target_.readBack = false;
        }
#else
        static_cast<void>(device);
#endif
        return true;
    }

    /// Whether the frame `error` ended is only left out: one of the device's
    /// limits refused it, and not yet too many in a row. Said the first time
    /// for each limit, then each time there are twice as many, so that a game
    /// that is refused again and again does not hide it.
    bool leftOut(const result::Error& error) {
        const auto kLimit = std::ranges::find(error.context(), "limit", [](const auto& each) {
            return std::string_view{each.key};
        });
        if (kLimit == error.context().end() || ++refusedInRow_ > kMostRefusedFrames) {
            return false;
        }
        // Its recorders may take what they gave it for shown: the next is made
        // though nothing changes.
        madeAt_.reset();
        readBackRefused_ = readBackRefused_ || std::string_view{kLimit->value} == kReadbackLimit;
        ++refused_;
        if (refusedFor_.insert(std::string{kLimit->value}).second || std::has_single_bit(refused_)) {
            emitter_.log(diagnostics::Severity::Warning,
                         kLeftOut,
                         "the device had no room for a frame, which is left out",
                         {diagnostics::field("reason", std::string{error.description()}),
                          diagnostics::field("limit", std::string{kLimit->value}),
                          diagnostics::field("refused", refused_),
                          diagnostics::field("made", submitted_)});
        }
        return true;
    }

    /// Tells the timeline how long this picture let wait for itself, where
    /// pictures follow each other: none is late after a pause.
    void judgePace() noexcept {
        const execution::MonotonicInstant kNow = clock_.now();
        if (timeline_ != nullptr && !films() && followed_.has_value()) {
            timeline_->judge(kNow - *followed_);
        }
        followed_ = kNow;
    }

    /// Says the first time that the picture was gone for a frame and came back:
    /// how often, the end tells.
    void tellEmpty() {
        const std::uint64_t kEmptied = framer_->statistics().framesEmpty;
        if (kEmptied == 0 || std::exchange(emptyTold_, true)) {
            return;
        }
        emitter_.log(diagnostics::Severity::Warning,
                     kEmpty,
                     "nothing was drawn in a frame between two that had a picture, which flashes",
                     {diagnostics::field("empty", kEmptied), diagnostics::field("made", submitted_)});
    }

    /// Whether the frame `error` ended is left out and the next are made
    /// without the part that failed. Said once for each part: how often it
    /// failed, the end tells.
    bool partLeftOut(const result::Error& error) {
        if (!leavesPartsOut_ || devices_->ready() == nullptr) {
            return false;
        }
        const std::string_view kPart = parts_.failed(error, now_);
        if (kPart.empty()) {
            return false;
        }
        madeAt_.reset();
        if (parts_.all().find(kPart)->second.failures == 1) {
            std::string detail;
            for (const auto& each : error.context()) {
                detail += (detail.empty() ? "" : ", ") + std::string{each.key} + " " + std::string{each.value};
            }
            emitter_.log(diagnostics::Severity::Warning,
                         kPartLeftOut,
                         "a part of the picture failed: the game goes on without it",
                         {diagnostics::field("part", std::string{kPart}),
                          diagnostics::field("reason", std::string{error.description()}),
                          diagnostics::field("detail", detail)});
        }
        return true;
    }

    /// Names each pipeline that a compiler does not end, once.
    void tellSlowPipelines(const Device& device, execution::MonotonicInstant now) {
        if (device.builds() == nullptr || !device.compiling()) {
            return;
        }
        for (const std::string& kName : device.builds()->overdue(now, kLongestForAPipeline)) {
            emitter_.log(diagnostics::Severity::Warning,
                         kPipelineSlow,
                         "a pipeline has been compiled for a minute and is not done: what it draws is missing, and a "
                         "loading waits for it",
                         {diagnostics::field("pipeline", kName), diagnostics::field("open", device.pipelinesOpen())});
        }
    }

    /// Reported once; no more frames are made.
    void fail(const result::Error& error) noexcept {
        failed_ = true;
        // The reason, the limit the device named where one refused it, and
        // what else it names (a device's outcome, a pipeline).
        std::string limit;
        std::string detail;
        for (const auto& each : error.context()) {
            if (each.key == "limit") {
                limit = each.value;
                continue;
            }
            detail += (detail.empty() ? "" : ", ") + std::string{each.key} + " " + std::string{each.value};
        }
        emitter_.log(diagnostics::Severity::Error,
                     kFailed,
                     "a frame could not be made: no more are",
                     {diagnostics::field("reason", std::string{error.description()}),
                      diagnostics::field("limit", limit),
                      diagnostics::field("detail", detail)});
        // A window that no longer changes while its game goes on is a freeze
        // to its player: the Host stops instead, as a client with a lost
        // device does, and says why.
        if (context_ != nullptr) {
            context_->reportHealth(composition::Health::Unhealthy, kPresentationFailed);
        }
        // A program of the device layer's that the driver does not make (`Framer`).
        const bool kDriver = std::ranges::contains(error.context(), "driver", &result::ContextField::key);
        devices_->stopped(std::string{error.description()} + (detail.empty() ? "" : ": ") + detail,
                          kDriver ? Fault::Driver : Fault::Unknown);
    }

    DeviceHolder* devices_ = nullptr;
    window::Surfaces* windows_ = nullptr;
    /// The headset drawn for, where one answered, and whether its
    /// frame is begun for this iteration's plan.
    Headset* headset_ = nullptr;
    bool headsetOpen_ = false;
    std::uint64_t headsetFrames_ = 0;
    std::unique_ptr<Framer> framer_;
    RecorderOrder joined_;
    std::unordered_set<FrameRecorder*> ready_;
    /// Those of `ready_` that draw what they drew in the last frame made.
    std::unordered_set<FrameRecorder*> unchanged_;
    execution::MonotonicInstant now_;
    execution::Timeline* timeline_ = nullptr;
    /// When the last picture was made, where the next is to follow it.
    std::optional<execution::MonotonicInstant> followed_;
    /// When the last frame was submitted; none before one, or once a
    /// recorder left.
    std::optional<execution::MonotonicInstant> madeAt_;
    /// When the frame limit lets the next frame be made: a period after
    /// the last was due, or after now when the frames fell a period behind.
    std::optional<execution::MonotonicInstant> dueAt_;
    /// `render.frame_rate`'s period; none for no limit.
    std::optional<execution::MonotonicDuration> framePeriod_;
    /// The iteration last judged, and whether it makes no frame.
    std::optional<std::uint64_t> restJudged_;
    Rest rest_ = Rest::None;
    std::optional<std::pair<std::uint32_t, std::uint32_t>> planned_;
    std::optional<std::pair<std::uint32_t, std::uint32_t>> plannedPanel_;
    FrameTarget target_;
    /// Whether its frames' passes are timed.
    bool timed_ = false;
    bool made_ = false;
    bool failed_ = false;
    /// How many of the last frames came to nothing (`lost`).
    std::uint32_t lost_ = 0;
    /// The frames the device had no room for, those of them in a row now, and
    /// the limits said.
    std::uint64_t refused_ = 0;
    int refusedInRow_ = 0;
    /// Whether it was said that nothing was drawn in a frame.
    bool emptyTold_ = false;
    /// The last frame was refused for what it read back.
    bool readBackRefused_ = false;
    /// The parts that failed, and whether they may be left out at all: a test's
    /// or a tool's picture is whole or none.
    PartsLeftOut parts_;
    bool leavesPartsOut_ = false;
    std::set<std::string> refusedFor_;
    std::uint32_t width_ = 1280;
    std::uint32_t height_ = 720;
    std::uint64_t readEvery_ = 60;
    /// One of how many frames is refused, nought for none, and how many were made.
    std::uint64_t refuseEvery_ = 0;
    std::uint64_t wanted_ = 0;
    /// Of `render.tell_frames`, those still to be made; nought once said.
    std::uint64_t tellFrames_ = 0;
    /// Whether what the frames show is whole, judged from the second iteration
    /// that all take part in, as nobody has said anything before.
    Loading loading_;
    bool judges_ = false;
    std::optional<std::string> capture_;
#if RAWFRAME_FILE_SYSTEM
    std::optional<Film> film_;
#endif
    /// Where each picture read back is streamed, how many were, and how
    /// many could not be.
    std::optional<std::string> stream_;
#if RAWFRAME_FILE_SYSTEM
    std::optional<PictureStreamWriter> streamWriter_;
#endif
    std::uint64_t streamed_ = 0;
    std::uint64_t streamFailures_ = 0;
#if RAWFRAME_FILE_SYSTEM
    /// Where the picture is shared with an editor (`render.share`), and the
    /// plans left while the editor held both its textures.
    std::optional<SharedRing> ring_;
    std::uint64_t shareWaits_ = 0;
#endif
    /// Whether the frame planned places into a shared texture, and frames
    /// that did.
    bool sharing_ = false;
    /// Whether the last frame made was placed into the ring.
    bool lastShared_ = false;
    std::uint64_t shared_ = 0;
    /// The last frame read back, kept for the capture.
    std::optional<std::vector<std::byte>> last_;
    std::uint32_t lastWidth_ = 0;
    /// The last frame made's asides, each window and its size: one
    /// opened, closed, or resized since is drawn.
    std::vector<std::array<std::uint64_t, 3>> lastAsides_;
    [[nodiscard]] bool sameAsides() const {
        return std::ranges::equal(lastAsides_, target_.asides, [](const auto& last, const FrameTarget::Aside& now) {
            return last[0] == now.window && last[1] == now.width && last[2] == now.height;
        });
    }
    std::uint32_t lastHeight_ = 0;
    std::uint32_t readWidth_ = 0;
    std::uint32_t readHeight_ = 0;
    std::uint32_t capturedWidth_ = 0;
    std::uint32_t capturedHeight_ = 0;
    std::uint64_t submitted_ = 0;
    /// How the frames keep up, on the process's clock.
    execution::SteadyClock clock_;
    PaceWatch pace_;
    /// Whether frames are submitted beside what follows them, when the device
    /// had the last one of those, and the iteration that is not planned yet.
    bool submitsBeside_ = true;
    execution::MonotonicInstant takenAt_{};
    std::optional<composition::HostFrame> unplanned_;
    /// How many frames may be on the device at a time.
    std::size_t framesRunning_ = kMostFramesRunning;
    std::uint64_t framesHidden_ = 0;
    std::uint64_t framesBusy_ = 0;
    std::uint64_t framesWithoutDevice_ = 0;
    std::uint64_t framesIncomplete_ = 0;
    std::uint64_t framesUnchanged_ = 0;
    std::uint64_t framesLimited_ = 0;
    std::uint64_t readBacks_ = 0;
    std::uint64_t readBacksTooLarge_ = 0;
    std::uint64_t lastCovered_ = 0;
    std::uint64_t mostCovered_ = 0;
    std::uint64_t lastColors_ = 0;
    /// The most any read-back picture had, so a run whose last picture is
    /// a camera against a wall still says what it drew.
    std::uint64_t mostColors_ = 0;
    diagnostics::Emitter emitter_;
    composition::ParticipantContext* context_ = nullptr;
};

result::Result<composition::ParticipantOwner> make(composition::ParticipantContext& context) noexcept {
    auto participant = std::make_unique<FrameParticipant>();
    RAWFRAME_TRY(participant->load(context));
    return composition::ParticipantOwner{participant.release()};
}

} // namespace

void registerFrames(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "rawframe.render.frame",
        .factory = &make,
        .scope = composition::LifetimeScope::World,
        .providedCapabilities = kProvided,
        .optionalCapabilities = kMaybe,
        .eligibility = {.roles = ~kServer},
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(110)},
        .observabilityIdentity = "render.frame",
        .budgetOwner = "render",
        .hostPhases = composition::hostPhaseBit(composition::HostPhase::Present),
        .ahead = true,
        .usersLast = true,
    });
}

} // namespace rawframe::render
