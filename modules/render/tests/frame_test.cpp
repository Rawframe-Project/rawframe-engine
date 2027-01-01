// The frames `render` owns on lavapipe: a frame nothing drew in is
// black; recorders declare in their order, the first to draw into the
// picture clearing it and the next keeping what it drew; and a recorder's
// refusal drops the frame, every recorder told, the next frame whole. Two
// may run at a time, each keeping its own picture and its own pace.
// Skips where no adapter answers, unless RAWFRAME_REQUIRE_GPU is set.

#include "rawframe/base/files.h"
#include "rawframe/base/platform.h"
#include "rawframe/composition/composition.h"
#include "rawframe/composition/configuration.h"
#include "rawframe/execution/executor.h"
#include "rawframe/render/capture.h"
#include "rawframe/render/device.h"
#include "rawframe/render/errors.h"
#include "rawframe/render/frame.h"
#include "rawframe/render/loading.h"
#include "rawframe/render/pace.h"
#include "rawframe/render/registrar.h"
#include "rawframe/render/timing.h"
#include "rawframe/render/uploads.h"
#include "rawframe/test/device.h"
#include "rawframe/test/executors.h"
#include "rawframe/test/scratch.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <maul-rhi/encoder.h>
#include <maul-rhi/frame.h>
#include <maul-rhi/resources.h>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#if RAWFRAME_FILE_SYSTEM
#include <filesystem>
#endif
#if defined(_WIN32)
#include <windows.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#else
#include <unistd.h>
#endif

using namespace rawframe;

namespace {

using test::opened;

constexpr std::uint32_t kSide = 8;

/// Fills the picture with `color` in a pass of its own, or refuses.
class Filling final : public render::FrameRecorder {
public:
    Filling(std::array<float, 4> filled, std::vector<std::string>& log, std::string name)
        : color(filled), log_(log), name_(std::move(name)) {
    }

    std::array<float, 4> color;
    bool refuse = false;
    /// Records more than a frame's commands hold, and does not mind.
    bool floods = false;

    void plan(render::UploadBudget& /*uploads*/, std::uint32_t /*height*/) override {
    }

    bool cleared = false;

    result::Status declare(render::Frame& frame) override {
        log_.push_back(name_ + " declares");
        if (refuse) {
            return std::unexpected<result::Error>{result::fail(result::ErrorClass::Unavailable,
                                                               render::kRenderDomain,
                                                               render::code(render::RenderError::Device),
                                                               "refused")
                                                      .error()};
        }
        cleared = frame.clearsPicture();
        mrhiPassDef def = mrhiDefaultPassDef();
        def.colorTargets[0].resource = mrhiResourceId{.index1 = static_cast<std::uint32_t>(frame.picture >> 32U),
                                                      .generation = static_cast<std::uint32_t>(frame.picture)};
        // Its own color, as a clear: the first pass clears, so a later one
        // keeping what is there must draw; a clear stands in for drawing.
        def.colorTargets[0].load = mrhi_loadClear;
        def.colorTargets[0].store = mrhi_storeKeep;
        def.colorTargets[0].clear = mrhiColor{.red = color[0], .green = color[1], .blue = color[2], .alpha = color[3]};
        def.colorTargetCount = 1;
        def.neverCull = true;
        // Timed by its name, where the frame times its passes.
        render::timePass(frame, def, name_);
        if (mrhiAddPass(frame.device->native(), &def, &pass_) != mrhi_success) {
            return std::unexpected<result::Error>{result::fail(result::ErrorClass::Unavailable,
                                                               render::kRenderDomain,
                                                               render::code(render::RenderError::Device),
                                                               "no pass")
                                                      .error()};
        }
        return {};
    }

    result::Status record(render::Frame& frame) override {
        log_.push_back(name_ + " records");
        if (floods) {
            mrhiDevice* const kNative = frame.device->native();
            const mrhiScissorRect kRect{.width = kSide, .height = kSide};
            static_cast<void>(mrhiPass_Begin(kNative, pass_));
            for (int at = 0; at < 1'000'000 && mrhiPass_SetScissor(kNative, pass_, &kRect) == mrhi_success; ++at) {
            }
            static_cast<void>(mrhiPass_End(kNative, pass_));
            return {};
        }
        if (mrhiPass_Begin(frame.device->native(), pass_) != mrhi_success ||
            mrhiPass_End(frame.device->native(), pass_) != mrhi_success) {
            return std::unexpected<result::Error>{result::fail(result::ErrorClass::Unavailable,
                                                               render::kRenderDomain,
                                                               render::code(render::RenderError::Device),
                                                               "not recorded")
                                                      .error()};
        }
        return {};
    }

    void ended(bool submitted) noexcept override {
        log_.push_back(name_ + (submitted ? " submitted" : " dropped"));
    }

private:
    std::vector<std::string>& log_;
    std::string name_;
    mrhiPassId pass_{};
};

/// Copies a shared texture opened here into the picture, then hands it
/// back unless told to keep it.
class Taking final : public render::FrameRecorder {
public:
    explicit Taking(std::uint64_t texture, bool handsBack = true) : texture_(texture), handsBack_(handsBack) {
    }

    void plan(render::UploadBudget& /*uploads*/, std::uint32_t /*height*/) override {
    }

    result::Status declare(render::Frame& frame) override {
        mrhiDevice* native = frame.device->native();
        to_ = mrhiResourceId{.index1 = static_cast<std::uint32_t>(frame.picture >> 32U),
                             .generation = static_cast<std::uint32_t>(frame.picture)};
        static_cast<void>(frame.clearsPicture());
        if (mrhiImportTexture(native,
                              mrhiTextureId{.index1 = static_cast<std::uint32_t>(texture_ >> 32U),
                                            .generation = static_cast<std::uint32_t>(texture_)},
                              &from_) != mrhi_success) {
            return refused("not imported");
        }
        const std::array<mrhiAccess, 2> kAccesses = {
            mrhiAccess{.resource = from_,
                       .kind = mrhi_accessCopySource,
                       .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1}},
            mrhiAccess{.resource = to_,
                       .kind = mrhi_accessCopyDestination,
                       .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1}}};
        mrhiPassDef def = mrhiDefaultPassDef();
        def.passClass = mrhi_passTransfer;
        def.accesses = kAccesses.data();
        def.accessCount = static_cast<std::uint32_t>(kAccesses.size());
        def.neverCull = true;
        if (mrhiAddPass(native, &def, &pass_) != mrhi_success ||
            (handsBack_ && mrhiResource_HandOver(native, from_) != mrhi_success)) {
            return refused("no pass");
        }
        return {};
    }

    result::Status record(render::Frame& frame) override {
        mrhiDevice* native = frame.device->native();
        const mrhiTextureCopy kFrom{.resource = from_};
        const mrhiTextureCopy kTo{.resource = to_};
        const mrhiExtent3d kExtent{.width = kSide, .height = kSide, .depthOrLayers = 1};
        if (mrhiPass_Begin(native, pass_) != mrhi_success ||
            mrhiPass_CopyTexture(native, pass_, &kFrom, &kTo, &kExtent) != mrhi_success ||
            mrhiPass_End(native, pass_) != mrhi_success) {
            return refused("not recorded");
        }
        return {};
    }

    void ended(bool) noexcept override {
    }

