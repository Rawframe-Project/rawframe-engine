#include "frames.h"
#include "rawframe/base/files.h"
#include "rawframe/base/platform.h"
#include "rawframe/composition/composition.h"
#include "rawframe/composition/configuration.h"
#include "rawframe/diagnostics/player_told.h"
#include "rawframe/execution/bounds.h"
#include "rawframe/render/device.h"
#include "rawframe/render/headset.h"
#include "rawframe/render/registrar.h"
#include "rawframe/window/windows.h"
#include "unavailable.h"

#include <algorithm>
#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#if RAWFRAME_FILE_SYSTEM
#include <filesystem>
#endif

namespace rawframe::render {

namespace {

constexpr diagnostics::EventIdentity kReady{"render", "device_ready"};
constexpr diagnostics::EventIdentity kAdapterNotFound{"render", "adapter_not_found"};
constexpr diagnostics::EventIdentity kAdapterRefused{"render", "adapter_refused"};
constexpr diagnostics::EventIdentity kAdapterLeftOut{"render", "adapter_left_out"};
constexpr diagnostics::EventIdentity kUnavailable{"render", "device_unavailable"};
constexpr diagnostics::EventIdentity kLost{"render", "device_lost"};
constexpr diagnostics::EventIdentity kPlayerTold{"render", diagnostics::kPlayerToldCode};
constexpr diagnostics::EventIdentity kPlayerNotTold{"render", "player_not_told"};
constexpr diagnostics::EventIdentity kSurfaceMade{"render", "surface_made"};
constexpr diagnostics::EventIdentity kSurfaceFailed{"render", "surface_failed"};
constexpr diagnostics::EventIdentity kSubstituted{"render", "present_policy_substituted"};
constexpr diagnostics::EventIdentity kSurfaceSummary{"render", "surface_summary"};
constexpr diagnostics::EventIdentity kUnasked{"render", "device_unasked"};
constexpr diagnostics::EventIdentity kOutputRecord{"render", "output_record"};
constexpr diagnostics::EventIdentity kOutputSubstituted{"render", "output_substituted"};
// Only where there are files to keep a pipeline cache in.
#if RAWFRAME_FILE_SYSTEM
constexpr diagnostics::EventIdentity kCacheKept{"render", "pipeline_cache_kept"};
constexpr diagnostics::EventIdentity kCacheNotKept{"render", "pipeline_cache_not_kept"};
#endif

/// The modes a record says its surface offers, apart by spaces.
std::string offeredText(const OutputRecord& record) {
    std::string text;
    for (std::size_t at = 0; at < kOutputModes; ++at) {
        if (record.offered.at(at)) {
            text += text.empty() ? "" : " ";
            text += nameOf(static_cast<OutputMode>(at));
        }
    }
    return text;
}
constexpr std::string_view kProvided[] = {kDevice.name};
constexpr std::string_view kMaybe[] = {window::kSurfaces.name, kHeadset.name};

constexpr std::string_view kPolicyNames[] = {"vsync", "adaptive_vsync", "low_latency_vsync", "immediate"};

std::string_view nameOf(PresentPolicy policy) noexcept {
    return kPolicyNames[static_cast<std::size_t>(policy)];
}
constexpr std::uint32_t kServer = composition::only(composition::TargetRole::DedicatedServer);

/// Holds the one device: asked for at start, opened as its answers come,
/// and lent while it is ready. A device that cannot be had is reported
/// once and the process draws nothing, as a client without a GPU would.
/// Where the process has windows (`rawframe.window.surfaces`), the device
/// is asked for once the first window has a surface, so the adapter chosen
/// presents to it, and each window's surface generation is made into a
/// surface of the device as its handles come.
class DeviceParticipant final : public composition::Participant, public DeviceHolder {
public:
    result::Status load(composition::ParticipantContext& context) {
        const std::optional<std::string_view> kWanted = context.configuration().text("render.device");
        if (!kWanted.has_value()) {
            return {};
        }
        if (*kWanted != "hardware" && *kWanted != "any" && *kWanted != "software") {
            return std::unexpected<result::Error>{result::fail(result::ErrorClass::InvalidArgument,
                                                               composition::kCompositionDomain,
                                                               code(composition::CompositionError::BadConfiguration),
                                                               "render.device is hardware, any or software")
                                                      .error()};
        }
        settings_ = DeviceSettings{.adapters = *kWanted == "hardware" ? Adapters::Hardware
                                               : *kWanted == "any"    ? Adapters::Any
                                                                      : Adapters::Software};
        settings_->adapter = context.configuration().text("render.adapter").value_or("");
        settings_->timeline = context.timeline();
        // An editor showing a large picture each frame asks for more.
        RAWFRAME_TRY_ASSIGN(
            const std::uint64_t kUploadMib,
            context.configuration().unsignedInteger("render.frame_transfer_mib", kFrameUploadBytes >> 20U));
        if (kUploadMib < (kFrameUploadBytes >> 20U) || kUploadMib > (kMostFrameTransferBytes >> 20U)) {
            return std::unexpected<result::Error>{result::fail(result::ErrorClass::InvalidArgument,
                                                               composition::kCompositionDomain,
                                                               code(composition::CompositionError::BadConfiguration),
                                                               "render.frame_transfer_mib is 16 to 256")
                                                      .error()};
        }
        settings_->frameTransferBytes = static_cast<std::uint32_t>(kUploadMib << 20U);
        RAWFRAME_TRY_ASSIGN(says_, context.configuration().truth("render.unavailable_says", false));
        log_ = context.configuration().path("render.unavailable_log").value_or("");
#if defined(_WIN32)
        // A person reads it, and Windows takes either.
        std::ranges::replace(log_, '/', '\\');
#endif
        // A headset's runtime makes the device where one answered.
        if (context.has(kHeadset.name)) {
            RAWFRAME_TRY_ASSIGN(Headset * headset, context.capability(kHeadset));
            if (headset->present()) {
                settings_->vulkan = headset;
            }
        }
        if (const auto kPolicy = context.configuration().text("render.present")) {
            bool known = false;
            for (std::size_t at = 0; at < std::size(kPolicyNames); ++at) {
                if (*kPolicy == kPolicyNames[at]) {
                    policy_ = static_cast<PresentPolicy>(at);
                    known = true;
                }
            }
            if (!known) {
                return std::unexpected<result::Error>{
                    result::fail(result::ErrorClass::InvalidArgument,
                                 composition::kCompositionDomain,
                                 code(composition::CompositionError::BadConfiguration),
                                 "render.present is vsync, adaptive_vsync, low_latency_vsync, or immediate")
                        .error()};
            }
        }
        // The output mode asked of every window: SDR unless
        // named; one that cannot be used falls back to SDR, said so.
        if (const auto kOutput = context.configuration().text("render.output")) {
            const auto kMode = outputModeNamed(*kOutput);
            if (!kMode.has_value()) {
                return std::unexpected<result::Error>{
                    result::fail(result::ErrorClass::InvalidArgument,
                                 composition::kCompositionDomain,
                                 code(composition::CompositionError::BadConfiguration),
                                 "render.output is sdr_srgb, hdr_linear_fp16_rec709, or hdr10_pq_rec2020")
                        .error()};
            }
            output_ = *kMode;
        }
        if (context.has(window::kSurfaces.name)) {
            RAWFRAME_TRY_ASSIGN(windows_, context.capability(window::kSurfaces));
        }
        // A run that keeps its pictures compiles each pipeline as it is asked
        // for, so that a picture holds the same whatever a compiler took.
        captures_ = context.configuration().path("render.capture").has_value() ||
                    context.configuration().path("render.film").has_value();
        if (!captures_) {
            settings_->builders = context.blockingIoExecutor();
            settings_->builder = context.owner();
        }
        readCache(context.configuration());
        return {};
    }

