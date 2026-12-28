#include "rawframe/render/frame.h"

#include "rawframe/render/display.h"
#include "rawframe/render/errors.h"
#include "rawframe/render/timing.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <maul-rhi/device.h>
#include <maul-rhi/encoder.h>
#include <maul-rhi/frame.h>
#include <maul-rhi/resources.h>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::render {

namespace {

std::unexpected<result::Error> refuse(result::ErrorClass errorClass, RenderError error, std::string_view why) {
    return std::unexpected<result::Error>{result::fail(errorClass, kRenderDomain, code(error), why).error()};
}

std::unexpected<result::Error> failed(std::string_view why, mrhiResult outcome) {
    return std::unexpected<result::Error>{
        result::fail(result::ErrorClass::Unavailable, kRenderDomain, code(RenderError::Device), why)
            .error()
            .withContext("outcome", std::string{mrhiGetResultName(outcome)})};
}

/// A picture's sides at most.
constexpr std::uint32_t kMaximumSide = 8192;

/// The limit a refusal's diagnostic names: a frame limit after its
/// `mrhiDeviceBudgets` member, or the budget a driver ran out of. None for
/// any other check.
std::optional<std::string_view> limitOf(mrhiDiagnosticCode code) noexcept {
    switch (code) {
    case mrhi_diagnosticFrameResources:
        return "frameResources";
    case mrhi_diagnosticFramePasses:
        return "framePasses";
    case mrhi_diagnosticFrameAccesses:
        return "frameAccesses";
    case mrhi_diagnosticFrameBarriers:
        return "frameBarriers";
    case mrhi_diagnosticFrameCommandBytes:
        return "frameCommandBytes";
    case mrhi_diagnosticFrameUploadBytes:
        return "frameUploadBytes";
    case mrhi_diagnosticFrameIndirectDraws:
        return "frameIndirectDraws";
    case mrhi_diagnosticReadbacks:
        return "readbacks";
    case mrhi_diagnosticReadbackBytes:
        return "readbackBytes";
    case mrhi_diagnosticFramesInFlight:
        return "framesInFlight";
    case mrhi_diagnosticNotifications:
        return "notifications";
    case mrhi_diagnosticNativePasses:
        return "nativePasses";
    case mrhi_diagnosticSubmitMemory:
        return "submitMemory";
    case mrhi_diagnosticSubmitDescriptors:
        return "submitDescriptors";
    case mrhi_diagnosticSubmitScratch:
        return "submitScratch";
    case mrhi_diagnosticSubmitCommandLists:
        return "submitCommandLists";
    case mrhi_diagnosticDriverSubmitBudget:
        return "driverSubmitBudget";
    default:
        return std::nullopt;
    }
}

} // namespace

struct Framer::State {
    State() = default;
    State(const State&) = delete;
    State& operator=(const State&) = delete;
    ~State() {
        device->settle();
        if (timestamps.has_value()) {
            static_cast<void>(mrhiDestroyQuerySet(native, *timestamps));
        }
    }

    Device* device = nullptr;
    mrhiDevice* native = nullptr;
    FramerStatistics statistics;
    /// What the open frame may upload.
    UploadBudget uploads;
    /// Made the first time a picture is shown.
    std::unique_ptr<Display> display;
    /// A frame submitted and not seen done: its token, the readbacks of its
    /// picture and its passes' times, if it made them, the picture's size, and
    /// the passes timed.
    struct Running {
        std::uint64_t token = 0;
        std::optional<mrhiRequestId> readback;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        std::optional<mrhiRequestId> timesRead;
        std::vector<std::string> timesNamed;
        /// The words its recorders asked for, each with its readback.
        std::vector<std::pair<mrhiRequestId, std::shared_ptr<std::optional<std::uint32_t>>>> told;
    };
    /// The oldest first, `mostRunning` at a time.
    std::deque<Running> running;
    /// A frame given to the device, until it is known whether it took it: its
    /// recorders, what it is once it runs, and what it counts for.
    struct Handed {
        std::vector<FrameRecorder*> recorders;
        Running frame;
        std::size_t handingOver = 0;
        std::optional<bool> shown;
        std::size_t placed = 0;
        std::size_t notPlaced = 0;
        /// Nothing was drawn in it.
        bool empty = false;
        mrhiRequestId token{};
        mrhiResult outcome = mrhi_success;
    };
    /// The one submitted beside what follows it (`Framer::settle`).
    std::optional<Handed> handed;
    std::size_t mostRunning = 1;
    /// The pictures read back and not taken, the oldest first.
    std::deque<FramePicture> pictures;
    /// The passes' timestamps, made the first time a frame is timed, the
    /// nanoseconds a tick of them takes, and the last times read. The device
    /// draws the frames in turn, each copying its times out as it ends, so
    /// they share the one set.
    std::optional<mrhiQuerySetId> timestamps;
    double period = 1;
    std::vector<PassTime> passTimes;