private:
    static result::Status refused(const char* why) {
        return std::unexpected<result::Error>{
            result::fail(
                result::ErrorClass::Unavailable, render::kRenderDomain, render::code(render::RenderError::Device), why)
                .error()};
    }

    std::uint64_t texture_;
    bool handsBack_ = true;
    mrhiResourceId from_{};
    mrhiResourceId to_{};
    mrhiPassId pass_{};
};

std::array<int, 4> first(const std::vector<std::byte>& pixels) {
    return {std::to_integer<int>(pixels[0]),
            std::to_integer<int>(pixels[1]),
            std::to_integer<int>(pixels[2]),
            std::to_integer<int>(pixels[3])};
}

} // namespace

RAWFRAME_TEST(ALoadingEndsWithEveryViewWholeOrWhenNothingMoreComes) {
    using Said = std::vector<render::Lacking>;
    struct Case {
        std::string_view name;
        /// What is said in the iteration at so many tenths of a second.
        Said (*said)(int tenth);
        /// The one it is over at.
        int over;
        int apart = 1;
        /// What never came.
        std::uint32_t never = 0;
    };
    constexpr auto kThree = [](int tenth) {
        return tenth < 30 ? Said{{.things = 9, .come = static_cast<std::uint64_t>(tenth)}} : Said{{.come = 30}};
    };
    const std::array<Case, 10> kCases = {
        Case{"nothing to draw but a UI",
             [](int) {
                 return Said{};
             },
             0},
        Case{"a scene, or a canvas, whole after three seconds", kThree, 30},
        Case{"a mesh missing for good",
             [](int tenth) {
                 return Said{{.things = 2, .come = static_cast<std::uint64_t>(std::min(tenth, 20))}};
             },
             70,
             1,
             2},
        Case{"more found while it comes, for longer than is waited for nothing",
             [](int tenth) {
                 return tenth < 90 ? Said{{.things = static_cast<std::uint32_t>(1 + tenth),
                                           .come = static_cast<std::uint64_t>(tenth / 40)}}
                                   : Said{{}};
             },
             90},
        Case{"one pipeline compiled for twelve seconds, and a mesh missing for good",
             [](int tenth) {
                 return Said{{.things = 2, .making = tenth < 120}};
             },
             169,
             1,
             2},
        Case{"fewer in view, none of it come",
             [](int tenth) {
                 return Said{{.things = static_cast<std::uint32_t>(100 - tenth)}};
             },
             50,
             1,
             50},
        Case{"a server that never answers, and a UI",
             [](int) {
                 return Said{{.things = 1}};
             },
             50,
             1,
             1},
        Case{"a server that refuses, or is lost",
             [](int tenth) {
                 return tenth < 7 ? Said{{.things = 1}} : Said{};
             },
             7},
        Case{"two views, one whole before the other",
             [](int tenth) {
                 return Said{{.things = tenth < 10 ? 3U : 0U}, {.things = tenth < 25 ? 3U : 0U}};
             },
             25},
        Case{"iterations held up for two seconds each, which are not two of waiting",
             [](int tenth) {
                 return tenth < 200 ? Said{{.things = 1}} : Said{};
             },
             200,
             20},
    };
    for (const Case& each : kCases) {
        render::Loading loading;
        int over = -1;
        for (int tenth = 0; tenth < 300 && over < 0; tenth += each.apart) {
            RAWFRAME_EXPECT(loading.left() > 0);
            for (const render::Lacking& kEach : each.said(tenth)) {
                loading.lacks(kEach);
            }
            loading.judge({.nanoseconds = tenth * 100'000'000LL});
            over = loading.over() ? tenth : -1;
        }
        if (over != each.over) {
            std::printf(
                "%.*s: over at %d, not %d\n", static_cast<int>(each.name.size()), each.name.data(), over, each.over);
        }
        RAWFRAME_EXPECT(over == each.over);
        // For good, whatever is lacked later.
        loading.lacks({.things = 5, .come = 1000});
        loading.judge({.nanoseconds = 100'000'000'000LL});
        RAWFRAME_EXPECT(loading.over() && loading.left() == each.never);
    }
}

RAWFRAME_TEST(FramesAreMadeOfTheirRecordersInOrder) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(framer.has_value());
    if (!framer.has_value()) {
        return;
    }
    std::vector<std::string> log;
    const auto kMade = [&](std::span<render::FrameRecorder* const> recorders) {
        RAWFRAME_EXPECT((*framer)->finish(test::kFrameWait).has_value());
        auto made = (*framer)->make(recorders, {.width = kSide, .height = kSide, .readBack = true}, [&log] {
            log.push_back("handing");
        });
        RAWFRAME_EXPECT((*framer)->finish(test::kFrameWait).has_value());
        return made;
    };
    // Nothing drew: black.
    RAWFRAME_EXPECT(kMade({}).value_or(false));
    const auto kBlack = (*framer)->pixels();
    RAWFRAME_EXPECT(kBlack.has_value() && first(*kBlack) == (std::array<int, 4>{0, 0, 0, 255}));

    // Red, then green: declared and recorded in order; the first clears.
    log.clear();
    Filling red{{1, 0, 0, 1}, log, "red"};
    Filling green{{0, 1, 0, 1}, log, "green"};
    const std::array<render::FrameRecorder*, 2> kBoth = {&red, &green};
    RAWFRAME_EXPECT(kMade(kBoth).value_or(false));
    RAWFRAME_EXPECT(red.cleared && !green.cleared);
    RAWFRAME_EXPECT(log == (std::vector<std::string>{"red declares",
                                                     "green declares",
                                                     "red records",
                                                     "green records",
                                                     "handing",
                                                     "red submitted",
                                                     "green submitted"}));
    const auto kGreen = (*framer)->pixels();
    RAWFRAME_EXPECT(kGreen.has_value() && first(*kGreen) == (std::array<int, 4>{0, 255, 0, 255}));

    // The second refuses: the frame is dropped, those that declared told.
    log.clear();
    green.refuse = true;
    RAWFRAME_EXPECT(!kMade(kBoth).has_value());
    RAWFRAME_EXPECT(log ==
                    (std::vector<std::string>{"red declares", "green declares", "red dropped", "green dropped"}));
    // The next frame is whole.
    green.refuse = false;
    RAWFRAME_EXPECT(kMade(kBoth).value_or(false));
    RAWFRAME_EXPECT((*framer)->statistics().frames == 3);

    // Nothing drew in one before any had a picture, which is no flash; one between
    // two that have is, once the picture is back.
    RAWFRAME_EXPECT(kMade({}).value_or(false) && (*framer)->statistics().framesEmpty == 0);
    RAWFRAME_EXPECT(kMade(kBoth).value_or(false) && (*framer)->statistics().framesEmpty == 1);
}

RAWFRAME_TEST(TwoFramesRunAtATimeAndEachGivesItsOwnPicture) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto framer = render::Framer::create(*kDevice, 2);
    RAWFRAME_EXPECT(framer.has_value());
    if (!framer.has_value()) {
        return;
    }
    std::vector<std::string> log;
    Filling red{{1, 0, 0, 1}, log, "red"};
    Filling green{{0, 1, 0, 1}, log, "green"};
    // Again and again, as a device may be done with the first by chance; in
    // half the rounds each is submitted beside what comes after it.
    std::atomic<int> taken = 0;
    const std::function<void()> kTaken = [&taken] {
        ++taken;
    };
    for (int round = 0; round < 20; ++round) {
        for (render::FrameRecorder* each : std::array<render::FrameRecorder*, 2>{&red, &green}) {
            const std::array<render::FrameRecorder*, 1> kOne = {each};
            RAWFRAME_EXPECT((*framer)
                                ->make(kOne,
                                       {.width = each == &red ? kSide : 2 * kSide, .height = kSide, .readBack = true},
                                       {},
                                       round % 2 == 0 ? kTaken : std::function<void()>{})
                                .value_or(false));
        }
        RAWFRAME_EXPECT((*framer)->finish(test::kFrameWait).has_value());
        const auto kFirst = (*framer)->picture();
        const auto kSecond = (*framer)->picture();
        RAWFRAME_EXPECT(kFirst.has_value() && kFirst->width == kSide &&
                        first(kFirst->pixels) == (std::array<int, 4>{255, 0, 0, 255}));
        RAWFRAME_EXPECT(kSecond.has_value() && kSecond->width == 2 * kSide &&
                        first(kSecond->pixels) == (std::array<int, 4>{0, 255, 0, 255}));
        RAWFRAME_EXPECT(!(*framer)->picture().has_value());
    }
    RAWFRAME_EXPECT((*framer)->statistics().framesDone == 40 && taken == 20);
}

