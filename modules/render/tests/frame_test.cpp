// The frames `render` owns on lavapipe: a frame nothing drew in is
// black; recorders declare in their order, the first to draw into the
// picture clearing it and the next keeping what it drew; and a recorder's
// refusal drops the frame, every recorder told, the next frame whole.
// Skips where no adapter answers, unless RAWFRAME_REQUIRE_GPU is set.

#include "rawframe/render/device.h"
#include "rawframe/render/errors.h"
#include "rawframe/render/frame.h"
#include "rawframe/render/timing.h"
#include "rawframe/test/test.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <maul-rhi/encoder.h>
#include <maul-rhi/frame.h>
#include <memory>
#include <span>
#include <string>
#include <vector>

using namespace rawframe;

namespace {

bool required() {
    const char* value = std::getenv("RAWFRAME_REQUIRE_GPU");
    return value != nullptr && value[0] != '\0';
}

std::unique_ptr<render::Device> opened(const render::DeviceSettings& settings = {.adapters = render::Adapters::Any}) {
    auto device = render::Device::request(settings);
    if (!device.has_value()) {
        return nullptr;
    }
    for (int poll = 0; poll < 1000; ++poll) {
        const auto kOpen = (*device)->open();
        if (!kOpen.has_value()) {
            RAWFRAME_EXPECT(!required());
            std::puts("skip: no adapter");
            return nullptr;
        }
        if (*kOpen) {
            return std::move(*device);
        }
    }
    return nullptr;
}

constexpr std::uint32_t kSide = 8;

/// Fills the picture with `color` in a pass of its own, or refuses.
class Filling final : public render::FrameRecorder {
public:
    Filling(std::array<float, 4> color, std::vector<std::string>& log, std::string name)
        : color_(color), log_(log), name_(std::move(name)) {
    }

    bool refuse = false;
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
        def.colorTargets[0].clear =
            mrhiColor{.red = color_[0], .green = color_[1], .blue = color_[2], .alpha = color_[3]};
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
    std::array<float, 4> color_;
    std::vector<std::string>& log_;
    std::string name_;
    mrhiPassId pass_{};
};

/// Copies a shared texture opened here into the picture, then hands it back.
class Taking final : public render::FrameRecorder {
public:
    explicit Taking(std::uint64_t texture) : texture_(texture) {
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
        if (mrhiAddPass(native, &def, &pass_) != mrhi_success || mrhiResource_HandOver(native, from_) != mrhi_success) {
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
    const auto kMade = [&](std::span<render::FrameRecorder* const> recorders) {
        RAWFRAME_EXPECT((*framer)->finish(5'000'000'000).has_value());
        auto made = (*framer)->make(recorders, {.width = kSide, .height = kSide, .readBack = true});
        RAWFRAME_EXPECT((*framer)->finish(5'000'000'000).has_value());
        return made;
    };
    // Nothing drew: black.
    RAWFRAME_EXPECT(kMade({}).value_or(false));
    const auto kBlack = (*framer)->pixels();
    RAWFRAME_EXPECT(kBlack.has_value() && first(*kBlack) == (std::array<int, 4>{0, 0, 0, 255}));

    // Red, then green: declared and recorded in order; the first clears.
    std::vector<std::string> log;
    Filling red{{1, 0, 0, 1}, log, "red"};
    Filling green{{0, 1, 0, 1}, log, "green"};
    const std::array<render::FrameRecorder*, 2> kBoth = {&red, &green};
    RAWFRAME_EXPECT(kMade(kBoth).value_or(false));
    RAWFRAME_EXPECT(red.cleared && !green.cleared);
    RAWFRAME_EXPECT(
        log ==
        (std::vector<std::string>{
            "red declares", "green declares", "red records", "green records", "red submitted", "green submitted"}));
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
    RAWFRAME_EXPECT((*framer)->finish(5'000'000'000).has_value());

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
    // The next frame within the limit is whole, and names nothing.
    RAWFRAME_EXPECT((*framer)->make(std::span{recorders}.first(3), kTarget).value_or(false));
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
        RAWFRAME_EXPECT((*framer)->finish(5'000'000'000).has_value() && (*framer)->done().value_or(false));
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
        RAWFRAME_EXPECT((*maker)->finish(5'000'000'000).has_value());
    }
    RAWFRAME_EXPECT((*maker)->statistics().imagesPlaced == 1);
    // Handed over: the taker's turn, and a maker's frame leaves it.
    RAWFRAME_EXPECT(!kMaker->sharedReady(*kMade) && kTaker->sharedReady(*kTaken));
    RAWFRAME_EXPECT((*maker)->make(kRed, kInto).value_or(false));
    RAWFRAME_EXPECT((*maker)->finish(5'000'000'000).has_value() && (*maker)->statistics().imagesPlaced == 1);

    Taking taking{*kTaken};
    const std::array<render::FrameRecorder*, 1> kTaking{&taking};
    RAWFRAME_EXPECT((*taker)->make(kTaking, {.width = kSide, .height = kSide, .readBack = true}).value_or(false));
    RAWFRAME_EXPECT((*taker)->finish(5'000'000'000).has_value());
    const std::optional<std::vector<std::byte>> kPixels = (*taker)->pixels();
    RAWFRAME_EXPECT(kPixels.has_value() && first(*kPixels) == (std::array<int, 4>{255, 0, 0, 255}));
    // Handed back: the maker's again.
    RAWFRAME_EXPECT(kMaker->sharedReady(*kMade) && !kTaker->sharedReady(*kTaken));
    kTaker->abandon(*kTaken);
    kMaker->abandon(*kMade);
    RAWFRAME_EXPECT(!kMaker->shared(*kMade));
}
