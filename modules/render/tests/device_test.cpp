// The one device: opened on the first adapter that answers, a
// software rasterizer allowed, and shown to work by clearing a target and
// reading it back. A machine with no adapter skips, unless
// RAWFRAME_REQUIRE_GPU is set, as the check sets it where lavapipe is, and
// makes lavapipe the only driver the Vulkan loader sees. A runtime that
// makes the Vulkan objects, as an OpenXR runtime does, has the device opened
// on its own adapter.

#include "../src/present.h"
#include "../src/unavailable.h"
#include "rawframe/render/device.h"
#include "rawframe/render/errors.h"
#include "rawframe/test/device.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <maul-rhi/device.h>
#include <maul-rhi/encoder.h>
#include <maul-rhi/frame.h>
#include <maul-rhi/surface.h>
#include <maul-rhi/test.h>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vulkan/vulkan_core.h>

using namespace rawframe;

namespace {

bool required() {
    const char* value = std::getenv("RAWFRAME_REQUIRE_GPU");
    return value != nullptr && value[0] != '\0';
}

/// Whether a Vulkan adapter is required: a device is, and the run names
/// the Vulkan driver, as the check names lavapipe. Elsewhere the device
/// required may be the platform's own (Metal, Direct3D 12), with no Vulkan
/// driver to answer.
bool vulkanRequired() {
    const char* drivers = std::getenv("VK_DRIVER_FILES");
    return required() && drivers != nullptr && drivers[0] != '\0';
}

using test::opened;

/// A runtime that makes the Vulkan objects on the first device the
/// loader lists, as an OpenXR runtime does on the one it presents from, or
/// that names a device the loader never listed.
class Runtime final : public render::VulkanMaker {
public:
    explicit Runtime(bool listed) : listed_(listed) {
    }

    result::Result<void*> instance(const void* createInfo, void* getInstanceProcAddr) override {
        entry_ = reinterpret_cast<PFN_vkGetInstanceProcAddr>(getInstanceProcAddr);
        const auto kCreate = reinterpret_cast<PFN_vkCreateInstance>(entry_(VK_NULL_HANDLE, "vkCreateInstance"));
        VkInstance made = VK_NULL_HANDLE;
        if (kCreate == nullptr ||
            kCreate(static_cast<const VkInstanceCreateInfo*>(createInfo), nullptr, &made) != VK_SUCCESS) {
            return refused("the runtime's instance");
        }
        instance_ = made;
        return static_cast<void*>(made);
    }

    result::Result<void*> physicalDevice(void* instance) override {
        if (!listed_) {
            return static_cast<void*>(&unlisted_);
        }
        const auto kList = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(
            entry_(static_cast<VkInstance>(instance), "vkEnumeratePhysicalDevices"));
        std::uint32_t count = 1;
        VkPhysicalDevice first = VK_NULL_HANDLE;
        if (kList == nullptr || kList(static_cast<VkInstance>(instance), &count, &first) < VK_SUCCESS || count == 0) {
            return refused("the runtime's device");
        }
        chosen = first;
        return static_cast<void*>(first);
    }

    result::Result<void*> device(void* physicalDevice, const void* createInfo, void*) override {
        const auto kCreate = reinterpret_cast<PFN_vkCreateDevice>(entry_(instance_, "vkCreateDevice"));
        VkDevice made = VK_NULL_HANDLE;
        if (kCreate == nullptr || kCreate(static_cast<VkPhysicalDevice>(physicalDevice),
                                          static_cast<const VkDeviceCreateInfo*>(createInfo),
                                          nullptr,
                                          &made) != VK_SUCCESS) {
            return refused("the runtime's device");
        }
        return static_cast<void*>(made);
    }

    VkPhysicalDevice chosen = VK_NULL_HANDLE;

private:
    static std::unexpected<result::Error> refused(std::string_view what) {
        return result::fail(
            result::ErrorClass::Unavailable, render::kRenderDomain, render::code(render::RenderError::NoAdapter), what);
    }

    bool listed_;
    int unlisted_ = 0;
    PFN_vkGetInstanceProcAddr entry_ = nullptr;
    VkInstance instance_ = VK_NULL_HANDLE;
};

/// Opens `device` to the end: true when ready, false when it failed with
/// `NoAdapter`.
std::optional<bool> openToTheEnd(render::Device& device) {
    for (int poll = 0; poll < 1000; ++poll) {
        const auto kOpen = device.open();
        if (!kOpen.has_value()) {
            if (kOpen.error().domain() == render::kRenderDomain &&
                kOpen.error().code() == render::code(render::RenderError::NoAdapter)) {
                return false;
            }
            return std::nullopt;
        }
        if (*kOpen) {
            return true;
        }
    }
    return std::nullopt;
}

} // namespace