    result::Status start(composition::ParticipantContext& context) noexcept override {
        emitter_ = context.emitter();
        context_ = &context;
        takeWindows();
        poll();
        return {};
    }

    void stop() noexcept override {
        // On the main thread, while the windows are still there.
        if (says_ && ended_.has_value()) {
            ended_->vulkan = settings_->vulkan != nullptr;
            const result::Status kShown =
                window::showMessage(messageOf(*ended_, windows_ != nullptr ? windows_->locales() : std::string_view{}));
            // The launcher reads this one, and leaves out a box of its own.
            if (kShown.has_value()) {
                emitter_.log(diagnostics::Severity::Info,
                             kPlayerTold,
                             "the player was told in a message why the program ends",
                             {});
            } else {
                emitter_.log(diagnostics::Severity::Warning,
                             kPlayerNotTold,
                             "no box could say why nothing is drawn",
                             {diagnostics::field("reason", std::string{kShown.error().description()})});
            }
        }
        if (device_ == nullptr) {
            unasked();
            return;
        }
        keepCache();
        // Surfaces before their windows, which the host ends after the
        // Host; the device itself when this goes.
        for (const auto& [window, surface] : surfaces_) {
            device_->release(surface.key);
        }
        surfaces_.clear();
        if (windows_ != nullptr) {
            emitter_.log(diagnostics::Severity::Info,
                         kSurfaceSummary,
                         "the windows' surfaces on the device",
                         {diagnostics::field("surfacesMade", surfacesMade_),
                          diagnostics::field("prepared", prepared_),
                          diagnostics::field("reconfigured", reconfigured_),
                          diagnostics::field("notDrawable", notDrawable_),
                          diagnostics::field("policy", nameOf(used_.value_or(policy_)))});
        }
    }