RAWFRAME_TEST(AFrameThatWaitedItsTurnIsNotSlow) {
    const auto kAt = [](std::int64_t ms) {
        return execution::MonotonicInstant{ms * 1'000'000};
    };
    const auto kMs = [](execution::MonotonicDuration time) {
        return time.nanoseconds / 1'000'000;
    };
    // Two of ten milliseconds each, the second handed over two after the
    // first, so it is done eighteen after that.
    render::PaceWatch watch;
    watch.submitted(kAt(0));
    watch.submitted(kAt(2));
    watch.looked(kAt(9), 0, {});
    watch.looked(kAt(11), 1, {});
    RAWFRAME_EXPECT(watch.pace().done == 1 && kMs(watch.pace().atLeast) == 9 && kMs(watch.pace().atMost) == 11);
    watch.looked(kAt(19), 1, {});
    watch.looked(kAt(21), 2, {});
    // Alone it took eight at least; the two together nineteen, so nine each.
    RAWFRAME_EXPECT(watch.pace().done == 2 && kMs(watch.pace().atLeast) == 9 && kMs(watch.pace().atMost) == 12);

    // Sixty milliseconds each, on a driver that takes a frame only once the
    // one before the last is done: seen once a frame, and slow all the same.
    render::PaceWatch slow;
    slow.submitted(kAt(0));
    for (std::int64_t frame = 1; frame < 6; ++frame) {
        slow.looked(kAt((frame - 1) * 60), static_cast<std::uint64_t>(frame - 1), {});
        slow.submitted(kAt((frame - 1) * 60));
    }
    slow.looked(kAt(300), 5, {});
    RAWFRAME_EXPECT(slow.pace().done == 5 && kMs(slow.pace().atLeast) >= 40 && kMs(slow.pace().atLeast) <= 60);

    // A device that needs at most twelve and idles while the next frame is
    // made, thirty a turn: the frame before runs as the turn begins, and is
    // long done as the next is handed over.
    render::PaceWatch fast;
    for (std::int64_t frame = 0; frame < 6; ++frame) {
        const std::int64_t kTurn = frame * 30;
        fast.looked(kAt(kTurn), static_cast<std::uint64_t>(std::max<std::int64_t>(frame - 1, 0)), {});
        fast.looked(kAt(kTurn + 29), static_cast<std::uint64_t>(frame), {});
        fast.submitted(kAt(kTurn + 29));
        RAWFRAME_EXPECT(kMs(fast.pace().atLeast) <= 12);
    }
}

RAWFRAME_TEST(AFrameSaysWhatItTookOfItsLimitsAndWhichOneRefusedIt) {
    // Four passes a frame: two recorders and the readback take three, kept
    // as the most taken beside the limits. Five recorders are one past:
    // the frame is refused naming the limit, though the recorder refused
    // gave no reason of the device's, and the refused frame's four count.
    const auto kDevice = opened({.adapters = render::Adapters::Any, .framePasses = 4});
    if (kDevice == nullptr) {
        return;
    }
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(framer.has_value());
    if (!framer.has_value()) {
        return;
    }
    RAWFRAME_EXPECT((*framer)->statistics().limits.passes == 4 &&
                    (*framer)->statistics().limits.commandBytes == render::DeviceSettings{}.frameCommandBytes);
    std::vector<std::string> log;
    std::vector<std::unique_ptr<Filling>> fillings;
    std::vector<render::FrameRecorder*> recorders;
    for (int at = 0; at < 5; ++at) {
        fillings.push_back(std::make_unique<Filling>(std::array<float, 4>{0, 0, 1, 1}, log, "blue"));
        recorders.push_back(fillings.back().get());
    }
    const render::FrameTarget kTarget{.width = kSide, .height = kSide, .readBack = true};
    RAWFRAME_EXPECT((*framer)->make(std::span{recorders}.first(2), kTarget).value_or(false));
    const render::FramerStatistics& kStatistics = (*framer)->statistics();
    RAWFRAME_EXPECT(kStatistics.mostUsed.passes == 3 && kStatistics.mostUsed.resources >= 1 &&
                    kStatistics.mostUsed.commandBytes > 0 && kStatistics.mostUsed.accesses > 0);
    RAWFRAME_EXPECT((*framer)->finish(test::kFrameWait).has_value());

    const auto kRefused = (*framer)->make(recorders, kTarget);
    RAWFRAME_EXPECT(!kRefused.has_value());
    if (!kRefused.has_value()) {
        std::string limit;
        for (const auto& kField : kRefused.error().context()) {
            if (kField.key == "limit") {
                limit = kField.value;
            }
        }
        RAWFRAME_EXPECT(kRefused.error().description() == "no pass" && limit == "framePasses");
    }
    RAWFRAME_EXPECT((*framer)->statistics().mostUsed.passes == 4);
    // The next frame within the limit is whole, and names nothing. So is the
    // one after a frame refused as late as at its submission.
    RAWFRAME_EXPECT((*framer)->make(std::span{recorders}.first(3), kTarget).value_or(false));
    RAWFRAME_EXPECT((*framer)->finish(test::kFrameWait).has_value());
    fillings[0]->floods = true;
    log.clear();
    const auto kLate = (*framer)->make(std::span{recorders}.first(1), {.width = kSide, .height = kSide});
    RAWFRAME_EXPECT(!kLate.has_value() && kLate.error().description() == "the frame could not be submitted" &&
                    log.back() == "blue dropped");
    // Submitted beside, the same is said once it is waited for.
    log.clear();
    RAWFRAME_EXPECT(
        (*framer)->make(std::span{recorders}.first(1), {.width = kSide, .height = kSide}, {}, [] {}).value_or(false) &&
        (*framer)->settling() && !std::ranges::contains(log, "blue dropped"));
    const auto kAfter = (*framer)->settle();
    RAWFRAME_EXPECT(!kAfter.has_value() && kAfter.error().description() == "the frame could not be submitted" &&
                    log.back() == "blue dropped" && !(*framer)->settling());
    fillings[0]->floods = false;
    RAWFRAME_EXPECT((*framer)->make(std::span{recorders}.first(1), kTarget).value_or(false));
}