RAWFRAME_TEST(ADeviceClearsATargetAndReadsItBack) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    RAWFRAME_EXPECT(kDevice->adapter().has_value() && !kDevice->adapter()->name.empty());
    // Asked again, a ready device stays ready.
    const auto kAgain = kDevice->open();
    RAWFRAME_EXPECT(kAgain.has_value() && *kAgain);
    mrhiDevice* device = kDevice->native();
    RAWFRAME_EXPECT(device != nullptr);
    // Room asked for ahead is there, where the driver shares memory out itself.
    constexpr std::uint64_t kAhead = 48ULL << 20U;
    kDevice->reserve(kAhead);
    const std::uint64_t kHeld = kDevice->memory().textureBlockBytes;
    RAWFRAME_EXPECT(kHeld >= kAhead || (kHeld == 0 && !kDevice->vulkan().has_value()));

    constexpr std::uint32_t kSide = 8;
    const mrhiFrameDef kFrame = mrhiDefaultFrameDef();
    RAWFRAME_EXPECT(mrhiDevice_BeginFrame(device, &kFrame) == mrhi_success);
    mrhiTextureDef targetDef = mrhiDefaultTextureDef();
    targetDef.format = mrhi_formatRgba8Unorm;
    targetDef.width = kSide;
    targetDef.height = kSide;
    mrhiResourceId target{};
    RAWFRAME_EXPECT(mrhiDeclareTexture(device, &targetDef, &target) == mrhi_success);
    mrhiPassDef clearDef = mrhiDefaultPassDef();
    clearDef.colorTargets[0].resource = target;
    clearDef.colorTargets[0].load = mrhi_loadClear;
    clearDef.colorTargets[0].store = mrhi_storeKeep;
    clearDef.colorTargets[0].clear = mrhiColor{.red = 0.25F, .green = 0.5F, .blue = 1.0F, .alpha = 1.0F};
    clearDef.colorTargetCount = 1;
    mrhiPassId clearing{};
    RAWFRAME_EXPECT(mrhiAddPass(device, &clearDef, &clearing) == mrhi_success);
    const mrhiAccess kRead{.resource = target,
                           .kind = mrhi_accessCopySource,
                           .range = {.baseMip = 0, .mipCount = 1, .baseLayer = 0, .layerCount = 1, .aspect = {}}};
    mrhiPassDef readDef = mrhiDefaultPassDef();
    readDef.passClass = mrhi_passTransfer;
    readDef.accesses = &kRead;
    readDef.accessCount = 1;
    readDef.neverCull = true;
    mrhiPassId reading{};
    RAWFRAME_EXPECT(mrhiAddPass(device, &readDef, &reading) == mrhi_success);
    RAWFRAME_EXPECT(mrhiDevice_CompileFrame(device) == mrhi_success);
    RAWFRAME_EXPECT(mrhiPass_Begin(device, clearing) == mrhi_success && mrhiPass_End(device, clearing) == mrhi_success);
    mrhiTextureCopy source{};
    source.resource = target;
    const mrhiExtent3d kExtent{.width = kSide, .height = kSide, .depthOrLayers = 1};
    mrhiRequestId pixels{};
    RAWFRAME_EXPECT(mrhiPass_Begin(device, reading) == mrhi_success &&
                    mrhiPass_ReadTexture(device, reading, &source, &kExtent, &pixels) == mrhi_success &&
                    mrhiPass_End(device, reading) == mrhi_success);
    mrhiRequestId token{};
    RAWFRAME_EXPECT(mrhiDevice_SubmitFrame(device, &token) == mrhi_success);
    RAWFRAME_EXPECT(mrhiRequest_WaitFrame(device, token, 10'000'000'000ULL) == mrhi_success);
    // The readback is answered through the device's queue, taken by the
    // one that asked; the frame's own answer waits for its asker.
    kDevice->pump();
    const auto kAnswer = kDevice->answer(render::requestKey(pixels.index1, pixels.generation));
    RAWFRAME_EXPECT(kAnswer.has_value() && kAnswer->has_value());
    RAWFRAME_EXPECT(!kDevice->answer(render::requestKey(pixels.index1, pixels.generation)).has_value());
    const auto kDone = kDevice->answer(render::requestKey(token.index1, token.generation));
    RAWFRAME_EXPECT(kDone.has_value() && kDone->has_value() && !kDevice->lost());
    std::array<std::uint8_t, std::size_t{kSide} * kSide * 4> image{};
    std::size_t taken = 0;
    RAWFRAME_EXPECT(mrhiRequest_TakeReadback(device, pixels, image.data(), image.size(), &taken) == mrhi_success &&
                    taken == image.size());
    // A quarter, a half, and all of blue, opaque: 64, 128, 255, 255, give
    // or take the rounding of a quarter.
    bool cleared = true;
    for (std::size_t at = 0; at < image.size(); at += 4) {
        cleared = cleared && (image[at] == 63 || image[at] == 64) && (image[at + 1] == 127 || image[at + 1] == 128) &&
                  image[at + 2] == 255 && image[at + 3] == 255;
    }
    RAWFRAME_EXPECT(cleared);
}

// A device's pipeline cache, handed to the next device, is taken; one
// damaged is refused and the device opens all the same; none is owed
// before the device is ready.
RAWFRAME_TEST(ADriversPipelineCacheIsKeptForTheNextDevice) {
    auto asked = render::Device::request({.adapters = render::Adapters::Any});
    RAWFRAME_EXPECT(asked.has_value() && !(*asked)->pipelineCache().has_value() &&
                    (*asked)->pipelineCacheOutcome() == render::PipelineCacheOutcome::None);
    std::vector<std::byte> cache;
    bool vulkan = false;
    {
        auto first = opened();
        if (first == nullptr) {
            return;
        }
        vulkan = first->vulkan().has_value();
        RAWFRAME_EXPECT(first->pipelineCacheOutcome() == render::PipelineCacheOutcome::None);
        auto kept = first->pipelineCache();
        RAWFRAME_EXPECT(kept.has_value());
        if (!kept.has_value()) {
            return;
        }
        cache = std::move(*kept);
    }
    // Maul RHI's envelope, then the driver's own where it keeps one: a
    // Vulkan driver does; Direct3D 12 and Metal keep none yet, so their
    // cache is the envelope alone, still taken and still checked.
    RAWFRAME_EXPECT(cache.size() >= 64);
    RAWFRAME_EXPECT(!vulkan || cache.size() > 64);
    auto second = opened({.adapters = render::Adapters::Any, .pipelineCache = cache});
    RAWFRAME_EXPECT(second != nullptr && second->pipelineCacheOutcome() == render::PipelineCacheOutcome::Taken);
    second.reset();
    cache.back() ^= std::byte{1};
    auto damaged = opened({.adapters = render::Adapters::Any, .pipelineCache = cache});
    RAWFRAME_EXPECT(damaged != nullptr && damaged->pipelineCacheOutcome() == render::PipelineCacheOutcome::Damaged);
    RAWFRAME_EXPECT(render::nameOf(render::PipelineCacheOutcome::OtherDriver) == "other_driver");
}

RAWFRAME_TEST(NoHardwareAdapterIsNotASoftwareOne) {
    // Asked without software, a machine whose only adapter is lavapipe
    // finds none; one with a GPU opens it. Neither is a crash or a hang.
    auto device = render::Device::request({.adapters = render::Adapters::Hardware});
    RAWFRAME_EXPECT(device.has_value());
    if (!device.has_value()) {
        return;
    }
    for (int poll = 0; poll < 1000; ++poll) {
        const auto kOpen = (*device)->open();
        if (!kOpen.has_value() || *kOpen) {
            RAWFRAME_EXPECT(!kOpen.has_value() || !(*device)->adapter()->software);
            return;
        }
    }
    RAWFRAME_EXPECT(false);
}

RAWFRAME_TEST(ASoftwareDeviceIsARasterizerOnTheCpuThoughAGpuIsListedFirst) {
    // Asked for software only, a machine with a GPU listed first still
    // opens its software rasterizer (lavapipe, WARP); one without any finds
    // none. Neither is a crash or a hang. A name that no adapter has leaves the
    // choice as it is.
    auto device =
        render::Device::request({.adapters = render::Adapters::Software, .adapter = "no adapter has this name"});
    RAWFRAME_EXPECT(device.has_value());
    if (!device.has_value()) {
        return;
    }
    for (int poll = 0; poll < 1000; ++poll) {
        const auto kOpen = (*device)->open();
        if (!kOpen.has_value() || *kOpen) {
            RAWFRAME_EXPECT(!kOpen.has_value() || (*device)->adapter()->software);
            return;
        }
    }
    RAWFRAME_EXPECT(false);
}

RAWFRAME_TEST(EveryAdapterIsTriedBeforeTheDeviceFails) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    // More passes a frame than any device counts: none can be made with them.
    auto device = render::Device::request(
        {.adapters = render::Adapters::Any, .framePasses = std::numeric_limits<std::uint32_t>::max()});
    RAWFRAME_EXPECT(device.has_value());
    if (!device.has_value()) {
        return;
    }
    RAWFRAME_EXPECT(!openToTheEnd(**device).has_value());
    // One that names its card has looked at them all.
    auto named = render::Device::request({.adapters = render::Adapters::Any, .adapter = kDevice->adapter()->name});
    RAWFRAME_EXPECT(named.has_value() && openToTheEnd(**named).has_value());
    if (!named.has_value() || !(*named)->adapter().has_value()) {
        return;
    }
    // A rasterizer on the CPU is tried only where there is no GPU. A machine may
    // list it twice under one name, as GitHub's for Windows do.
    std::string rasterizer;
    if (auto drawn = render::Device::request({.adapters = render::Adapters::Software});
        drawn.has_value() && openToTheEnd(**drawn).value_or(false)) {
        rasterizer = (*drawn)->adapter()->name;
    }
    std::vector<std::string> tried = (*named)->adapter()->found;
    if (std::ranges::any_of(tried, [&rasterizer](const std::string& name) {
            return name != rasterizer;
        })) {
        std::erase(tried, rasterizer);
    }
    const auto kRefused = (*device)->refusedAdapters();
    RAWFRAME_EXPECT(std::ranges::equal(kRefused, tried, {}, &render::RefusedAdapter::name) &&
                    !kRefused.back().why.empty());
}