    void runHostPhase(composition::HostPhase phase, const composition::HostFrame& /*frame*/) noexcept override {
        if (phase == composition::HostPhase::PresentationExtract) {
            takeWindows();
        } else {
            poll();
        }
    }

    composition::CapabilityObject provide(std::string_view capability) noexcept override {
        if (capability == kDevice.name) {
            return composition::provideAs<DeviceHolder>(*this);
        }
        return {};
    }

    Device* ready() noexcept override {
        return opened_ && !lostSeen_ ? device_.get() : nullptr;
    }

    std::optional<std::string> failure() const override {
        return failure_;
    }

    void stopped(std::string why, Fault fault) noexcept override {
        if (!ended_.has_value() && device_ != nullptr && device_->adapter().has_value()) {
            ended_ = Unavailable{.card = device_->adapter()->name,
                                 .driver = device_->adapter()->driver,
                                 .fault = fault,
                                 .maker = device_->adapter()->maker,
                                 .stopped = true,
                                 .why = std::move(why),
                                 .log = log_};
        }
    }

    std::span<const window::SurfaceState> windows() const noexcept override {
        return states_;
    }

    std::optional<std::pair<std::uint64_t, PreparedSurface>> prepare(window::WindowId window) noexcept override {
        Device* device = ready();
        const auto kSurface = surfaces_.find(window);
        if (device == nullptr || windows_ == nullptr || kSurface == surfaces_.end()) {
            return std::nullopt;
        }
        for (const window::SurfaceState& state : states_) {
            if (state.window != window) {
                continue;
            }
            auto prepared = device->prepare(kSurface->second.key, state, policy_, output_);
            if (!prepared.has_value()) {
                failedSurface(prepared.error());
                device->release(kSurface->second.key);
                surfaces_.erase(kSurface);
                return std::nullopt;
            }
            ++prepared_;
            reconfigured_ += prepared->reconfigured ? 1U : 0U;
            notDrawable_ += prepared->drawable ? 0U : 1U;
            if (prepared->reconfigured && prepared->policy != policy_ && used_ != prepared->policy) {
                // Once per change.
                emitter_.log(diagnostics::Severity::Warning,
                             kSubstituted,
                             "the present policy asked for is not offered: another of its chain is used",
                             {diagnostics::field("asked", nameOf(policy_)),
                              diagnostics::field("used", nameOf(prepared->policy))});
            }
            if (prepared->reconfigured) {
                used_ = prepared->policy;
            }
            if (prepared->outputChanged) {
                told(prepared->output);
            }
            return std::pair{kSurface->second.key, *prepared};
        }
        return std::nullopt;
    }

private:
    /// A window's HDR capability record told at each revision, and
    /// the mode asked for, when another is used, said so.
    void told(const OutputRecord& record) noexcept {
        emitter_.log(diagnostics::Severity::Info,
                     kOutputRecord,
                     "a window's HDR capability record moved to a new revision",
                     {diagnostics::field("revision", record.revision),
                      diagnostics::field("offered", offeredText(record)),
                      diagnostics::field("active", nameOf(record.active)),
                      diagnostics::field("referenceWhiteNits", static_cast<double>(record.referenceWhiteNits)),
                      diagnostics::field("hdrReported", record.display.reported),
                      diagnostics::field("hdrOn", record.display.hdrOn),
                      diagnostics::field("peakNits", static_cast<double>(record.display.peakNits))});
        if (record.fallback != OutputFallback::None) {
            emitter_.log(diagnostics::Severity::Warning,
                         kOutputSubstituted,
                         "the output mode asked for is not used: SDR is",
                         {diagnostics::field("asked", nameOf(output_)),
                          diagnostics::field("used", nameOf(record.active)),
                          diagnostics::field("why", nameOf(record.fallback)),
                          diagnostics::field("revision", record.revision)});
        }
    }