// Where a frame is submitted beside what follows it: not on a phone (frames.cpp).
#if RAWFRAME_THREADS && !defined(__ANDROID__) && !(defined(__APPLE__) && TARGET_OS_IPHONE)
namespace {

/// Draws in each iteration a frame is planned in, and keeps for each how many
/// were lost and whether one was planned. The third frame does not fit.
class Flooding final : public composition::Participant {
public:
    static inline std::vector<std::pair<std::uint32_t, bool>> seen;

    result::Status load(composition::ParticipantContext& context) {
        RAWFRAME_TRY_ASSIGN(frames_, context.capability(render::kFrames));
        return {};
    }
    void runHostPhase(composition::HostPhase /*phase*/, const composition::HostFrame& /*frame*/) noexcept override {
        if (!joined_ && frames_->device() != nullptr) {
            frames_->join(filling_, 0);
            joined_ = true;
            return;
        }
        if (!joined_) {
            return;
        }
        const bool kPlanned = frames_->planned().has_value();
        if (!kPlanned && frames_->lost() == 0) {
            return;
        }
        seen.emplace_back(frames_->lost(), kPlanned);
        filling_.floods = seen.size() == 3;
        if (kPlanned) {
            frames_->ready(filling_);
        }
    }
    void stop() noexcept override {
        if (joined_) {
            frames_->leave(filling_);
        }
    }

private:
    render::Frames* frames_ = nullptr;
    std::vector<std::string> log_;
    Filling filling_{{1, 0, 0, 1}, log_, "red"};
    bool joined_ = false;
};

result::Result<composition::ParticipantOwner> makeFlooding(composition::ParticipantContext& context) noexcept {
    auto made = std::make_unique<Flooding>();
    RAWFRAME_TRY(made->load(context));
    return composition::ParticipantOwner{made.release()};
}

constexpr std::string_view kFloodingNeeds[] = {render::kFrames.name};

void registerFlooding(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "test.flooding",
        .factory = &makeFlooding,
        .scope = composition::LifetimeScope::World,
        .requiredCapabilities = kFloodingNeeds,
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
        .hostPhases = composition::hostPhaseBit(composition::HostPhase::Present),
    });
}

} // namespace

RAWFRAME_TEST(AFrameRefusedBesideTakesTheNextWithIt) {
    if (opened() == nullptr) {
        return;
    }
    constexpr std::array<composition::RegistrarEntry, 2> kRegistrars = {
        composition::RegistrarEntry{"render", &render::registerParticipants, render::kScopes},
        composition::RegistrarEntry{"test", &registerFlooding, render::kScopes}};
    std::vector<composition::Problem> problems;
    const auto kPlan = composition::compose(
        composition::CompositionRequest{.registrars = kRegistrars,
                                        .shutdownBudget = execution::MonotonicDuration::fromSeconds(5)},
        problems);
    const auto kConfiguration = composition::Configuration::parse(
        "render.device = any\nrender.offscreen = true\nrender.width = 8\nrender.height = 8\nrender.read_every = 0\n"
        "render.submitting_beside = true\n");
    RAWFRAME_EXPECT(kPlan.has_value() && problems.empty() && kConfiguration.has_value());
    if (!kPlan.has_value() || !kConfiguration.has_value()) {
        return;
    }
    execution::Executor workers{{.kind = execution::ExecutorKind::BlockingIo, .workers = 1}};
    execution::ManualClock clock;
    execution::CancellationScope root{clock};
    composition::Composition composition{*kPlan,
                                         composition::HostServices{.clock = &clock,
                                                                   .scope = &root,
                                                                   .cpu = &test::cpuExecutor(),
                                                                   .blockingIo = &workers,
                                                                   .configuration = &*kConfiguration}};
    RAWFRAME_EXPECT(composition.start().has_value());
    for (std::uint64_t iteration = 1; iteration < 5000 && Flooding::seen.size() < 6; ++iteration) {
        const composition::HostFrame kFrame{.iteration = iteration, .now = {}};
        composition.runHostPhase(composition::HostPhase::PlatformPoll, kFrame);
        composition.runHostPhase(composition::HostPhase::Present, kFrame);
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    composition.stop();
    // Each planned until it is made counts as lost. The third is refused once the
    // fourth would be planned, which is not.
    using Seen = std::vector<std::pair<std::uint32_t, bool>>;
    RAWFRAME_EXPECT(
        Flooding::seen.size() == 6 &&
        std::ranges::equal(std::span{Flooding::seen}.first(4), Seen{{1, true}, {1, true}, {1, true}, {2, false}}) &&
        Flooding::seen[4].second && Flooding::seen[5].first == 1);
}
#endif

#if RAWFRAME_THREADS && RAWFRAME_FILE_SYSTEM
namespace {

/// Fills each picture with the last two bits of the step it is of, and lacks something in the first
/// three iterations of the fourth step it draws in.
class Filmed final : public composition::Participant {
public:
    static inline std::uint64_t step = 0;
    static inline int steps = 0;

    result::Status load(composition::ParticipantContext& context) {
        RAWFRAME_TRY_ASSIGN(frames_, context.capability(render::kFrames));
        return {};
    }
    void runHostPhase(composition::HostPhase /*phase*/, const composition::HostFrame& /*frame*/) noexcept override {
        if (!joined_ && frames_->device() != nullptr) {
            frames_->join(filling_, 0);
            joined_ = true;
        }
        // Until there is a device nothing is seen.
        if (!joined_ || !frames_->planned().has_value()) {
            frames_->lacks({.things = 1, .worlds = true});
            return;
        }
        steps += std::exchange(last_, step) != step ? 1 : 0;
        const bool kLacks = steps == 4 && waited_++ < 3;
        frames_->lacks({.things = kLacks ? 1U : 0U, .making = kLacks});
        filling_.color = {kLacks ? 1.0F : 0.0F, static_cast<float>(steps % 2), static_cast<float>(steps / 2 % 2), 1};
        frames_->ready(filling_);
    }
    void stop() noexcept override {
        if (joined_) {
            frames_->leave(filling_);
        }
    }

private:
    render::Frames* frames_ = nullptr;
    std::vector<std::string> log_;
    Filling filling_{{0, 0, 0, 1}, log_, "step"};
    bool joined_ = false;
    std::uint64_t last_ = 0;
    int waited_ = 0;
};

result::Result<composition::ParticipantOwner> makeFilmed(composition::ParticipantContext& context) noexcept {
    auto made = std::make_unique<Filmed>();
    RAWFRAME_TRY(made->load(context));
    return composition::ParticipantOwner{made.release()};
}

constexpr std::string_view kFilmedNeeds[] = {render::kFrames.name};

void registerFilmed(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "test.filmed",
        .factory = &makeFilmed,
        .scope = composition::LifetimeScope::World,
        .requiredCapabilities = kFilmedNeeds,
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
        .hostPhases = composition::hostPhaseBit(composition::HostPhase::Present),
    });
}

} // namespace