RAWFRAME_TEST(OfTheCardsThatCannotDrawTheOneToMendIsNamed) {
    const auto kAdapter = [](std::string_view name, mrhiAdapterKind kind, mrhiLeftOutReason reason) {
        mrhiTestAdapter made{};
        made.info.kind = kind;
        made.info.nameLength = name.copy(made.info.name, sizeof made.info.name);
        made.info.driverVersionLength = std::string_view{"31.0"}.copy(made.info.driverVersion, 4);
        made.limits = mrhiDefaultLimits();
        made.leftOut = reason;
        return made;
    };
    std::array<mrhiTestAdapter, 3> adapters{
        kAdapter("beside", mrhi_adapterIntegrated, mrhi_leftOutShaderModel),
        kAdapter("strong", mrhi_adapterDiscrete, mrhi_leftOutFeature),
        kAdapter("rasterizer", mrhi_adapterSoftware, mrhiLeftOutReason{}),
    };
    const mrhiTestDriverDef kDriver{
        .chain = {.next = nullptr, .type = mrhi_structTestDriver}, .adapters = adapters.data(), .adapterCount = 3};
    const auto kNamed = [&kDriver]() -> std::optional<render::RefusedAdapter> {
        const auto kDevice = render::Device::request({.adapters = render::Adapters::Any, .tested = &kDriver});
        RAWFRAME_EXPECT(kDevice.has_value());
        if (!kDevice.has_value() || openToTheEnd(**kDevice).value_or(false)) {
            return std::nullopt;
        }
        const render::RefusedAdapter* const kFound =
            render::toMend((*kDevice)->refusedAdapters(), (*kDevice)->leftOutAdapters());
        return kFound != nullptr ? std::optional{*kFound} : std::nullopt;
    };
    // A rasterizer alone would draw: nothing does, and it is told why. A new driver
    // is had for the weaker one, whatever the stronger lacks.
    const auto kOld = kNamed();
    RAWFRAME_EXPECT(kOld.has_value() && kOld->name == "beside" && kOld->fault == render::Fault::Driver &&
                    kOld->driver == "31.0");
    adapters[0].leftOut = mrhi_leftOutLimit;
    const auto kLacking = kNamed();
    RAWFRAME_EXPECT(kLacking.has_value() && kLacking->name == "strong" && kLacking->fault == render::Fault::Card);
    adapters[0].leftOut = mrhi_leftOutVersion;
    const auto kEither = kNamed();
    RAWFRAME_EXPECT(kEither.has_value() && kEither->name == "beside" && kEither->fault == render::Fault::Either);
    // What a virtual machine shows is no card: the rasterizer draws beside it.
    adapters[0].info.vendorId = 0x15AD;
    adapters[1].info.vendorId = 0x15AD;
    RAWFRAME_EXPECT(!kNamed().has_value());
}