    /// What a readback asked by `frame` holds, `bytes` of it, if it came.
    [[nodiscard]] bool take(const mrhiRequestId& request, void* into, std::size_t bytes) {
        const auto kAnswer = device->answer(requestKey(request.index1, request.generation));
        std::size_t taken = 0;
        return kAnswer.has_value() && kAnswer->has_value() &&
               mrhiRequest_TakeReadback(native, request, into, bytes, &taken) == mrhi_success && taken == bytes;
    }

    /// Takes the answers of the frames done, with what each read back.
    void takeDone() {
        if (running.empty()) {
            return;
        }
        device->pump();
        while (!running.empty() && device->answer(running.front().token).has_value()) {
            const Running kDone = std::move(running.front());
            running.pop_front();
            ++statistics.framesDone;
            if (kDone.readback.has_value()) {
                FramePicture picture{.width = kDone.width, .height = kDone.height};
                picture.pixels.resize(std::size_t{kDone.width} * kDone.height * 4);
                if (take(*kDone.readback, picture.pixels.data(), picture.pixels.size())) {
                    pictures.push_back(std::move(picture));
                }
                // One nobody took makes room for the newest.
                if (pictures.size() > mostRunning) {
                    pictures.pop_front();
                }
            }
            for (const auto& [kRequest, kInto] : kDone.told) {
                if (std::uint32_t word = 0; take(kRequest, &word, sizeof(word)) && !kInto->has_value()) {
                    *kInto = word;
                }
            }
            if (kDone.timesRead.has_value()) {
                std::vector<std::uint64_t> ticks(2 * kDone.timesNamed.size());
                if (take(*kDone.timesRead, ticks.data(), ticks.size() * 8)) {
                    passTimes.clear();
                    for (std::size_t at = 0; at < kDone.timesNamed.size(); ++at) {
                        const std::uint64_t kTicks =
                            ticks[2 * at + 1] >= ticks[2 * at] ? ticks[2 * at + 1] - ticks[2 * at] : 0;
                        passTimes.push_back(
                            PassTime{.pass = kDone.timesNamed[at],
                                     .nanoseconds = static_cast<std::uint64_t>(static_cast<double>(kTicks) * period)});
                    }
                    // MEASURING, never committed: from the first pass's begin to the last one's end.
                    std::uint64_t from = ~std::uint64_t{0};
                    std::uint64_t to = 0;
                    for (std::size_t at = 0; at < ticks.size(); at += 2) {
                        if (ticks[at] != 0 && ticks[at + 1] >= ticks[at]) {
                            from = std::min(from, ticks[at]);
                            to = std::max(to, ticks[at + 1]);
                        }
                    }
                    if (to > from) {
                        passTimes.push_back(PassTime{
                            .pass = "WHOLE",
                            .nanoseconds = static_cast<std::uint64_t>(static_cast<double>(to - from) * period)});
                    }
                }
            }
        }
    }

    /// What the records of the device's diagnostic queue say of a refusal.
    struct Refusal {
        /// The limit the last of them names, if one does.
        std::optional<std::string_view> limit;
        /// The driver does not make a small program of the device layer's that
        /// the frame needs. It is asked once in the device's life, so no later
        /// frame fares better.
        bool program = false;
    };

    /// Takes every record the queue holds.
    Refusal takeRefusal() noexcept {
        Refusal refusal;
        mrhiDiagnostic diagnostic{};
        while (mrhiDevice_TakeDiagnostic(native, &diagnostic) == mrhi_success) {
            if (const std::optional<std::string_view> kLimit = limitOf(diagnostic.code); kLimit.has_value()) {
                refusal.limit = kLimit;
            }
            refusal.program = refusal.program || diagnostic.code == mrhi_diagnosticSubmitKernel;
        }
        return refusal;
    }

    /// What the frame begun last took of each limit, kept where it is the
    /// most yet; the bytes it uploaded.
    std::uint64_t measure() noexcept {
        mrhiFrameUsage usage{};
        if (mrhiDevice_GetFrameUsage(native, &usage) != mrhi_success) {
            return 0;
        }
        FrameUsage& most = statistics.mostUsed;
        most.resources = std::max(most.resources, usage.frameResourceCount);
        most.passes = std::max(most.passes, usage.framePassCount);
        most.accesses = std::max(most.accesses, usage.frameAccessCount);
        most.barriers = std::max(most.barriers, usage.frameBarrierCount);
        most.commandBytes = std::max(most.commandBytes, usage.frameCommandBytes);
        most.uploadBytes = std::max(most.uploadBytes, usage.frameUploadBytes);
        most.indirectDraws = std::max(most.indirectDraws, usage.frameIndirectDrawCount);
        return usage.frameUploadBytes;
    }