    /// A window's surface on the device, for one surface generation.
    struct Surface {
        std::uint64_t key = 0;
        std::uint32_t generation = 0;
    };

    /// A run with windows that never asked for the device, said with what
    /// its first window had: a client that showed nothing says why.
    void unasked() noexcept {
        if (windows_ == nullptr || requested_ || !settings_.has_value()) {
            return;
        }
        const window::SurfaceState kFirst = states_.empty() ? window::SurfaceState{} : states_[0];
        emitter_.log(diagnostics::Severity::Warning,
                     kUnasked,
                     "no device was asked for: no window had a surface to present to",
                     {diagnostics::field("windows", states_.size()),
                      diagnostics::field("generation", kFirst.generation),
                      diagnostics::field("width", kFirst.pixelSize.width),
                      diagnostics::field("height", kFirst.pixelSize.height)});
    }

    /// The program's windows copied, and the handles of each new surface taken:
    /// what draws has no part in the program's own.
    void takeWindows() noexcept {
        if (!settings_.has_value()) {
            return;
        }
        if (windows_ == nullptr) {
            context_->keepInRow(captures_ || !opened_);
            return;
        }
        const std::span<const window::SurfaceState> kStates = windows_->states();
        // A window's surface is made and changed on the thread its messages come
        // to: some systems ask that thread before they answer.
        const bool kChanged = !std::ranges::equal(states_, kStates, [](const auto& before, const auto& now) {
            return before.window == now.window && before.generation == now.generation &&
                   before.pixelSize.width == now.pixelSize.width && before.pixelSize.height == now.pixelSize.height &&
                   before.occluded == now.occluded && before.display == now.display;
        });
        states_.assign(kStates.begin(), kStates.end());
        for (const window::SurfaceState& state : states_) {
            if (auto bundle = windows_->take(state.window)) {
                handles_[state.window] = *bundle;
            }
        }
        std::erase_if(handles_, [&](const auto& held) {
            return std::ranges::none_of(states_, [&](const window::SurfaceState& state) {
                return state.window == held.first && state.generation == held.second.generation;
            });
        });
        // Until each is as its window asks: a frame that waits for the device or
        // for its turn leaves it for a later one.
        context_->keepInRow(
            captures_ || kChanged || !opened_ || !std::ranges::all_of(states_, [this](const auto& state) {
                const auto kSurface = surfaces_.find(state.window);
                return !handles_.contains(state.window) && (kSurface == surfaces_.end() || device_ == nullptr ||
                                                            device_->fits(kSurface->second.key, state, policy_));
            }));
    }

    /// The handles of `window`'s surface, given once; none while it has none.
    std::optional<window::HandleBundle> handlesOf(window::WindowId window) {
        const auto kHeld = handles_.extract(window);
        return kHeld.empty() ? std::nullopt : std::optional{kHeld.mapped()};
    }