RAWFRAME_TEST(ThePersonIsToldInTheirLanguageWhatCannotDraw) {
    const render::Unavailable kRefused{.card = "GeForce", .why = "mrhi_errorCapacity", .log = "client.log"};
    const auto kIn = [&kRefused](std::string_view locales) {
        return render::messageOf(kRefused, locales);
    };
    const window::Message kTurkish = kIn("eo,tr-TR,en-US");
    RAWFRAME_EXPECT(kTurkish.text.starts_with("GeForce başlatılamadı") && kTurkish.text.contains("client.log") &&
                    kTurkish.text.contains("(mrhi_errorCapacity)"));
    // The traditional script is not written here: the next is taken, or English.
    RAWFRAME_EXPECT(kIn("zh-TW,ja-JP").title == kIn("ja").title && kIn("zh-Hant-HK").title == kIn("").title &&
                    kIn("zh-CN").title != kIn("en").title);
    RAWFRAME_EXPECT(!render::messageOf({}, "").text.contains("{}"));
    // What is to be mended is told apart: an old driver with its version and where
    // a new one is, a card that lacks something, and what nobody can say. A Mac's
    // drivers come with its system, so nothing is said of a new one there.
#if defined(__APPLE__)
    constexpr bool kDriversAlone = false;
#else
    constexpr bool kDriversAlone = true;
#endif
    const auto kFault = [](render::Fault fault) {
        return render::messageOf(
                   {.card = "GeForce", .driver = "31.0", .fault = fault, .maker = 0x10DE, .why = "below 6.0"}, "de-DE")
            .text;
    };
    RAWFRAME_EXPECT(kFault(render::Fault::Driver).starts_with("Der Treiber von GeForce ist zu alt") &&
                    kFault(render::Fault::Driver).contains("Version 31.0") &&
                    kFault(render::Fault::Driver).contains("nvidia.com") == kDriversAlone);
    RAWFRAME_EXPECT(kFault(render::Fault::Card).contains("andere Grafikkarte") &&
                    !kFault(render::Fault::Card).contains("Treiber"));
    RAWFRAME_EXPECT(kFault(render::Fault::Unknown).contains("nicht bekannt"));
    // One of the two is: the driver first, and what if it does not help.
    RAWFRAME_EXPECT(kFault(render::Fault::Either).starts_with("GeForce oder der Treiber") &&
                    kFault(render::Fault::Either).contains("neuesten Treiber") == kDriversAlone &&
                    kFault(render::Fault::Either).contains("andere Grafikkarte") == kDriversAlone);
    // One that drew till a frame needed what its driver does not make.
    RAWFRAME_EXPECT(render::messageOf({.card = "GeForce", .fault = render::Fault::Driver, .stopped = true}, "de")
                        .text.starts_with("Der Treiber von GeForce"));
    RAWFRAME_EXPECT(render::messageOf({.vulkan = true}, "").text.contains("Vulkan 1.3"));
}