    /// `error`, which a frame call's refusal led to, with the limit the
    /// device named for it, whoever made the call. A program the driver does
    /// not make is no limit: a frame without room is left out, and the next
    /// may have it.
    result::Error named(result::Error error) noexcept {
        static_cast<void>(measure());
        const Refusal kRefusal = takeRefusal();
        // A lost device makes no program either, and that is not its driver's age.
        if (kRefusal.program && mrhiDevice_PrepareIndirect(native, false, true) == mrhi_errorUnsupported) {
            return std::move(error).withContext("driver", "refuses a small program that drawing needs");
        }
        if (kRefusal.limit.has_value()) {
            return std::move(error).withContext("limit", std::string{*kRefusal.limit});
        }
        return error;
    }

    /// Drops the open frame: every recorder that declared learns it.
    std::unexpected<result::Error> drop(std::span<FrameRecorder* const> recorders, result::Error error) {
        error = named(std::move(error));
        static_cast<void>(mrhiDevice_DropFrame(native));
        for (FrameRecorder* recorder : recorders) {
            recorder->ended(false);
        }
        return std::unexpected<result::Error>{std::move(error)};
    }

    result::Result<bool> make(std::span<FrameRecorder* const> recorders,
                              const FrameTarget& target,
                              const std::function<void()>& handing,
                              std::function<void()> taken) {
        RAWFRAME_TRY(settle());
        if (target.width == 0 || target.height == 0 || target.width > kMaximumSide || target.height > kMaximumSide) {
            return refuse(
                result::ErrorClass::OutOfRange, RenderError::OverLimit, "a picture's sides are from 1 to 8192");
        }
        device->pump();
        if (device->lost()) {
            return refuse(result::ErrorClass::Unavailable, RenderError::State, "the device was lost");
        }
        takeDone();
        // A readback lies in one piece, before or behind those not taken yet. A
        // picture of more than half the room finds one for certain only where
        // nothing else is: it waits for the words of the frames before, and its
        // own frame tells none.
        const bool kAlone =
            target.readBack &&
            (2 * pictureReadbackBytes(target.width, target.height)) + kWordReadbackBytes > device->readbackBytes();
        if (running.size() >= mostRunning || (kAlone && std::ranges::any_of(running, [](const Running& frame) {
                                                  return !frame.told.empty();
                                              }))) {
            ++statistics.framesBusy;
            return false;
        }
        if ((target.surface.has_value() || !target.images.empty() || !target.asides.empty()) && display == nullptr) {
            RAWFRAME_TRY_ASSIGN(display, Display::create(*device));
        }
        // What earlier refusals left, the pipelines' among them, is taken,
        // so the queue has room for this frame's and names nothing older.
        static_cast<void>(takeRefusal());
        const mrhiFrameDef kFrameDef = mrhiDefaultFrameDef();
        if (const mrhiResult kBegun = mrhiDevice_BeginFrame(native, &kFrameDef); kBegun != mrhi_success) {
            return std::unexpected<result::Error>{named(failed("a frame could not begin", kBegun).error())};
        }
        mrhiTextureDef pictureDef = mrhiDefaultTextureDef();
        pictureDef.format = mrhi_formatRgba8UnormSrgb;
        // Shown, the picture's bytes are read through its linear twin.
        pictureDef.viewFormats[0] = target.surface.has_value() ? mrhi_formatRgba8Unorm : mrhi_formatNone;
        pictureDef.width = target.width;
        pictureDef.height = target.height;
        mrhiResourceId picture{};
        if (const mrhiResult kDeclared = mrhiDeclareTexture(native, &pictureDef, &picture); kDeclared != mrhi_success) {
            return drop({}, failed("the picture could not be declared", kDeclared).error());
        }
        // What every recorder writes is known before any takes a share.
        uploads.begin(device->frameTransferBytes());
        for (FrameRecorder* recorder : recorders) {
            recorder->plan(uploads, target.height);
        }
        Frame open{.device = device,
                   .uploads = &uploads,
                   .leftOut = target.leftOut,
                   .width = target.width,
                   .height = target.height,
                   .picture = requestKey(picture.index1, picture.generation)};
        open.covers.assign(target.images.size(), std::nullopt);
        // Timed where asked and the device writes timestamps.
        if (target.timed && device->adapter().has_value() && device->adapter()->timestamps) {
            if (!timestamps.has_value()) {
                mrhiQuerySetDef def = mrhiDefaultQuerySetDef();
                def.kind = mrhi_queryTimestamp;
                def.count = static_cast<std::uint32_t>(2 * kMostTimedPasses);
                mrhiQuerySetId made{};
                if (mrhiCreateQuerySet(native, &def, &made) == mrhi_success &&
                    mrhiDevice_GetTimestampPeriod(native, &period) == mrhi_success) {
                    timestamps = made;
                }
            }
            if (timestamps.has_value()) {
                open.timestamps = requestKey(timestamps->index1, timestamps->generation);
            }
        }
        // The panel: a texture of its image's size, covering it
        // whole.
        std::optional<mrhiResourceId> panel;
        if (target.panel.has_value()) {
            const std::optional<window::PixelSize> kSize =
                *target.panel < target.images.size() ? device->adoptedSize(target.images[*target.panel]) : std::nullopt;
            if (!kSize.has_value()) {
                return drop({},
                            refuse(result::ErrorClass::FailedPrecondition,
                                   RenderError::State,
                                   "the panel is not an adopted image of the target")
                                .error());
            }
            mrhiTextureDef panelDef = pictureDef;
            panelDef.viewFormats[0] = mrhi_formatNone;
            panelDef.width = kSize->width;
            panelDef.height = kSize->height;
            mrhiResourceId declared{};
            if (const mrhiResult kDeclared = mrhiDeclareTexture(native, &panelDef, &declared);
                kDeclared != mrhi_success) {
                return drop({}, failed("the panel could not be declared", kDeclared).error());
            }
            panel = declared;
            open.panel = requestKey(declared.index1, declared.generation);
            open.panelWidth = kSize->width;
            open.panelHeight = kSize->height;
            open.covers[*target.panel] =
                Frame::Cover{.picture = open.panel,
                             .viewport = {0, 0, static_cast<float>(kSize->width), static_cast<float>(kSize->height)}};
        }
        // Each aside: a texture of its size, shown on its surface.
        std::vector<mrhiResourceId> asides;
        for (const FrameTarget::Aside& kAside : target.asides) {
            if (kAside.width == 0 || kAside.height == 0 || kAside.width > kMaximumSide ||
                kAside.height > kMaximumSide) {
                return drop({},
                            refuse(result::ErrorClass::OutOfRange,
                                   RenderError::OverLimit,
                                   "an aside's sides are from 1 to 8192")
                                .error());
            }
            mrhiTextureDef asideDef = pictureDef;
            asideDef.viewFormats[0] = mrhi_formatRgba8Unorm;
            asideDef.width = kAside.width;
            asideDef.height = kAside.height;
            mrhiResourceId declared{};
            if (const mrhiResult kDeclared = mrhiDeclareTexture(native, &asideDef, &declared);
                kDeclared != mrhi_success) {
                return drop({}, failed("an aside could not be declared", kDeclared).error());
            }
            asides.push_back(declared);
            open.asides.push_back(Frame::Aside{.window = kAside.window,
                                               .picture = requestKey(declared.index1, declared.generation),
                                               .width = kAside.width,
                                               .height = kAside.height});
        }
        for (std::size_t at = 0; at < recorders.size(); ++at) {
            if (auto declared = recorders[at]->declare(open); !declared.has_value()) {
                return drop(recorders.first(at + 1), std::move(declared).error());
            }
        }
        // An aside nothing drew in is black, as the picture is.
        asidesClearing.clear();
        for (std::size_t at = 0; at < asides.size(); ++at) {
            if (open.asides[at].drawn) {
                continue;
            }
            mrhiPassDef def = mrhiDefaultPassDef();
            def.colorTargets[0].resource = asides[at];
            def.colorTargets[0].load = mrhi_loadClear;
            def.colorTargets[0].store = mrhi_storeKeep;
            def.colorTargets[0].clear = mrhiColor{.red = 0, .green = 0, .blue = 0, .alpha = 1};
            def.colorTargetCount = 1;
            def.neverCull = true;
            mrhiPassId cleared{};
            if (const mrhiResult kAdded = mrhiAddPass(native, &def, &cleared); kAdded != mrhi_success) {
                return drop(recorders, failed("an aside's clearing pass could not be added", kAdded).error());
            }
            asidesClearing.push_back(cleared);
        }
        if (!open.drawn) {
            mrhiPassDef def = mrhiDefaultPassDef();
            def.colorTargets[0].resource = picture;
            def.colorTargets[0].load = mrhi_loadClear;
            def.colorTargets[0].store = mrhi_storeKeep;
            def.colorTargets[0].clear =
                mrhiColor{.red = open.empty[0], .green = open.empty[1], .blue = open.empty[2], .alpha = 1};
            def.colorTargetCount = 1;
            def.neverCull = true;
            mrhiPassId cleared{};
            if (const mrhiResult kAdded = mrhiAddPass(native, &def, &cleared); kAdded != mrhi_success) {
                return drop(recorders, failed("the clearing pass could not be added", kAdded).error());
            }
            clearing = cleared;
        } else {
            clearing.reset();
        }
        // A panel nothing drew on is clear.
        panelClearing.reset();
        if (panel.has_value() && !open.panelDrawn) {
            mrhiPassDef def = mrhiDefaultPassDef();
            def.colorTargets[0].resource = *panel;
            def.colorTargets[0].load = mrhi_loadClear;
            def.colorTargets[0].store = mrhi_storeKeep;
            def.colorTargets[0].clear = mrhiColor{.red = 0, .green = 0, .blue = 0, .alpha = 0};
            def.colorTargetCount = 1;
            def.neverCull = true;
            mrhiPassId cleared{};
            if (const mrhiResult kAdded = mrhiAddPass(native, &def, &cleared); kAdded != mrhi_success) {
                return drop(recorders, failed("the panel's clearing pass could not be added", kAdded).error());
            }
            panelClearing = cleared;
        }
        std::optional<std::uint64_t> displaying;
        if (target.surface.has_value()) {
            auto added = display->add(*target.surface, open.picture);
            if (!added.has_value()) {
                return drop(recorders, std::move(added).error());
            }
            displaying = *added;
        }
        // Each aside shown on its window's surface.
        std::vector<std::uint64_t> showingAsides;
        for (std::size_t at = 0; at < target.asides.size(); ++at) {
            auto added = display->add(target.asides[at].surface, open.asides[at].picture);
            if (!added.has_value()) {
                return drop(recorders, std::move(added).error());
            }
            if (added->has_value()) {
                showingAsides.push_back(**added);
            }
        }
        std::vector<std::uint64_t> placing;
        for (std::size_t at = 0; at < target.images.size(); ++at) {
            const std::uint64_t kImage = target.images[at];
            const std::optional<window::PixelSize> kSize = device->adoptedSize(kImage);
            // A shared texture in the other side's turn is left this frame:
            // the frame never waits on another process.
            const bool kShared = device->shared(kImage);
            if (kShared && !device->sharedReady(kImage)) {
                continue;
            }
            mrhiResourceId into{};
            if (!kSize.has_value() ||
                mrhiImportTexture(native,
                                  mrhiTextureId{.index1 = static_cast<std::uint32_t>(kImage >> 32U),
                                                .generation = static_cast<std::uint32_t>(kImage)},
                                  &into) != mrhi_success) {
                return drop(recorders,
                            refuse(result::ErrorClass::FailedPrecondition,
                                   RenderError::State,
                                   "an image the picture is placed into is not adopted")
                                .error());
            }
            // Covered by what a recorder drew for it, else the picture
            // placed whole.
            const std::uint64_t kInto = requestKey(into.index1, into.generation);
            const std::optional<Frame::Cover>& kCover = open.covers[at];
            auto placed = kCover.has_value()
                              ? display->cover(kCover->picture, kInto, kCover->viewport, {kSize->width, kSize->height})
                              : display->place(open.picture, kInto, {0, 0, kSize->width, kSize->height});
            if (!placed.has_value()) {
                return drop(recorders, std::move(placed).error());
            }
            if (placed->has_value()) {
                placing.push_back(**placed);
            }
            // Placed, it goes to the other side as the frame ends; one not
            // placed (its pipeline being made) stays this side's.
            if (kShared && placed->has_value() && mrhiResource_HandOver(native, into) != mrhi_success) {
                return drop(recorders,
                            refuse(result::ErrorClass::FailedPrecondition,
                                   RenderError::State,
                                   "a shared texture could not be handed over")
                                .error());
            }
        }
        // Shared textures given back though the frame does not use them:
        // each imported and handed over, one no longer this side's let go.
        const std::size_t kHanding = device->handingOver().size();
        for (std::size_t at = 0; at < kHanding; ++at) {
            const std::uint64_t kTexture = device->handingOver()[at];
            mrhiResourceId given{};
            if (device->sharedReady(kTexture) &&
                (mrhiImportTexture(native,
                                   mrhiTextureId{.index1 = static_cast<std::uint32_t>(kTexture >> 32U),
                                                 .generation = static_cast<std::uint32_t>(kTexture)},
                                   &given) != mrhi_success ||
                 mrhiResource_HandOver(native, given) != mrhi_success)) {
                return drop(recorders,
                            refuse(result::ErrorClass::FailedPrecondition,
                                   RenderError::State,
                                   "a shared texture could not be given back")
                                .error());
            }
        }
        // The timed passes' times resolved into a buffer, then read back.
        std::optional<mrhiResourceId> times;
        std::optional<mrhiPassId> resolving;
        std::optional<mrhiPassId> timesReading;
        if (!open.timed.empty()) {
            mrhiBufferDef def = mrhiDefaultBufferDef();
            def.size = ((open.timed.size() * 16 + 255) / 256) * 256;
            mrhiResourceId declared{};
            if (const mrhiResult kDeclared = mrhiDeclareBuffer(native, &def, &declared); kDeclared != mrhi_success) {
                return drop(recorders, failed("the passes' times could not be declared", kDeclared).error());
            }
            times = declared;
            for (const auto& [kAccess, kInto] :
                 {std::pair{mrhi_accessQueryResolve, &resolving}, std::pair{mrhi_accessCopySource, &timesReading}}) {
                const mrhiAccess kUse{.resource = declared, .kind = static_cast<mrhiAccessKind>(kAccess), .range = {}};
                mrhiPassDef pass = mrhiDefaultPassDef();
                pass.accesses = &kUse;
                pass.accessCount = 1;
                pass.neverCull = true;
                mrhiPassId made{};
                if (const mrhiResult kAdded = mrhiAddPass(native, &pass, &made); kAdded != mrhi_success) {
                    return drop(recorders, failed("the passes' times could not be read", kAdded).error());
                }
                *kInto = made;
            }
        }
        // What its recorders want to know, read back.
        std::optional<mrhiPassId> telling;
        if (!open.told.empty()) {
            std::vector<mrhiAccess> uses;
            for (const Frame::Told& kTold : open.told) {
                uses.push_back({.resource = {.index1 = static_cast<std::uint32_t>(kTold.buffer >> 32U),
                                             .generation = static_cast<std::uint32_t>(kTold.buffer)},
                                .kind = mrhi_accessCopySource,
                                .range = {}});
            }
            mrhiPassDef def = mrhiDefaultPassDef();
            def.accesses = uses.data();
            def.accessCount = static_cast<std::uint32_t>(uses.size());
            def.neverCull = true;
            mrhiPassId made{};
            if (const mrhiResult kAdded = mrhiAddPass(native, &def, &made); kAdded != mrhi_success) {
                return drop(recorders, failed("what a frame tells could not be read", kAdded).error());
            }
            telling = made;
        }
        const mrhiAccess kRead{
            .resource = picture,
            .kind = mrhi_accessCopySource,
            .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = {}}};
        std::optional<mrhiPassId> reading;
        if (target.readBack) {
            mrhiPassDef def = mrhiDefaultPassDef();
            def.accesses = &kRead;
            def.accessCount = 1;
            def.neverCull = true;
            mrhiPassId made{};
            if (const mrhiResult kAdded = mrhiAddPass(native, &def, &made); kAdded != mrhi_success) {
                return drop(recorders, failed("the reading pass could not be added", kAdded).error());
            }
            reading = made;
        }
        if (const mrhiResult kCompiled = mrhiDevice_CompileFrame(native); kCompiled != mrhi_success) {
            return drop(recorders, failed("the frame could not be compiled", kCompiled).error());
        }
        if (mrhiResult outcome = mrhi_success;
            clearing.has_value() && ((outcome = mrhiPass_Begin(native, *clearing)) != mrhi_success ||
                                     (outcome = mrhiPass_End(native, *clearing)) != mrhi_success)) {
            return drop(recorders, failed("the picture could not be cleared", outcome).error());
        }
        if (mrhiResult outcome = mrhi_success;
            panelClearing.has_value() && ((outcome = mrhiPass_Begin(native, *panelClearing)) != mrhi_success ||
                                          (outcome = mrhiPass_End(native, *panelClearing)) != mrhi_success)) {
            return drop(recorders, failed("the panel could not be cleared", outcome).error());
        }
        for (const mrhiPassId kCleared : asidesClearing) {
            if (mrhiResult outcome = mrhi_success; (outcome = mrhiPass_Begin(native, kCleared)) != mrhi_success ||
                                                   (outcome = mrhiPass_End(native, kCleared)) != mrhi_success) {
                return drop(recorders, failed("an aside could not be cleared", outcome).error());
            }
        }
        for (FrameRecorder* recorder : recorders) {
            if (auto recorded = recorder->record(open); !recorded.has_value()) {
                return drop(recorders, std::move(recorded).error());
            }
        }
        if (displaying.has_value()) {
            if (auto recorded = display->record(*displaying); !recorded.has_value()) {
                return drop(recorders, std::move(recorded).error());
            }
        }
        for (const std::uint64_t kPass : placing) {
            if (auto recorded = display->record(kPass); !recorded.has_value()) {
                return drop(recorders, std::move(recorded).error());
            }
        }
        for (const std::uint64_t kPass : showingAsides) {
            if (auto recorded = display->record(kPass); !recorded.has_value()) {
                return drop(recorders, std::move(recorded).error());
            }
        }
        Running submitted{.width = target.width, .height = target.height};
        if (times.has_value()) {
            const auto kCount = static_cast<std::uint32_t>(2 * open.timed.size());
            mrhiRequestId request{};
            if (mrhiResult outcome = mrhi_success;
                (outcome = mrhiPass_Begin(native, *resolving)) != mrhi_success ||
                (outcome = mrhiPass_ResolveQueries(native, *resolving, *timestamps, 0, kCount, *times, 0)) !=
                    mrhi_success ||
                (outcome = mrhiPass_End(native, *resolving)) != mrhi_success ||
                (outcome = mrhiPass_Begin(native, *timesReading)) != mrhi_success ||
                (outcome = mrhiPass_ReadBuffer(
                     native, *timesReading, *times, 0, std::uint64_t{kCount} * 8, &request)) != mrhi_success ||
                (outcome = mrhiPass_End(native, *timesReading)) != mrhi_success) {
                return drop(recorders, failed("the passes' times could not be read back", outcome).error());
            }
            submitted.timesRead = request;
            submitted.timesNamed = open.timed;
        }
        if (telling.has_value()) {
            mrhiResult outcome = mrhiPass_Begin(native, *telling);
            // Beside a large picture the pass reads nothing, but keeps those that
            // wrote the words from being culled.
            for (std::size_t at = 0; outcome == mrhi_success && !kAlone && at < open.told.size(); ++at) {
                const std::uint64_t kBuffer = open.told[at].buffer;
                mrhiRequestId request{};
                outcome = mrhiPass_ReadBuffer(native,
                                              *telling,
                                              {.index1 = static_cast<std::uint32_t>(kBuffer >> 32U),
                                               .generation = static_cast<std::uint32_t>(kBuffer)},
                                              0,
                                              sizeof(std::uint32_t),
                                              &request);
                submitted.told.emplace_back(request, open.told[at].into);
            }
            if (outcome != mrhi_success || (outcome = mrhiPass_End(native, *telling)) != mrhi_success) {
                return drop(recorders, failed("what a frame tells could not be read back", outcome).error());
            }
        }
        if (reading.has_value()) {
            const mrhiTextureCopy kSource{.resource = picture};
            const mrhiExtent3d kExtent{.width = target.width, .height = target.height, .depthOrLayers = 1};
            mrhiRequestId request{};
            if (mrhiResult outcome = mrhi_success;
                (outcome = mrhiPass_Begin(native, *reading)) != mrhi_success ||
                (outcome = mrhiPass_ReadTexture(native, *reading, &kSource, &kExtent, &request)) != mrhi_success ||
                (outcome = mrhiPass_End(native, *reading)) != mrhi_success) {
                return drop(recorders, failed("the picture could not be read back", outcome).error());
            }
            submitted.readback = request;
        }
        if (handing) {
            handing();
        }
        handed = Handed{.recorders = {recorders.begin(), recorders.end()},
                        .frame = std::move(submitted),
                        .handingOver = kHanding,
                        .shown = target.surface.has_value() ? std::optional{displaying.has_value()} : std::nullopt,
                        .placed = placing.size(),
                        .notPlaced = target.images.size() - placing.size(),
                        .empty = !open.drawn};
        if (taken && target.images.empty()) {
            device->beside([this, told = std::move(taken)] {
                handed->outcome = mrhiDevice_SubmitFrame(native, &handed->token);
                told();
            });
            return true;
        }
        handed->outcome = mrhiDevice_SubmitFrame(native, &handed->token);
        RAWFRAME_TRY(settle());
        return true;
    }

    /// Ends the frame handed over, whether the device took it or not.
    result::Status settle() {
        device->settle();
        if (!handed.has_value()) {
            return {};
        }
        Handed ended = std::move(*handed);
        handed.reset();
        if (ended.outcome != mrhi_success) {
            // Some limits leave it open, and none could begin after it.
            return drop(ended.recorders, failed("the frame could not be submitted", ended.outcome).error());
        }
        statistics.mostUnnamedBytes = std::max(statistics.mostUnnamedBytes, uploads.unnamed(measure()));
        device->handedOver(ended.handingOver);
        for (FrameRecorder* recorder : ended.recorders) {
            recorder->ended(true);
        }
        ended.frame.token = requestKey(ended.token.index1, ended.token.generation);
        running.push_back(std::move(ended.frame));
        ++statistics.frames;
        if (ended.shown.has_value()) {
            ++(*ended.shown ? statistics.framesShown : statistics.framesNotShown);
        }
        if (!ended.empty) {
            statistics.framesEmpty += emptySince.value_or(0);
            emptySince = 0;
        } else if (emptySince.has_value()) {
            ++*emptySince;
        }
        statistics.imagesPlaced += ended.placed;
        statistics.imagesNotPlaced += ended.notPlaced;
        return {};
    }

    std::optional<mrhiPassId> clearing;
    std::optional<mrhiPassId> panelClearing;
    std::vector<mrhiPassId> asidesClearing;
    /// How many frames were empty since the last that had a picture, once one had.
    std::optional<std::uint64_t> emptySince;
};