    /// The device asked for, the opening moved on while it lasts, a loss
    /// noticed once after, and the windows' surfaces made as their handles
    /// come.
    void poll() noexcept {
        if (!settings_.has_value()) {
            return;
        }
        if (device_ == nullptr && !requested_) {
            // With windows, only once the first has a surface to present
            // to, so the adapter chosen presents there.
            std::optional<window::HandleBundle> first;
            if (windows_ != nullptr) {
                if (states_.empty()) {
                    return;
                }
                first = handlesOf(states_[0].window);
                if (!first.has_value()) {
                    return;
                }
            }
            requested_ = true;
            auto device = Device::request(*settings_);
            // The device copied the cache it was handed.
            cache_ = {};
            settings_->pipelineCache = {};
            if (!device.has_value()) {
                unavailable(device.error());
                return;
            }
            device_ = std::move(*device);
            if (first.has_value()) {
                associate(states_[0].window, *first);
            }
        }
        if (device_ == nullptr) {
            return;
        }
        if (!opened_) {
            const auto kOpen = device_->open();
            for (; refusedSaid_ < device_->refusedAdapters().size(); ++refusedSaid_) {
                const RefusedAdapter& refused = device_->refusedAdapters()[refusedSaid_];
                emitter_.log(diagnostics::Severity::Error,
                             kAdapterRefused,
                             "a graphics card made no device: the next one is tried, if there is one",
                             {diagnostics::field("adapter", refused.name),
                              diagnostics::field("driver", refused.driver),
                              diagnostics::field("why", refused.why)});
            }
            if (!kOpen.has_value()) {
                sayLeftOut();
                unavailable(kOpen.error());
                device_.reset();
                return;
            }
            if (!*kOpen) {
                return;
            }
            opened_ = true;
            sayLeftOut();
            std::string found;
            for (const std::string& name : device_->adapter()->found) {
                found += (found.empty() ? "" : "; ") + name;
            }
            if (!settings_->adapter.empty() && !found.empty() &&
                !adapterNamed(device_->adapter()->found, settings_->adapter).has_value()) {
                emitter_.log(diagnostics::Severity::Warning,
                             kAdapterNotFound,
                             "no graphics card has the name render.adapter asks for: the usual one is used",
                             {diagnostics::field("wanted", settings_->adapter), diagnostics::field("found", found)});
            }
            // A picture or two a second, where nobody asked for it.
            const bool kSlow = device_->adapter()->software && settings_->adapters != Adapters::Software;
            emitter_.log(kSlow ? diagnostics::Severity::Warning : diagnostics::Severity::Info,
                         kReady,
                         kSlow ? "the device is ready, but the processor draws: no graphics card could be used"
                               : "the device is ready",
                         {diagnostics::field("adapter", device_->adapter()->name),
                          diagnostics::field("driver", device_->adapter()->driver),
                          diagnostics::field("found", found),
                          diagnostics::field("software", device_->adapter()->software),
                          diagnostics::field(
                              "pipelineCache",
                              nameOf(cacheTooLarge_ ? PipelineCacheOutcome::Damaged : device_->pipelineCacheOutcome())),
                          diagnostics::field("pipelineCacheBytes", cacheRead_)});
        }
        if (!lostSeen_ && device_->lost()) {
            lostSeen_ = true;
            emitter_.log(diagnostics::Severity::Error, kLost, "the device was lost: nothing more is drawn", {});
            stopped("the device was lost", Fault::Unknown);
            // A lost device is the presentation's end, and the Host's policy
            // a client's exit.
            if (context_ != nullptr) {
                context_->reportHealth(composition::Health::Unhealthy, "device_lost");
            }
        }
        if (windows_ != nullptr) {
            follow();
        }
    }

    /// Each window's new surface generation made a surface, and a window
    /// gone or without a surface its surface released; in a later iteration where
    /// the device is still given a frame.
    void follow() noexcept {
        for (auto at = surfaces_.begin(); at != surfaces_.end();) {
            bool current = false;
            for (const window::SurfaceState& state : states_) {
                current = current || (state.window == at->first && state.generation == at->second.generation);
            }
            if (current) {
                ++at;
            } else if (!device_->settleSoon()) {
                return;
            } else {
                device_->release(at->second.key);
                at = surfaces_.erase(at);
            }
        }
        for (const window::SurfaceState& state : states_) {
            if (state.generation == 0 || surfaces_.contains(state.window)) {
                continue;
            }
            if (!device_->settleSoon()) {
                return;
            }
            if (auto bundle = handlesOf(state.window)) {
                associate(state.window, *bundle);
            }
        }
    }