RAWFRAME_TEST(AFilmHasOnePictureAStepAndNoneThatLacksAnything) {
    if (opened() == nullptr) {
        return;
    }
    constexpr std::array<composition::RegistrarEntry, 2> kRegistrars = {
        composition::RegistrarEntry{"render", &render::registerParticipants, render::kScopes},
        composition::RegistrarEntry{"test", &registerFilmed, render::kScopes}};
    std::vector<composition::Problem> problems;
    const auto kPlan = composition::compose(
        composition::CompositionRequest{.registrars = kRegistrars,
                                        .shutdownBudget = execution::MonotonicDuration::fromSeconds(5)},
        problems);
    const std::filesystem::path kFolder = test::scratchDirectory("film") / "pictures";
    const auto kConfiguration = composition::Configuration::parse(
        "render.device = any\nrender.offscreen = true\nrender.width = 8\nrender.height = 8\nhost.step_rate = 60\n"
        "render.film_from = 1\nrender.film = " +
        kFolder.generic_string() + "\n");
    RAWFRAME_EXPECT(kPlan.has_value() && problems.empty() && kConfiguration.has_value());
    if (!kPlan.has_value() || !kConfiguration.has_value()) {
        return;
    }
    execution::Executor workers{{.kind = execution::ExecutorKind::BlockingIo, .workers = 1}};
    execution::ManualClock clock;
    execution::CancellationScope root{clock};
    composition::Composition composition{*kPlan,
                                         composition::HostServices{.clock = &clock,
                                                                   .scope = &root,
                                                                   .cpu = &test::cpuExecutor(),
                                                                   .blockingIo = &workers,
                                                                   .configuration = &*kConfiguration}};
    RAWFRAME_EXPECT(composition.start().has_value());
    for (std::uint64_t iteration = 1; iteration < 5000 && (Filmed::steps < 6 || composition.holdsTime()); ++iteration) {
        Filmed::step += composition.holdsTime() ? 0 : 1;
        const composition::HostFrame kFrame{.iteration = iteration, .now = {}};
        composition.runHostPhase(composition::HostPhase::PlatformPoll, kFrame);
        composition.runHostPhase(composition::HostPhase::Present, kFrame);
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    composition.stop();
    // The second step after the loading is the film's first picture, as told. None
    // has any red, which only those that lacked something had.
    std::vector<int> filmed;
    for (int at = 0; at < 8; ++at) {
        const auto kBytes =
            base::readWholeFile(kFolder / ("00000" + std::to_string(at) + ".tga"), std::size_t{1} << 30U);
        if (kBytes.has_value() && kBytes->size() == 18 + (kSide * kSide * 4)) {
            RAWFRAME_EXPECT((*kBytes)[20] == 0);
            filmed.push_back(((*kBytes)[19] != 0 ? 1 : 0) + ((*kBytes)[18] != 0 ? 2 : 0));
        }
    }
    RAWFRAME_EXPECT((filmed == std::vector<int>{2, 3, 0, 1, 2}));
}
#endif

// It waits for the device on a thread of its own, as the one before.
#if RAWFRAME_THREADS
namespace {

/// Draws in each iteration a part that always fails and that the picture can
/// be without, as `glow`, and counts how often it was tried and left out.
class Failing final : public composition::Participant, public render::FrameRecorder {
public:
    static inline int tried = 0;
    static inline int leftOut = 0;
    static inline bool stopped = false;

    result::Status load(composition::ParticipantContext& context) {
        RAWFRAME_TRY_ASSIGN(frames_, context.capability(render::kFrames));
        return {};
    }
    void runHostPhase(composition::HostPhase /*phase*/, const composition::HostFrame& /*frame*/) noexcept override {
        stopped = joined_ && frames_->device() == nullptr;
        if (!joined_ && frames_->device() != nullptr) {
            frames_->join(*this, 0);
            joined_ = true;
        } else if (joined_ && frames_->planned().has_value()) {
            frames_->ready(*this);
        }
    }
    void stop() noexcept override {
        if (joined_) {
            frames_->leave(*this);
        }
    }
    void plan(render::UploadBudget& /*uploads*/, std::uint32_t /*height*/) override {
    }
    result::Status declare(render::Frame& frame) override {
        ++(frame.without("glow") ? leftOut : tried);
        return {};
    }
    result::Status record(render::Frame& frame) override {
        if (frame.without("glow")) {
            return {};
        }
        return render::ofPart("glow",
                              result::fail(result::ErrorClass::Unavailable,
                                           render::kRenderDomain,
                                           render::code(render::RenderError::Device),
                                           "no glow"));
    }
    void ended(bool /*submitted*/) noexcept override {
    }

private:
    render::Frames* frames_ = nullptr;
    bool joined_ = false;
};

result::Result<composition::ParticipantOwner> makeFailing(composition::ParticipantContext& context) noexcept {
    auto made = std::make_unique<Failing>();
    RAWFRAME_TRY(made->load(context));
    return composition::ParticipantOwner{made.release()};
}

constexpr std::string_view kFailingNeeds[] = {render::kFrames.name};

void registerFailing(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "test.failing",
        .factory = &makeFailing,
        .scope = composition::LifetimeScope::World,
        .requiredCapabilities = kFailingNeeds,
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
        .hostPhases = composition::hostPhaseBit(composition::HostPhase::Present),
    });
}

} // namespace

RAWFRAME_TEST(APartThatFailsIsLeftOutWhereAGameMayGoOn) {
    if (opened() == nullptr) {
        return;
    }
    constexpr std::array<composition::RegistrarEntry, 2> kRegistrars = {
        composition::RegistrarEntry{"render", &render::registerParticipants, render::kScopes},
        composition::RegistrarEntry{"test", &registerFailing, render::kScopes}};
    std::vector<composition::Problem> problems;
    const auto kPlan = composition::compose(
        composition::CompositionRequest{.registrars = kRegistrars,
                                        .shutdownBudget = execution::MonotonicDuration::fromSeconds(5)},
        problems);
    RAWFRAME_EXPECT(kPlan.has_value() && problems.empty());
    // A tool's picture is whole or none: the first failure ends it.
    for (const bool kGoesOn : {false, true}) {
        const auto kConfiguration = composition::Configuration::parse(
            std::string{"render.device = any\nrender.offscreen = true\nrender.width = 8\nrender.height = 8\n"
                        "render.read_every = 0\nrender.submitting_beside = false\n"} +
            (kGoesOn ? "render.leave_out_parts = true\n" : ""));
        RAWFRAME_EXPECT(kConfiguration.has_value());
        if (!kPlan.has_value() || !kConfiguration.has_value()) {
            return;
        }
        Failing::tried = 0;
        Failing::leftOut = 0;
        Failing::stopped = false;
        execution::Executor workers{{.kind = execution::ExecutorKind::BlockingIo, .workers = 1}};
        execution::ManualClock clock;
        execution::CancellationScope root{clock};
        composition::Composition composition{*kPlan,
                                             composition::HostServices{.clock = &clock,
                                                                       .scope = &root,
                                                                       .cpu = &test::cpuExecutor(),
                                                                       .blockingIo = &workers,
                                                                       .configuration = &*kConfiguration}};
        RAWFRAME_EXPECT(composition.start().has_value());
        std::uint64_t iteration = 0;
        const auto kRunUntil = [&](const auto& done) {
            for (const std::uint64_t kLast = iteration + 5000; ++iteration < kLast && !done();) {
                const composition::HostFrame kFrame{.iteration = iteration, .now = clock.now()};
                composition.runHostPhase(composition::HostPhase::PlatformPoll, kFrame);
                composition.runHostPhase(composition::HostPhase::Present, kFrame);
                std::this_thread::sleep_for(std::chrono::milliseconds{1});
            }
        };
        // Tried once each minute, three times in all.
        for (int minute = 1; minute <= (kGoesOn ? 5 : 1); ++minute) {
            const int kBefore = Failing::leftOut;
            kRunUntil([&] {
                return Failing::stopped || Failing::leftOut >= kBefore + 3;
            });
            RAWFRAME_EXPECT(Failing::stopped == !kGoesOn && Failing::tried == std::min(minute, 3) &&
                            Failing::leftOut == (kGoesOn ? kBefore + 3 : 0));
            clock.advance(execution::MonotonicDuration::fromSeconds(61));
        }
        composition.stop();
    }
}
#endif