RAWFRAME_TEST(MemoryIsTakenAheadOnlyPastWhatThePicturesNeed) {
    constexpr std::uint64_t kGiB = std::uint64_t{1} << 30U;
    RAWFRAME_EXPECT(render::reservable(kGiB, 16 * kGiB, kGiB) == kGiB);
    RAWFRAME_EXPECT(render::reservable(2 * kGiB, 2 * kGiB, kGiB) == kGiB / 4);
    RAWFRAME_EXPECT(render::reservable(kGiB, kGiB, 2 * kGiB) == 0);
    RAWFRAME_EXPECT(render::reservable(kGiB, 0, 0) == render::kAheadWithoutBudget);
}

RAWFRAME_TEST(AnAdapterIsNamedByAPartOfItsName) {
    const std::vector<std::string> kNames = {"NVIDIA GeForce RTX 5080", "AMD Radeon(TM) Graphics", "AMD Radeon Pro"};
    RAWFRAME_EXPECT(render::adapterNamed(kNames, "radeon") == 1 && render::adapterNamed(kNames, "RADEON PRO") == 2);
    RAWFRAME_EXPECT(render::adapterNamed(kNames, "5080") == 0);
    RAWFRAME_EXPECT(!render::adapterNamed(kNames, "intel").has_value() &&
                    !render::adapterNamed(kNames, "").has_value());
}