    void associate(window::WindowId window, const window::HandleBundle& bundle) noexcept {
        auto made = device_->associate(bundle);
        if (!made.has_value()) {
            failedSurface(made.error());
            return;
        }
        surfaces_[window] = Surface{.key = *made, .generation = bundle.generation};
        ++surfacesMade_;
        emitter_.log(diagnostics::Severity::Info,
                     kSurfaceMade,
                     "a window's surface was made on the device",
                     {diagnostics::field("generation", bundle.generation)});
    }

    void failedSurface(const result::Error& error) noexcept {
        emitter_.log(diagnostics::Severity::Warning,
                     kSurfaceFailed,
                     "a window's surface could not be used: it shows nothing",
                     {diagnostics::field("reason", std::string{error.description()})});
    }

    /// The adapters the device layer cannot use, whether another serves or none.
    void sayLeftOut() noexcept {
        for (const RefusedAdapter& kEach : device_->leftOutAdapters()) {
            emitter_.log(diagnostics::Severity::Info,
                         kAdapterLeftOut,
                         "an adapter is there that the device layer cannot use",
                         {diagnostics::field("adapter", kEach.name),
                          diagnostics::field("driver", kEach.driver),
                          diagnostics::field("why", kEach.why)});
        }
    }

    /// Why, and the adapters left out when the device layer listed none.
    void unavailable(const result::Error& error) noexcept {
        std::string_view seen;
        for (const result::ContextField& each : error.context()) {
            seen = each.key == "left_out" ? std::string_view{each.value} : seen;
        }
        emitter_.log(diagnostics::Severity::Error,
                     kUnavailable,
                     "no device could be had: nothing is drawn",
                     {diagnostics::field("reason", std::string{error.description()}),
                      diagnostics::field("leftOut", std::string{seen})});
        failure_ = std::string{error.description()} +
                   (seen.empty() ? std::string{} : " (left out: " + std::string{seen} + ")");
        // Of several cards the one that is mended the most easily. Told as the
        // program ends, which one that is nothing without its view does.
        const RefusedAdapter* const kNamed =
            device_ != nullptr ? toMend(device_->refusedAdapters(), device_->leftOutAdapters()) : nullptr;
        ended_ = kNamed == nullptr ? Unavailable{.why = *failure_, .log = log_}
                                   : Unavailable{.card = kNamed->name,
                                                 .driver = kNamed->driver,
                                                 .fault = kNamed->fault,
                                                 .maker = kNamed->maker,
                                                 .why = kNamed->why,
                                                 .log = log_};
        if (says_ && context_ != nullptr) {
            context_->reportHealth(composition::Health::Unhealthy, "device_unavailable");
        }
    }

    /// The driver's pipeline cache kept between runs, at
    /// `render.pipeline_cache`: read as the device is asked for, written
    /// whole as it ends. A file that cannot be read starts an empty cache;
    /// Maul RHI refuses one damaged or from another driver.
    void readCache(const composition::Configuration& configuration) {
#if RAWFRAME_FILE_SYSTEM
        cachePath_ = configuration.path("render.pipeline_cache");
        if (!cachePath_.has_value() || !settings_.has_value()) {
            return;
        }
        std::error_code error;
        const std::uintmax_t kSize = std::filesystem::file_size(*cachePath_, error);
        // One past the bound is left unread and said to be damaged.
        if (error || kSize > kMostPipelineCacheBytes) {
            cacheTooLarge_ = !error;
            return;
        }
        if (auto read = base::readWholeFile(*cachePath_, std::size_t{1} << 30U)) {
            const auto kBytes = std::as_bytes(std::span{read->data(), read->size()});
            cache_.assign(kBytes.begin(), kBytes.end());
            cacheRead_ = cache_.size();
            settings_->pipelineCache = cache_;
        }
#else
        static_cast<void>(configuration);
#endif
    }