namespace {

/// Writes a word into a buffer of the frame and asks for it.
class Telling final : public render::FrameRecorder {
public:
    explicit Telling(std::uint32_t word) : word_(word) {
    }

    std::shared_ptr<std::optional<std::uint32_t>> into = std::make_shared<std::optional<std::uint32_t>>();

    void plan(render::UploadBudget& uploads, std::uint32_t /*height*/) override {
        uploads.needs(render::bufferUploadBytes(sizeof(word_)));
    }

    result::Status declare(render::Frame& frame) override {
        mrhiDevice* const kNative = frame.device->native();
        mrhiBufferDef buffer = mrhiDefaultBufferDef();
        buffer.size = sizeof(word_);
        RAWFRAME_EXPECT(mrhiDeclareBuffer(kNative, &buffer, &buffer_) == mrhi_success);
        const mrhiAccess kWritten{.resource = buffer_, .kind = mrhi_accessCopyDestination, .range = {}};
        mrhiPassDef def = mrhiDefaultPassDef();
        def.accesses = &kWritten;
        def.accessCount = 1;
        RAWFRAME_EXPECT(mrhiAddPass(kNative, &def, &pass_) == mrhi_success);
        frame.told.push_back({.buffer = render::requestKey(buffer_.index1, buffer_.generation), .into = into});
        return {};
    }

    result::Status record(render::Frame& frame) override {
        mrhiDevice* const kNative = frame.device->native();
        RAWFRAME_EXPECT(mrhiPass_Begin(kNative, pass_) == mrhi_success &&
                        mrhiPass_WriteBuffer(kNative, pass_, buffer_, 0, &word_, sizeof(word_)) == mrhi_success &&
                        mrhiPass_End(kNative, pass_) == mrhi_success);
        return {};
    }

    void ended(bool /*submitted*/) noexcept override {
    }

private:
    std::uint32_t word_;
    mrhiResourceId buffer_{};
    mrhiPassId pass_{};
};

} // namespace

RAWFRAME_TEST(ACaptureThatNothingIsReadBackForIsRefused) {
    constexpr std::array<composition::RegistrarEntry, 1> kRegistrars = {
        composition::RegistrarEntry{"render", &render::registerParticipants, render::kScopes}};
    std::vector<composition::Problem> problems;
    const auto kPlan = composition::compose(
        composition::CompositionRequest{.registrars = kRegistrars,
                                        .shutdownBudget = execution::MonotonicDuration::fromSeconds(5)},
        problems);
    const auto kConfiguration = composition::Configuration::parse(
        "render.device = any\nrender.offscreen = true\nrender.capture = none.tga\nrender.read_every = 0\n");
    RAWFRAME_EXPECT(kPlan.has_value() && problems.empty() && kConfiguration.has_value());
    if (!kPlan.has_value() || !kConfiguration.has_value()) {
        return;
    }
    execution::Executor workers{{.kind = execution::ExecutorKind::BlockingIo, .workers = 1}};
    execution::ManualClock clock;
    execution::CancellationScope root{clock};
    composition::Composition composition{*kPlan,
                                         composition::HostServices{.clock = &clock,
                                                                   .scope = &root,
                                                                   .cpu = &test::cpuExecutor(),
                                                                   .blockingIo = &workers,
                                                                   .configuration = &*kConfiguration}};
    const result::Status kStarted = composition.start();
    RAWFRAME_EXPECT(!kStarted.has_value() &&
                    kStarted.error().code() == code(composition::CompositionError::BadConfiguration));
    composition.stop();
}

RAWFRAME_TEST(AFrameTellsAWordThoughItsRecorderIsGone) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto framer = render::Framer::create(*kDevice, 2);
    RAWFRAME_EXPECT(framer.has_value());
    if (!framer.has_value()) {
        return;
    }
    // More frames than the device keeps readbacks: one left untaken would
    // refuse all after them.
    for (std::uint32_t at = 1; at <= 70; ++at) {
        auto telling = std::make_unique<Telling>(at);
        const auto kInto = telling->into;
        const std::array<render::FrameRecorder*, 1> kRecorders = {telling.get()};
        RAWFRAME_EXPECT((*framer)->make(kRecorders, {.width = kSide, .height = kSide}).value_or(false) &&
                        !kInto->has_value());
        telling.reset();
        RAWFRAME_EXPECT((*framer)->finish(test::kFrameWait).has_value() && *kInto == at);
    }
    // A picture that takes nearly all that readbacks have, behind a smaller one: it
    // is read back all the same, once the words before it are taken, and its own
    // frame tells none.
    Telling small{7};
    Telling large{8};
    const std::array<render::FrameRecorder*, 1> kSmaller = {&small};
    const std::array<render::FrameRecorder*, 1> kLarger = {&large};
    RAWFRAME_EXPECT((*framer)->make(kSmaller, {.width = 1280, .height = 720, .readBack = true}).value_or(false));
    // No frame for as long as the one before runs; whether it does is the
    // device's.
    auto made = (*framer)->make(kLarger, {.width = 2560, .height = 1440, .readBack = true});
    if (made.has_value() && !*made) {
        RAWFRAME_EXPECT((*framer)->finish(test::kFrameWait).has_value());
        made = (*framer)->make(kLarger, {.width = 2560, .height = 1440, .readBack = true});
    }
    RAWFRAME_EXPECT(made.value_or(false) && small.into->has_value() && **small.into == 7);
    RAWFRAME_EXPECT((*framer)->finish(test::kFrameWait).has_value() && !large.into->has_value());
    const auto kFirst = (*framer)->picture();
    const auto kSecond = (*framer)->picture();
    RAWFRAME_EXPECT(kFirst.has_value() && kFirst->width == 1280 && kSecond.has_value() && kSecond->width == 2560);
}