Framer::Framer(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

Framer::~Framer() = default;

result::Result<std::unique_ptr<Framer>> Framer::create(Device& device, std::size_t most) {
    if (device.native() == nullptr) {
        return refuse(result::ErrorClass::FailedPrecondition, RenderError::State, "frames need a ready device");
    }
    auto state = std::make_unique<State>();
    state->device = &device;
    state->native = device.native();
    state->mostRunning = std::clamp<std::size_t>(most, 1, kMostFramesRunning);
    if (mrhiDeviceBudgets budgets{}; mrhiDevice_GetBudgets(state->native, &budgets) == mrhi_success) {
        state->statistics.limits = FrameUsage{.resources = budgets.frameResources,
                                              .passes = budgets.framePasses,
                                              .accesses = budgets.frameAccesses,
                                              .barriers = budgets.frameBarriers,
                                              .commandBytes = budgets.frameCommandBytes,
                                              .uploadBytes = budgets.frameUploadBytes,
                                              .indirectDraws = budgets.frameIndirectDraws};
    }
    return std::unique_ptr<Framer>{new Framer{std::move(state)}};
}

result::Result<bool> Framer::make(std::span<FrameRecorder* const> recorders,
                                  const FrameTarget& target,
                                  const std::function<void()>& handing,
                                  std::function<void()> taken) {
    return state_->make(recorders, target, handing, std::move(taken));
}

bool Framer::settling() const noexcept {
    return state_->handed.has_value();
}

result::Status Framer::settle() {
    return state_->settle();
}

std::optional<result::Status> Framer::settleSoon() {
    return state_->device->settleSoon() ? std::optional{state_->settle()} : std::nullopt;
}

bool Framer::hasRoom() const noexcept {
    return state_->running.size() + (state_->handed.has_value() ? 1 : 0) < state_->mostRunning;
}

result::Result<bool> Framer::done() {
    RAWFRAME_TRY(state_->settle());
    state_->takeDone();
    return state_->running.size() < state_->mostRunning;
}

result::Status Framer::finish(std::uint64_t nanoseconds) {
    RAWFRAME_TRY(state_->settle());
    if (state_->running.empty()) {
        return {};
    }
    // The last: the device draws them in turn.
    const std::uint64_t kLast = state_->running.back().token;
    const mrhiRequestId kToken{.index1 = static_cast<std::uint32_t>(kLast >> 32U),
                               .generation = static_cast<std::uint32_t>(kLast)};
    if (const mrhiResult kWaited = mrhiRequest_WaitFrame(state_->native, kToken, nanoseconds);
        kWaited != mrhi_success) {
        return failed("the frame did not finish", kWaited);
    }
    state_->takeDone();
    return {};
}

std::optional<std::vector<std::byte>> Framer::pixels() {
    std::optional<FramePicture> taken = picture();
    return taken.has_value() ? std::optional{std::move(taken->pixels)} : std::nullopt;
}

std::optional<FramePicture> Framer::picture() {
    state_->takeDone();
    if (state_->pictures.empty()) {
        return std::nullopt;
    }
    FramePicture oldest = std::move(state_->pictures.front());
    state_->pictures.pop_front();
    return oldest;
}

std::span<const PassTime> Framer::passTimes() const noexcept {
    return state_->passTimes;
}

std::optional<std::uint32_t> Frame::time(std::string_view pass) {
    if (timestamps == 0 || timed.size() >= kMostTimedPasses) {
        return std::nullopt;
    }
    timed.emplace_back(pass);
    return static_cast<std::uint32_t>(2 * (timed.size() - 1));
}

void timePass(Frame& frame, mrhiPassDef& def, std::string_view pass) {
    if (const std::optional<std::uint32_t> kAt = frame.time(pass); kAt.has_value()) {
        def.timestampQuerySet = mrhiQuerySetId{.index1 = static_cast<std::uint32_t>(frame.timestamps >> 32U),
                                               .generation = static_cast<std::uint32_t>(frame.timestamps)};
        def.timestampBegin = *kAt;
        def.timestampEnd = *kAt + 1;
    }
}

const FramerStatistics& Framer::statistics() const noexcept {
    return state_->statistics;
}

float linearOf(std::uint8_t encoded) noexcept {
    const float kValue = static_cast<float>(encoded) / 255.0F;
    return kValue <= 0.04045F ? kValue / 12.92F : std::pow((kValue + 0.055F) / 1.055F, 2.4F);
}

void RecorderOrder::join(FrameRecorder& recorder, std::uint32_t order) {
    leave(recorder);
    const auto kAt = std::ranges::upper_bound(orders_, order) - orders_.begin();
    orders_.insert(orders_.begin() + kAt, order);
    recorders_.insert(recorders_.begin() + kAt, &recorder);
}

void RecorderOrder::joinLast(FrameRecorder& recorder) {
    leave(recorder);
    recorders_.push_back(&recorder);
}

void RecorderOrder::leave(const FrameRecorder& recorder) noexcept {
    const auto kFound = std::ranges::find(recorders_, &recorder);
    if (kFound == recorders_.end()) {
        return;
    }
    const auto kAt = kFound - recorders_.begin();
    if (static_cast<std::size_t>(kAt) < orders_.size()) {
        orders_.erase(orders_.begin() + kAt);
    }
    recorders_.erase(kFound);
}

} // namespace rawframe::render