    /// The driver's cache as it ends, put in place whole, or the old one
    /// left; either is said.
    void keepCache() noexcept {
#if RAWFRAME_FILE_SYSTEM
        if (!cachePath_.has_value() || !opened_ || lostSeen_) {
            return;
        }
        auto cache = device_->pipelineCache();
        if (!cache.has_value()) {
            emitter_.log(diagnostics::Severity::Warning,
                         kCacheNotKept,
                         "the driver's pipeline cache could not be kept",
                         {diagnostics::field("reason", std::string{cache.error().description()})});
            return;
        }
        if (!base::replaceFile(*cachePath_, *cache)) {
            emitter_.log(diagnostics::Severity::Warning,
                         kCacheNotKept,
                         "the driver's pipeline cache could not be kept",
                         {diagnostics::field("reason", std::string{"it could not be written"})});
            return;
        }
        emitter_.log(diagnostics::Severity::Info,
                     kCacheKept,
                     "the driver's pipeline cache was kept for the next run",
                     {diagnostics::field("bytes", cache->size())});
#endif
    }

    std::optional<DeviceSettings> settings_;
    std::optional<std::string> cachePath_;
    std::vector<std::byte> cache_;
    std::size_t cacheRead_ = 0;
    bool cacheTooLarge_ = false;
    bool says_ = false;
    /// The log's file, which the message names.
    std::string log_;
    /// Why nothing is drawn any more, told as the program ends.
    std::optional<Unavailable> ended_;
    /// How many adapters that made no device were told in the log.
    std::size_t refusedSaid_ = 0;
    std::optional<std::string> failure_;
    PresentPolicy policy_ = PresentPolicy::Vsync;
    OutputMode output_ = OutputMode::SdrSrgb;
    std::optional<PresentPolicy> used_;
    window::Surfaces* windows_ = nullptr;
    /// The windows as this frame has them, and the handles of the surfaces not
    /// yet made on the device.
    std::vector<window::SurfaceState> states_;
    std::map<window::WindowId, window::HandleBundle> handles_;
    bool requested_ = false;
    std::unique_ptr<Device> device_;
    std::map<window::WindowId, Surface> surfaces_;
    std::uint64_t surfacesMade_ = 0;
    std::uint64_t prepared_ = 0;
    std::uint64_t reconfigured_ = 0;
    std::uint64_t notDrawable_ = 0;
    bool opened_ = false;
    /// A run that keeps its pictures holds the same in each, whatever a thread
    /// takes: made in one row.
    bool captures_ = false;
    bool lostSeen_ = false;
    diagnostics::Emitter emitter_;
    composition::ParticipantContext* context_ = nullptr;
};

result::Result<composition::ParticipantOwner> make(composition::ParticipantContext& context) noexcept {
    auto participant = std::make_unique<DeviceParticipant>();
    RAWFRAME_TRY(participant->load(context));
    return composition::ParticipantOwner{participant.release()};
}

} // namespace

void registerParticipants(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "rawframe.render.device",
        .factory = &make,
        .scope = composition::LifetimeScope::Runtime,
        .providedCapabilities = kProvided,
        .optionalCapabilities = kMaybe,
        .eligibility = {.roles = ~kServer},
        .executor = {.blockingIo = true,
                     .quota = {.maximumPendingTasks = execution::kMaximumBlockingIoWorkers, .mayOutlast = true}},
        // Stopping releases surfaces, which waits for nothing; destroying the
        // device waits for it to idle and the driver to end its own threads,
        // some 20 ms on lavapipe and ten times that on a loaded machine.
        // One that ends in its first seconds may wait for a compile besides,
        // which nothing can stop: that is told as an overrun and stays within
        // the whole's budget.
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(250)},
        .observabilityIdentity = "render.device",
        .budgetOwner = "render",
        .hostPhases =
            static_cast<std::uint16_t>(composition::hostPhaseBit(composition::HostPhase::PresentationExtract) |
                                       composition::hostPhaseBit(composition::HostPhase::Present)),
        .ahead = true,
    });
    registerFrames(registrar);
}

} // namespace rawframe::render