RAWFRAME_TEST(AFrameTimesItsPassesWhereAsked) {
    // A frame not asked times nothing; asked, on a device that writes
    // timestamps, each pass a recorder names is timed by the GPU once the
    // frame is done, in its order.
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(framer.has_value());
    if (!framer.has_value()) {
        return;
    }
    std::vector<std::string> log;
    Filling red{{1, 0, 0, 1}, log, "red"};
    Filling green{{0, 1, 0, 1}, log, "green"};
    const std::array<render::FrameRecorder*, 2> kBoth = {&red, &green};
    const auto kMade = [&](bool timed) {
        RAWFRAME_EXPECT((*framer)->make(kBoth, {.width = kSide, .height = kSide, .timed = timed}).value_or(false));
        RAWFRAME_EXPECT((*framer)->finish(test::kFrameWait).has_value() && (*framer)->done().value_or(false));
    };
    kMade(false);
    RAWFRAME_EXPECT((*framer)->passTimes().empty());
    kMade(true);
    if (!kDevice->adapter().has_value() || !kDevice->adapter()->timestamps) {
        RAWFRAME_EXPECT((*framer)->passTimes().empty());
        return;
    }
    const std::span<const render::PassTime> kTimes = (*framer)->passTimes();
    RAWFRAME_EXPECT(kTimes.size() == 2 && kTimes[0].pass == "red" && kTimes[1].pass == "green");
}

RAWFRAME_TEST(ASharedTextureDescriptionCrossesAsBytesWhole) {
    render::SharedTexture described{.driver = 2,
                                    .format = 9,
                                    .width = 1280,
                                    .height = 720,
                                    .usage = 0x47,
                                    .bytes = 3'686'400,
                                    .memory = 0x1234,
                                    .timeline = 0x5678,
                                    .turn = 2,
                                    .id = 0xfeedfacecafebeefULL};
    described.adapter[0] = 0xab;
    described.adapter[31] = 0xcd;
    const std::vector<std::byte> kBytes = render::bytesOf(described);
    RAWFRAME_EXPECT(kBytes.size() == 100 && render::sharedOf(kBytes) == described);
    RAWFRAME_EXPECT(!render::sharedOf(std::span{kBytes}.first(99)).has_value());
    std::vector<std::byte> longer = kBytes;
    longer.push_back(std::byte{0});
    RAWFRAME_EXPECT(!render::sharedOf(longer).has_value());
    std::vector<std::byte> marked = kBytes;
    marked[5] = std::byte{'2'};
    RAWFRAME_EXPECT(!render::sharedOf(marked).has_value());
}

// A texture shared between two devices, as a played game's picture is with
// Studio's: the maker's frame places its picture into it and hands it over,
// the taker, in its turn, reads it as drawn and hands it back, and a frame
// of either side in the other's turn leaves it, waiting on nothing. Runs
// where the adapter shares textures (Direct3D 12 and most desktop Vulkan
// drivers, not lavapipe).
RAWFRAME_TEST(ASharedTextureCarriesAFrameToAnotherDeviceInTurns) {
    const auto kMaker = opened();
    const auto kTaker = opened();
    if (kMaker == nullptr || kTaker == nullptr) {
        return;
    }
    if (!kMaker->adapter()->sharedTextures) {
        RAWFRAME_EXPECT(!kMaker->share(kSide, kSide).has_value());
        std::puts("skip: the adapter shares no textures");
        return;
    }
    const auto kMade = kMaker->share(kSide, kSide);
    RAWFRAME_EXPECT(kMade.has_value() && kMaker->shared(*kMade) && kMaker->sharedReady(*kMade));
    if (!kMade.has_value()) {
        return;
    }
    const auto kDescribed = kMaker->describe(*kMade);
    RAWFRAME_EXPECT(kDescribed.has_value());
    if (!kDescribed.has_value()) {
        return;
    }
    // Between processes it would cross as bytes, its handles moved apart.
    const std::optional<render::SharedTexture> kCrossed = render::sharedOf(render::bytesOf(*kDescribed));
    const auto kTaken = kTaker->openShared(*kCrossed);
    render::closeHandles(*kDescribed);
    RAWFRAME_EXPECT(kTaken.has_value());
    if (!kTaken.has_value()) {
        return;
    }
    // The maker's turn first; an export opens once.
    RAWFRAME_EXPECT(!kTaker->sharedReady(*kTaken) && !kTaker->openShared(*kCrossed).has_value());

    auto maker = render::Framer::create(*kMaker);
    auto taker = render::Framer::create(*kTaker);
    RAWFRAME_EXPECT(maker.has_value() && taker.has_value());
    if (!maker.has_value() || !taker.has_value()) {
        return;
    }
    std::vector<std::string> log;
    Filling red{{1, 0, 0, 1}, log, "red"};
    const std::array<render::FrameRecorder*, 1> kRed{&red};
    const render::FrameTarget kInto{.width = kSide, .height = kSide, .images = {*kMade}};
    // Frames until one places the picture, its pipeline made.
    for (int frame = 0; frame < 200 && (*maker)->statistics().imagesPlaced == 0; ++frame) {
        RAWFRAME_EXPECT((*maker)->make(kRed, kInto).value_or(false));
        RAWFRAME_EXPECT((*maker)->finish(test::kFrameWait).has_value());
    }
    RAWFRAME_EXPECT((*maker)->statistics().imagesPlaced == 1);
    // Handed over: the taker's turn, and a maker's frame leaves it.
    RAWFRAME_EXPECT(!kMaker->sharedReady(*kMade) && kTaker->sharedReady(*kTaken));
    RAWFRAME_EXPECT((*maker)->make(kRed, kInto).value_or(false));
    RAWFRAME_EXPECT((*maker)->finish(test::kFrameWait).has_value() && (*maker)->statistics().imagesPlaced == 1);

    Taking taking{*kTaken};
    const std::array<render::FrameRecorder*, 1> kTaking{&taking};
    RAWFRAME_EXPECT((*taker)->make(kTaking, {.width = kSide, .height = kSide, .readBack = true}).value_or(false));
    RAWFRAME_EXPECT((*taker)->finish(test::kFrameWait).has_value());
    const std::optional<std::vector<std::byte>> kPixels = (*taker)->pixels();
    RAWFRAME_EXPECT(kPixels.has_value() && first(*kPixels) == (std::array<int, 4>{255, 0, 0, 255}));
    // Handed back: the maker's again.
    RAWFRAME_EXPECT(kMaker->sharedReady(*kMade) && !kTaker->sharedReady(*kTaken));
    kTaker->abandon(*kTaken);
    kMaker->abandon(*kMade);
    RAWFRAME_EXPECT(!kMaker->shared(*kMade));
}

#if RAWFRAME_FILE_SYSTEM
namespace {

/// A handle of this process's own taken again as a new one, as Studio
/// takes the client's.
result::Result<std::uint64_t> takenHere(std::uint64_t handle) {
#if defined(_WIN32)
    HANDLE mine = nullptr;
    if (::DuplicateHandle(::GetCurrentProcess(),
                          reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(handle)),
                          ::GetCurrentProcess(),
                          &mine,
                          0,
                          FALSE,
                          DUPLICATE_SAME_ACCESS) == FALSE) {
        return std::unexpected<result::Error>{result::fail(result::ErrorClass::Unavailable,
                                                           render::kRenderDomain,
                                                           render::code(render::RenderError::Device),
                                                           "not taken")
                                                  .error()};
    }
    return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(mine));
#elif defined(__APPLE__)
    // A mach port: another send right to it, under the same name, which
    // `closeHandles` gives up one at a time.
    if (::mach_port_mod_refs(::mach_task_self(), static_cast<mach_port_t>(handle), MACH_PORT_RIGHT_SEND, 1) !=
        KERN_SUCCESS) {
        return std::unexpected<result::Error>{result::fail(result::ErrorClass::Unavailable,
                                                           render::kRenderDomain,
                                                           render::code(render::RenderError::Device),
                                                           "not taken")
                                                  .error()};
    }
    return handle;