RAWFRAME_TEST(APolicyPresentsByTheFirstModeOfItsChainTheSurfaceOffers) {
    using render::PresentPolicy;
    // A set holds a mode as the bit its value shifts 1 by: mailbox is mode
    // 1 and bit 2. Read as a mode, a bit names the wrong one.
    constexpr mrhiPresentModes kFifo = mrhi_presentFifoBit;
    constexpr mrhiPresentModes kMailbox = mrhi_presentFifoBit | mrhi_presentMailboxBit;
    constexpr mrhiPresentModes kImmediate = mrhi_presentFifoBit | mrhi_presentImmediateBit;
    constexpr mrhiPresentModes kAll = kMailbox | kImmediate;

    RAWFRAME_EXPECT(render::presentModeFor(PresentPolicy::Immediate, kMailbox) == mrhi_presentMailbox);
    RAWFRAME_EXPECT(render::presentModeFor(PresentPolicy::LowLatencyVsync, kMailbox) == mrhi_presentMailbox);
    RAWFRAME_EXPECT(render::presentModeFor(PresentPolicy::Immediate, kImmediate) == mrhi_presentImmediate);
    RAWFRAME_EXPECT(render::presentModeFor(PresentPolicy::LowLatencyVsync, kImmediate) == mrhi_presentFifo);
    RAWFRAME_EXPECT(render::presentModeFor(PresentPolicy::Immediate, kAll) == mrhi_presentImmediate);
    RAWFRAME_EXPECT(render::presentModeFor(PresentPolicy::LowLatencyVsync, kAll) == mrhi_presentMailbox);
    for (const PresentPolicy kPolicy : {PresentPolicy::Vsync, PresentPolicy::AdaptiveVsync}) {
        RAWFRAME_EXPECT(render::presentModeFor(kPolicy, kAll) == mrhi_presentFifo);
    }
    for (const PresentPolicy kPolicy : {PresentPolicy::LowLatencyVsync, PresentPolicy::Immediate}) {
        RAWFRAME_EXPECT(render::presentModeFor(kPolicy, kFifo) == mrhi_presentFifo);
    }
    // And the policy a configured mode presents by.
    RAWFRAME_EXPECT(render::policyOf(mrhi_presentFifo) == PresentPolicy::Vsync);
    RAWFRAME_EXPECT(render::policyOf(mrhi_presentMailbox) == PresentPolicy::LowLatencyVsync);
    RAWFRAME_EXPECT(render::policyOf(mrhi_presentImmediate) == PresentPolicy::Immediate);
}

RAWFRAME_TEST(ARuntimesDeviceOpensOnItsOwnAdapterAmongThoseListed) {
    // The device layer lists the adapters Maul RHI found and opens the one
    // whose Vulkan device the runtime presents from; a device the runtime
    // names that is not among them finds no adapter. Where there is no
    // Vulkan loader or no adapter answers, it skips unless a Vulkan adapter
    // is required.
    Runtime runtime(true);
    auto device = render::Device::request({.adapters = render::Adapters::Any, .vulkan = &runtime});
    const std::optional<bool> kOpened = device.has_value() ? openToTheEnd(**device) : std::optional<bool>{false};
    if (kOpened != true) {
        RAWFRAME_EXPECT(!vulkanRequired());
        std::puts("skip: no Vulkan adapter");
        return;
    }
    const std::optional<render::VulkanObjects> kObjects = (*device)->vulkan();
    RAWFRAME_EXPECT(kObjects.has_value() && kObjects->physicalDevice == static_cast<void*>(runtime.chosen));

    Runtime elsewhere(false);
    auto unlisted = render::Device::request({.adapters = render::Adapters::Any, .vulkan = &elsewhere});
    RAWFRAME_EXPECT(unlisted.has_value());
    if (unlisted.has_value()) {
        RAWFRAME_EXPECT(openToTheEnd(**unlisted) == false);
    }
}