#else
    const int kMine = ::dup(static_cast<int>(handle));
    if (kMine < 0) {
        return std::unexpected<result::Error>{result::fail(result::ErrorClass::Unavailable,
                                                           render::kRenderDomain,
                                                           render::code(render::RenderError::Device),
                                                           "not taken")
                                                  .error()};
    }
    return static_cast<std::uint64_t>(kMine);
#endif
}

} // namespace

// The editor's side of a client's shared pictures: a generation described
// in its file opened from handles taken, noted as taken, the newest picture
// given shown and the one before given back; and a generation whose
// handles cannot be taken, or that open as something else, refused for
// good, never opened from the numbers the client wrote.
RAWFRAME_TEST(AnEditorShowsTheNewestSharedPictureAndGivesTheOtherBack) {
    const auto kClient = opened();
    const auto kEditor = opened();
    if (kClient == nullptr || kEditor == nullptr) {
        return;
    }
    if (!kClient->adapter()->sharedTextures) {
        std::puts("skip: the adapter shares no textures");
        return;
    }
    const std::filesystem::path kDirectory = test::scratchDirectory("shared_pictures");
    std::filesystem::create_directories(kDirectory);
    const std::filesystem::path kFile = kDirectory / "shared";
    std::error_code ignored;
    std::filesystem::remove(kDirectory / "shared.taken", ignored);
    // The client's two textures, described in the file.
    std::array<std::uint64_t, 2> ring{};
    render::SharedPictures pictures{.generation = 1};
    for (std::uint64_t& each : ring) {
        each = kClient->share(kSide, kSide).value_or(0);
        const auto kDescribed = kClient->describe(each);
        RAWFRAME_EXPECT(kDescribed.has_value());
        if (!kDescribed.has_value()) {
            return;
        }
        pictures.textures.push_back(*kDescribed);
    }
    const std::vector<std::byte> kBytes = render::bytesOf(pictures);
    RAWFRAME_EXPECT(base::replaceFile(kFile, kBytes));

    // A take that refuses, as one of a handle the client does not hold: the
    // generation is refused, nothing opened, nothing noted, and not tried
    // again.
    int takes = 0;
    {
        render::SharedPicturesReader refusing{
            kFile, *kEditor, [&takes](std::uint64_t) -> result::Result<std::uint64_t> {
                ++takes;
                return std::unexpected<result::Error>{result::fail(result::ErrorClass::Unavailable,
                                                                   render::kRenderDomain,
                                                                   render::code(render::RenderError::Device),
                                                                   "held by no one")
                                                          .error()};
            }};
        refusing.follow();
        RAWFRAME_EXPECT(refusing.generation() == 0 && !refusing.refused().empty() && takes == 1);
        RAWFRAME_EXPECT(!std::filesystem::exists(kDirectory / "shared.taken"));
        for (int again = 0; again < 120; ++again) {
            refusing.follow();
        }
        RAWFRAME_EXPECT(takes == 1 && !refusing.shown().has_value());
    }
#if defined(_WIN32)
    // A take that gives a handle of another kind, an event's: opened from
    // what the take gave, it is refused there.
    {
        render::SharedPicturesReader other{kFile, *kEditor, [](std::uint64_t) -> result::Result<std::uint64_t> {
                                               return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(
                                                   ::CreateEventW(nullptr, TRUE, FALSE, nullptr)));
                                           }};
        other.follow();
        RAWFRAME_EXPECT(other.generation() == 0 && !other.refused().empty());
        RAWFRAME_EXPECT(!std::filesystem::exists(kDirectory / "shared.taken"));
    }
#endif

    render::SharedPicturesReader reader{kFile, *kEditor, &takenHere};
    reader.follow();
    RAWFRAME_EXPECT(reader.generation() == 1 && reader.refused().empty() && !reader.shown().has_value());
    const std::optional<std::string> kNote = base::readWholeFile(kDirectory / "shared.taken", std::size_t{1} << 30U);
    RAWFRAME_EXPECT(kNote.has_value() && render::takenOf(std::as_bytes(std::span{kNote->data(), kNote->size()})) == 1U);
    for (const render::SharedTexture& kEach : pictures.textures) {
        render::closeHandles(kEach);
    }

    auto client = render::Framer::create(*kClient);
    auto editor = render::Framer::create(*kEditor);
    RAWFRAME_EXPECT(client.has_value() && editor.has_value());
    if (!client.has_value() || !editor.has_value()) {
        return;
    }
    std::vector<std::string> log;
    // The client places a picture into the texture in its turn, waiting
    // for its pipeline the first frames.
    const auto kPlace = [&](std::array<float, 4> color) {
        Filling filling{color, log, "client"};
        const std::array<render::FrameRecorder*, 1> kOne{&filling};
        const std::uint64_t kBefore = (*client)->statistics().imagesPlaced;
        for (int frame = 0; frame < 200 && (*client)->statistics().imagesPlaced == kBefore; ++frame) {
            const std::uint64_t kInto = kClient->sharedReady(ring[0]) ? ring[0] : ring[1];
            RAWFRAME_EXPECT(
                (*client)->make(kOne, {.width = kSide, .height = kSide, .images = {kInto}}).value_or(false));
            RAWFRAME_EXPECT((*client)->finish(test::kFrameWait).has_value());
        }
    };
    // What the editor's frame shows, copied from the texture shown.
    const auto kShown = [&]() {
        reader.follow();
        const std::optional<render::SharedPicturesReader::Shown> kNow = reader.shown();
        RAWFRAME_EXPECT(kNow.has_value() && kNow->width == kSide && kNow->height == kSide);
        if (!kNow.has_value()) {
            return std::array<int, 4>{};
        }
        Taking taking{kNow->texture, false};
        const std::array<render::FrameRecorder*, 1> kOne{&taking};
        RAWFRAME_EXPECT((*editor)->make(kOne, {.width = kSide, .height = kSide, .readBack = true}).value_or(false));
        RAWFRAME_EXPECT((*editor)->finish(test::kFrameWait).has_value());
        const std::optional<std::vector<std::byte>> kPixels = (*editor)->pixels();
        return kPixels.has_value() ? first(*kPixels) : std::array<int, 4>{};
    };
    kPlace({1, 0, 0, 1});
    RAWFRAME_EXPECT(kShown() == (std::array<int, 4>{255, 0, 0, 255}));
    // The editor holds the red one; the client draws green into the other.
    RAWFRAME_EXPECT(kClient->sharedReady(ring[0]) != kClient->sharedReady(ring[1]));
    kPlace({0, 1, 0, 1});
    RAWFRAME_EXPECT(kShown() == (std::array<int, 4>{0, 255, 0, 255}) && reader.given() == 2);
    // The red one was given back by that frame: the client may draw again.
    RAWFRAME_EXPECT(kClient->sharedReady(ring[0]) != kClient->sharedReady(ring[1]));
    kPlace({0, 0, 1, 1});
    RAWFRAME_EXPECT(kShown() == (std::array<int, 4>{0, 0, 255, 255}) && reader.given() == 3);
    // Nothing newer: the one shown stays, and nothing more is given.
    RAWFRAME_EXPECT(kShown() == (std::array<int, 4>{0, 0, 255, 255}) && reader.given() == 3);
}
#endif
