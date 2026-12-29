#include "rawframe/render/device.h"

#include "present.h"
#include "rawframe/execution/companion.h"
#include "rawframe/render/builds.h"
#include "rawframe/render/errors.h"

#include <algorithm>
#include <array>
#include <format>
#include <functional>
#include <iterator>
#include <map>
#include <maul-rhi/capabilities.h>
#include <maul-rhi/device.h>
#include <maul-rhi/frame.h>
#include <maul-rhi/instance.h>
#include <maul-rhi/pipeline.h>
#include <maul-rhi/resources.h>
#include <maul-rhi/surface.h>
#include <maul-rhi/test.h>
#include <maul-rhi/vulkan.h>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <vulkan/vulkan_core.h>

// WIN32_LEAN_AND_MEAN and NOMINMAX come from the build, for every file.
#if defined(_WIN32)
#include <windows.h>
#elif defined(__unix__) || defined(__APPLE__)
#include <dlfcn.h>
#define RAWFRAME_RENDER_DLFCN 1
#endif

namespace rawframe::render {

namespace {

std::unexpected<result::Error> refuse(result::ErrorClass errorClass, RenderError error, std::string_view why) {
    return std::unexpected<result::Error>{result::fail(errorClass, kRenderDomain, code(error), why).error()};
}

/// Maul RHI's refusal, named, as the device layer's failure.
std::unexpected<result::Error> failed(std::string_view why, mrhiResult outcome) {
    return std::unexpected<result::Error>{
        result::fail(result::ErrorClass::Unavailable, kRenderDomain, code(RenderError::Device), why)
            .error()
            .withContext("outcome", std::string{mrhiGetResultName(outcome)})};
}

/// The device's diagnostic records: more than one frame's refusals leave,
/// since a frame stops at its first.
constexpr std::uint32_t kDiagnostics = 64;

enum class Phase : std::uint8_t {
    /// The instance is made; the adapters are asked for at the first open.
    Asking,
    /// The adapters were asked for.
    Finding,
    /// A device is opening on the adapter chosen.
    Opening,
    Ready,
    Failed,
};

/// The system's Vulkan loader, opened for a device whose Vulkan objects an
/// OpenXR runtime makes: its `vkGetInstanceProcAddr` is what the
/// runtime makes them through, and what ends them.
class VulkanLoader {
public:
    VulkanLoader() = default;
    VulkanLoader(const VulkanLoader&) = delete;
    VulkanLoader& operator=(const VulkanLoader&) = delete;
    ~VulkanLoader() {
        if (library_ != nullptr) {
#if defined(_WIN32)
            FreeLibrary(static_cast<HMODULE>(library_));
#elif defined(RAWFRAME_RENDER_DLFCN)
            dlclose(library_);
#endif
        }
    }

    /// Opened, its entry found: false when there is no Vulkan loader, as
    /// where nothing is loaded at run time (the web).
    [[nodiscard]] bool open() noexcept {
#if defined(_WIN32)
        HMODULE library = LoadLibraryA("vulkan-1.dll");
        library_ = library;
        entry_ = library != nullptr ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(
                                          reinterpret_cast<void*>(GetProcAddress(library, "vkGetInstanceProcAddr")))
                                    : nullptr;
#elif defined(RAWFRAME_RENDER_DLFCN)
        // Android's loader has no version in its name.
        library_ = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
        library_ = library_ != nullptr ? library_ : dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
        entry_ = library_ != nullptr
                     ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(library_, "vkGetInstanceProcAddr"))
                     : nullptr;
#endif
        return entry_ != nullptr;
    }

    [[nodiscard]] PFN_vkGetInstanceProcAddr entry() const noexcept {
        return entry_;
    }

private:
    void* library_ = nullptr;
    PFN_vkGetInstanceProcAddr entry_ = nullptr;
};

/// Whether `adapter` is a graphics card: no rasterizer on the CPU, and none that
/// a virtual machine shows its guest.
bool isCard(const mrhiAdapterInfo& adapter) noexcept {
    // Microsoft's own, its rasterizer, which older systems do not mark; and
    // what VMware, VirtualBox, Parallels, QEMU and virtio show a guest.
    constexpr std::array<std::uint32_t, 7> kNoCards{0x1414, 0x15AD, 0x80EE, 0x1AB8, 0x1234, 0x1B36, 0x1AF4};
    return adapter.kind != mrhi_adapterSoftware && adapter.kind != mrhi_adapterVirtual &&
           !std::ranges::contains(kNoCards, adapter.vendorId);
}

/// What an adapter lacks that Maul RHI leaves out.
std::string_view lackOf(mrhiLeftOutReason reason) noexcept {
    switch (reason) {
    case mrhi_leftOutOpen:
        return "the system did not open it";
    case mrhi_leftOutVersion:
        return "its Direct3D 12 is below feature level 12_0, or its Vulkan below 1.3";
    case mrhi_leftOutShaderModel:
        return "its shader model is below 6.0";
    case mrhi_leftOutFeature:
        return "it lacks a feature that every device has to have";
    case mrhi_leftOutFormat:
        return "it lacks what every device can do with a texture's format";
    case mrhi_leftOutLimit:
        return "one of its limits is below what every device has";
    default:
        return "it lacks what every device has to have";
    }
}

/// What of it is to be mended. A shader model comes with a driver. A version may be
/// either's: the last driver of an old card ends below Vulkan 1.3, and Direct3D
/// answers so for a card below its level and for a good one whose driver is from
/// before it.
Fault faultOf(mrhiLeftOutReason reason) noexcept {
    switch (reason) {
    case mrhi_leftOutShaderModel:
        return Fault::Driver;
    case mrhi_leftOutVersion:
        return Fault::Either;
    case mrhi_leftOutFeature:
    case mrhi_leftOutFormat:
    case mrhi_leftOutLimit:
        return Fault::Card;
    default:
        return Fault::Unknown;
    }
}

/// The part of a device that was refused as it was made; empty where the driver
/// does not say.
std::string_view nameOf(mrhiRefusedPart part) noexcept {
    switch (part) {
    case mrhi_refusedOpen:
        return "the device";
    case mrhi_refusedQueue:
        return "a queue";
    case mrhi_refusedDescriptors:
        return "descriptors";
    case mrhi_refusedMemory:
        return "memory";
    case mrhi_refusedProgram:
        return "a program of the device layer";
    case mrhi_refusedHostMemory:
        return "the process's memory";
    default:
        return {};
    }
}

/// The system's own answer, as its documentation writes it.
std::string answerOf(std::int32_t native) {
    return std::format("0x{:08X}", static_cast<std::uint32_t>(native));
}

/// The Vulkan objects a runtime made, which Maul RHI adopts and never ends:
/// ended here, after Maul RHI's device and instance.
struct Adopted {
    VulkanLoader loader;
    VkInstance instance = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;

    Adopted() = default;
    Adopted(const Adopted&) = delete;
    Adopted& operator=(const Adopted&) = delete;
    ~Adopted() {
        if (instance == VK_NULL_HANDLE) {
            return;
        }
        if (device != VK_NULL_HANDLE) {
            const auto kDestroy = reinterpret_cast<PFN_vkDestroyDevice>(loader.entry()(instance, "vkDestroyDevice"));
            if (kDestroy != nullptr) {
                kDestroy(device, nullptr);
            }
        }
        const auto kDestroy = reinterpret_cast<PFN_vkDestroyInstance>(loader.entry()(instance, "vkDestroyInstance"));
        if (kDestroy != nullptr) {
            kDestroy(instance, nullptr);
        }
    }
};

/// 8-bit sRGB in Rec. 709 of standard range: what a surface is configured
/// in, which every surface that presents offers. The frame's picture is
/// written into it as its sRGB bytes.
bool standardColor(const mrhiSurfaceColor& color) noexcept {
    return (color.format == mrhi_formatRgba8Unorm || color.format == mrhi_formatBgra8Unorm) &&
           color.primaries == mrhi_primariesBt709 && color.transfer == mrhi_transferSrgb &&
           color.range == mrhi_rangeStandard;
}

/// Maul RHI's source for a window's handles, chained on `def`; the
/// source lives in `storage`.
struct Source {
    std::variant<std::monostate,
                 mrhiSurfaceSourceWin32,
                 mrhiSurfaceSourceWayland,
                 mrhiSurfaceSourceXcb,
                 mrhiSurfaceSourceAndroid,
                 mrhiSurfaceSourceMetalLayer,
                 mrhiSurfaceSourceCanvas>
        storage;
    std::string selector;

    /// The chain's head, or null for the test platform's windows, which
    /// have nothing to present to.
    const mrhiChain* chain(const window::HandleBundle& bundle) {
        if (const auto* win32 = std::get_if<window::Win32Handles>(&bundle.handles)) {
            auto& made = storage.emplace<mrhiSurfaceSourceWin32>();
            made.chain.type = mrhi_structSurfaceSourceWin32;
            made.hwnd = win32->window;
            made.hinstance = win32->instance;
            return &made.chain;
        }
        if (const auto* wayland = std::get_if<window::WaylandHandles>(&bundle.handles)) {
            auto& made = storage.emplace<mrhiSurfaceSourceWayland>();
            made.chain.type = mrhi_structSurfaceSourceWayland;
            made.display = wayland->display;
            made.surface = wayland->surface;
            return &made.chain;
        }
        if (const auto* xcb = std::get_if<window::XcbHandles>(&bundle.handles)) {
            auto& made = storage.emplace<mrhiSurfaceSourceXcb>();
            made.chain.type = mrhi_structSurfaceSourceXcb;
            made.connection = xcb->connection;
            made.window = xcb->window;
            return &made.chain;
        }
        if (const auto* android = std::get_if<window::AndroidHandles>(&bundle.handles)) {
            auto& made = storage.emplace<mrhiSurfaceSourceAndroid>();
            made.chain.type = mrhi_structSurfaceSourceAndroid;
            made.window = android->window;
            return &made.chain;
        }
        if (const auto* apple = std::get_if<window::AppleHandles>(&bundle.handles)) {
            auto& made = storage.emplace<mrhiSurfaceSourceMetalLayer>();
            made.chain.type = mrhi_structSurfaceSourceMetalLayer;
            made.layer = apple->layer;
            return &made.chain;
        }
        if (const auto* canvas = std::get_if<window::CanvasHandles>(&bundle.handles)) {
            selector = canvas->selector;
            auto& made = storage.emplace<mrhiSurfaceSourceCanvas>();
            made.chain.type = mrhi_structSurfaceSourceCanvas;
            made.selector = selector.data();
            made.selectorLength = selector.size();
            return &made.chain;
        }
        return nullptr;
    }
};

/// A window's surface on the device, and how it is configured.
struct Held {
    mrhiSurfaceId id{};
    bool configured = false;
    /// An image said the surface no longer fits its window.
    bool outOfDate = false;
    window::PixelSize size;
    PresentPolicy asked = PresentPolicy::Vsync;
    PresentPolicy used = PresentPolicy::Vsync;
    mrhiFormat format = mrhi_formatNone;
    /// The output modes the surface offers, its display's facts when they
    /// were read, and its HDR capability record.
    std::array<bool, kOutputModes> offered{};
    std::optional<window::DisplayFacts> facts;
    OutputRecord output;

    /// Whether it is configured as `window` and `policy` ask.
    [[nodiscard]] bool fits(const window::SurfaceState& window, PresentPolicy policy) const noexcept {
        return configured && !outOfDate && asked == policy && size.width == window.pixelSize.width &&
               size.height == window.pixelSize.height;
    }
};

/// The output modes a surface's colors offer.
std::array<bool, kOutputModes> offeredBy(const mrhiSurfaceCaps& caps) noexcept {
    std::array<bool, kOutputModes> offered{};
    for (std::uint32_t at = 0; at < caps.colorCount; ++at) {
        const mrhiSurfaceColor& kColor = caps.colors[at];
        if (standardColor(kColor)) {
            offered[static_cast<std::size_t>(OutputMode::SdrSrgb)] = true;
        } else if (kColor.format == mrhi_formatRgba16Float && kColor.primaries == mrhi_primariesBt709 &&
                   kColor.transfer == mrhi_transferLinear && kColor.range == mrhi_rangeExtended) {
            offered[static_cast<std::size_t>(OutputMode::HdrLinearFp16Rec709)] = true;
        } else if (kColor.format == mrhi_formatRgb10a2Unorm && kColor.primaries == mrhi_primariesBt2020 &&
                   kColor.transfer == mrhi_transferPq) {
            offered[static_cast<std::size_t>(OutputMode::Hdr10PqRec2020)] = true;
        }
    }
    return offered;
}

/// The modes the display pass draws: SDR only in generation 1.
constexpr std::array<OutputMode, 1> kDrawn = {OutputMode::SdrSrgb};

} // namespace

struct Device::State {
    DeviceSettings settings;
    /// The pipeline cache the settings handed, kept until the device is
    /// made from it.
    std::vector<std::byte> pipelineCache;
    mrhiInstance* instance = nullptr;
    mrhiDevice* device = nullptr;
    Phase phase = Phase::Asking;
    mrhiAdapterId chosen{};
    std::optional<AdapterDescription> adapter;
    std::map<std::uint64_t, Held> surfaces;
    /// The adapters that may serve, the one the settings name first and then the
    /// fastest kind, and which is tried after the one that is; the names of all.
    struct Serving {
        mrhiAdapterId id{};
        std::string name;
        std::string driver;
        std::uint32_t maker = 0;
        bool software = false;
    };
    std::vector<Serving> serving;
    std::size_t next = 0;
    std::vector<std::string> names;
    std::vector<RefusedAdapter> refused;
    std::vector<RefusedAdapter> leftOut;
    /// Whether the last search was for every adapter, not the best alone.
    bool searchedAll = false;
    /// The first surface associated before the adapters were asked for.
    std::optional<mrhiSurfaceId> compatible;
    std::optional<result::Error> failure;
    /// Answers not yet taken, by request, with their outcomes; at most the
    /// device's own notification bound, since each asker takes its own.
    std::map<std::uint64_t, mrhiResult> answers;
    /// The pipelines' requests the device owes an answer for.
    std::set<std::uint64_t> compiling;
    std::uint64_t pipelinesCome = 0;
    bool lost = false;
    /// The settings handed a cache past `kMostPipelineCacheBytes`.
    bool cacheTooLarge = false;
    /// What a runtime made, when `settings.vulkan` makes it; ended last.
    std::unique_ptr<Adopted> adopted;
    /// Images adopted as textures, by key, with their sizes.
    std::map<std::uint64_t, std::pair<mrhiTextureId, window::PixelSize>> images;
    /// Of them, the shared textures, made here or opened, and those to be
    /// handed over by the next frame.
    std::set<std::uint64_t> sharing;
    std::vector<std::uint64_t> handing;
    std::unique_ptr<Builds> builds;
    /// Whether as many compile at once as may (`compileWide`).
    bool wide = false;
    /// The work done beside what follows it (`Device::beside`), whether it is
    /// asked for and not waited for yet, and the thread that does it.
    std::function<void()> work;
    bool working = false;
    std::optional<execution::Companion> companion;

    void settle() noexcept {
        if (std::exchange(working, false)) {
            companion->finish();
        }
    }
    bool settleSoon() noexcept {
        if (working && companion->finishWithin(kLongestHandingOver)) {
            working = false;
        }
        return !working;
    }
    /// The device, once nothing else uses it: one thread may at a time.
    [[nodiscard]] mrhiDevice* free() noexcept {
        settle();
        return device;
    }

    ~State() {
        settle();
        companion.reset();
        // A device is not destroyed while a pipeline of it is compiled.
        builds.reset();
        // Surfaces, then the device, then the instance that made both, then
        // the Vulkan objects a runtime made for them.
        for (const auto& [key, surface] : surfaces) {
            static_cast<void>(mrhiDestroySurface(instance, surface.id));
        }
        for (const auto& [key, image] : images) {
            static_cast<void>(mrhiDestroyTexture(device, image.first));
        }
        mrhiDestroyDevice(device);
        mrhiDestroyInstance(instance);
        adopted.reset();
    }

    /// The instance a runtime makes, adopted: Vulkan 1.3, which Maul RHI
    /// needs, and no extension, as nothing is presented to a window.
    result::Status adoptInstance() {
        adopted = std::make_unique<Adopted>();
        if (!adopted->loader.open()) {
            return refuse(result::ErrorClass::Unavailable, RenderError::Device, "there is no Vulkan loader");
        }
        VkApplicationInfo application{};
        application.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        application.pApplicationName = "Rawframe";
        application.pEngineName = "Rawframe";
        application.apiVersion = VK_API_VERSION_1_3;
        VkInstanceCreateInfo create{};
        create.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        create.pApplicationInfo = &application;
        RAWFRAME_TRY_ASSIGN(void* made,
                            settings.vulkan->instance(&create, reinterpret_cast<void*>(adopted->loader.entry())));
        adopted->instance = static_cast<VkInstance>(made);
        mrhiInstanceVulkanAdopt adopt{};
        adopt.chain.type = mrhi_structInstanceVulkanAdopt;
        adopt.instance = made;
        adopt.getInstanceProcAddr = reinterpret_cast<void*>(adopted->loader.entry());
        adopt.apiVersion = VK_API_VERSION_1_3;
        mrhiInstanceDef def = mrhiDefaultInstanceDef();
        def.next = &adopt.chain;
        if (const mrhiResult kMade = mrhiCreateInstance(&def, &instance); kMade != mrhi_success) {
            instance = nullptr;
            return failed("the device layer could not adopt the runtime's instance", kMade);
        }
        return {};
    }

    /// The adapters found, best first by Maul RHI's order: as many as it
    /// lists, which is its instance's limit and not a length of ours.
    std::vector<mrhiAdapterId> listed() const {
        std::size_t count = 0;
        if (mrhiInstance_GetAdapters(instance, nullptr, 0, &count) != mrhi_success) {
            count = 0;
        }
        std::vector<mrhiAdapterId> found(count);
        if (!found.empty() && mrhiInstance_GetAdapters(instance, found.data(), found.size(), &count) != mrhi_success) {
            count = 0;
        }
        // The count it reports is the total, so only what was copied is kept.
        found.resize(std::min(count, found.size()));
        return found;
    }

    /// The adapter the runtime presents from, among those found.
    result::Status chooseTheRuntimes() {
        RAWFRAME_TRY_ASSIGN(void* wanted, settings.vulkan->physicalDevice(adopted->instance));
        for (const mrhiAdapterId kEach : listed()) {
            void* physical = nullptr;
            if (mrhiAdapter_GetVulkanPhysicalDevice(instance, kEach, &physical) == mrhi_success && physical == wanted) {
                chosen = kEach;
                return {};
            }
        }
        return refuse(result::ErrorClass::NotFound,
                      RenderError::NoAdapter,
                      settings.adapters == Adapters::Hardware
                          ? "the runtime's adapter did not answer, or is a software rasterizer"
                          : "the runtime's adapter did not answer");
    }

    /// Lists those that may serve, in the order they are tried. Whether there
    /// is one.
    bool list() {
        for (const mrhiAdapterId kEach : listed()) {
            mrhiAdapterInfo info{};
            if (mrhiAdapter_GetInfo(instance, kEach, &info) == mrhi_success &&
                (settings.adapters != Adapters::Software || info.kind == mrhi_adapterSoftware)) {
                names.emplace_back(info.name, info.nameLength);
                serving.push_back({.id = kEach,
                                   .name = names.back(),
                                   .driver = std::string{info.driverVersion, info.driverVersionLength},
                                   .maker = info.vendorId,
                                   .software = info.kind == mrhi_adapterSoftware});
            }
        }
        // One refused before, by a search for the best alone, is not tried again.
        for (const RefusedAdapter& kRefused : refused) {
            if (const auto kAt = std::ranges::find(serving, kRefused.name, &Serving::name); kAt != serving.end()) {
                serving.erase(kAt);
            }
        }
        readLeftOut();
        const auto kNamed = adapterNamed(names, settings.adapter);
        if (!kNamed.has_value() && settings.adapters != Adapters::Software) {
            refuseUnlisted();
        }
        if (kNamed.has_value()) {
            const auto kPlace = std::ranges::find(serving, names[*kNamed], &Serving::name);
            if (kPlace != serving.end()) {
                std::rotate(serving.begin(), kPlace, kPlace + 1);
            }
        }
        return left();
    }

    /// The adapters the last search left out.
    void readLeftOut() {
        std::array<mrhiLeftOutAdapter, MRHI_MAX_LEFT_OUT_ADAPTERS> found{};
        std::size_t count = 0;
        leftOut.clear();
        if (mrhiInstance_GetLeftOutAdapters(instance, found.data(), found.size(), &count) != mrhi_success) {
            return;
        }
        // As those that serve are tried: a card of its own before one beside the
        // processor.
        const std::span<mrhiLeftOutAdapter> kFound = std::span{found}.first(std::min(count, found.size()));
        std::ranges::stable_sort(kFound, std::ranges::greater{}, [](const mrhiLeftOutAdapter& each) {
            return each.info.kind == mrhi_adapterDiscrete;
        });
        for (const mrhiLeftOutAdapter& kEach : kFound) {
            std::string why{lackOf(kEach.reason)};
            if (kEach.nativeResult != 0) {
                why.append(": ").append(answerOf(kEach.nativeResult));
            }
            leftOut.push_back({.name = std::string{kEach.info.name, kEach.info.nameLength},
                               .driver = std::string{kEach.info.driverVersion, kEach.info.driverVersionLength},
                               .why = std::move(why),
                               .software = !isCard(kEach.info),
                               .fault = faultOf(kEach.reason),
                               .maker = kEach.info.vendorId});
        }
    }

    /// Where rasterizers alone are listed, the system's graphics cards that Maul
    /// RHI leaves out count as refused. One that cannot present to the window, as
    /// under Xvfb, is not among them: it refused nothing, and a rasterizer may
    /// draw.
    void refuseUnlisted() {
        if (!refused.empty() || !std::ranges::all_of(serving, &Serving::software)) {
            return;
        }
        std::ranges::copy_if(leftOut, std::back_inserter(refused), [](const RefusedAdapter& each) {
            return !each.software;
        });
        if (!refused.empty()) {
            failure = refuse(result::ErrorClass::Unavailable, RenderError::Device, refused.front().why).error();
        }
    }

    /// Whose fault that is: a program of the device layer that is refused is the
    /// driver's, unless the device was lost, which refuses every one.
    [[nodiscard]] Fault refusedBy() const {
        mrhiDeviceRefusal told{};
        const bool kTold = mrhiInstance_GetDeviceRefusal(instance, &told) == mrhi_success;
        const bool kRefused = kTold && told.result != mrhi_success && told.result != mrhi_errorDeviceLost;
        return kRefused && told.part == mrhi_refusedProgram ? Fault::Driver : Fault::Unknown;
    }

    /// Why the device asked for last was refused, with what the driver tells.
    result::Error refusal(std::string_view why, mrhiResult outcome) const {
        result::Error made = failed(why, outcome).error();
        mrhiDeviceRefusal told{};
        if (mrhiInstance_GetDeviceRefusal(instance, &told) != mrhi_success || told.result == mrhi_success) {
            return made;
        }
        if (const std::string_view kPart = nameOf(told.part); !kPart.empty()) {
            made = std::move(made).withContext("part", std::string{kPart});
        }
        if (told.size != 0) {
            made = std::move(made).withContext("size", std::to_string(told.size));
        }
        if (told.nativeResult != 0) {
            made = std::move(made).withContext("native", answerOf(told.nativeResult));
        }
        return made;
    }

    /// Whether one is left that may be tried. After a GPU that made no device no
    /// rasterizer on the CPU is, unless the settings ask for one.
    bool left() {
        const bool kNone =
            settings.adapters != Adapters::Software && std::ranges::any_of(refused, [](const RefusedAdapter& each) {
                return !each.software;
            });
        while (kNone && next < serving.size() && serving[next].software) {
            ++next;
        }
        return next < serving.size();
    }

    /// Asks for the adapters: the best one alone at first, where nothing asks
    /// for another, since on Direct3D 12 each is opened to be looked at, a tenth
    /// of a second and more; and for all where that one makes no device.
    result::Status search() {
        searchedAll = phase != Phase::Asking || settings.vulkan != nullptr || !settings.adapter.empty() ||
                      settings.adapters == Adapters::Software;
        mrhiAdapterRequestDef def = mrhiDefaultAdapterRequestDef();
        def.preference = mrhi_powerHigh;
        def.allowSoftware = settings.adapters != Adapters::Hardware;
        def.maxAdapters = searchedAll ? 0 : 1;
        if (compatible.has_value()) {
            def.compatibleSurface = *compatible;
        }
        names.clear();
        serving.clear();
        next = 0;
        mrhiRequestId request{};
        if (const mrhiResult kAsked = mrhiInstance_RequestAdapters(instance, &def, &request); kAsked != mrhi_success) {
            return fail(failed("the adapters could not be asked for", kAsked).error());
        }
        phase = Phase::Finding;
        return {};
    }

    /// Opens the next of those that may serve, past each that refuses at once;
    /// the last one's refusal where there is no other.
    result::Status openNext() {
        for (;;) {
            if (!left()) {
                return search();
            }
            chosen = serving[next++].id;
            result::Status opening = openChosen();
            if (opening.has_value() || !refuses(opening.error(), refusedBy())) {
                return opening;
            }
        }
    }

    /// The adapter chosen makes no device, for `why`. Whether another is left
    /// to try; where none is, the device failed.
    bool refuses(const result::Error& why, Fault fault) {
        mrhiDestroyDevice(std::exchange(device, nullptr));
        std::string reason{why.description()};
        for (const result::ContextField& each : why.context()) {
            reason.append(": ").append(each.value);
        }
        const Serving& kTried = serving[next - 1];
        refused.push_back({.name = kTried.name,
                           .driver = kTried.driver,
                           .why = std::move(reason),
                           .software = kTried.software,
                           .fault = fault,
                           .maker = kTried.maker});
        adapter.reset();
        if (left() || !searchedAll) {
            failure = why.clone();
            return true;
        }
        static_cast<void>(fail(why.clone()));
        return false;
    }

    /// Why no adapter served, as the settings asked for one.
    std::string_view noneWhy() const noexcept {
        switch (settings.adapters) {
        case Adapters::Hardware:
            return "no adapter answered that is not a software rasterizer";
        case Adapters::Any:
            return "no adapter answered";
        case Adapters::Software:
            return "no software rasterizer answered";
        }
        return "no adapter answered";
    }

    result::Status fail(result::Error error) {
        phase = Phase::Failed;
        failure = error.clone();
        return std::unexpected<result::Error>{std::move(error)};
    }

    /// The adapters found: the first that may serve is opened.
    result::Status found(const mrhiInstanceNotification& record) {
        if (record.outcome != mrhi_success) {
            return fail(failed("the adapters could not be listed", record.outcome).error());
        }
        if (settings.vulkan != nullptr) {
            if (const result::Status kChosen = chooseTheRuntimes(); !kChosen.has_value()) {
                return fail(kChosen.error().clone());
            }
            result::Status opening = openChosen();
            return opening.has_value() ? std::move(opening) : fail(std::move(opening.error()));
        }
        if (!list()) {
            if (!refused.empty()) {
                return fail(failure->clone());
            }
            result::Error none = refuse(result::ErrorClass::NotFound, RenderError::NoAdapter, noneWhy()).error();
            std::string seen;
            for (const RefusedAdapter& kEach : leftOut) {
                seen += (seen.empty() ? "" : ", ") + kEach.name + " (" + kEach.why + ")";
            }
            if (!seen.empty()) {
                none = std::move(none).withContext("left_out", seen);
            }
            return fail(std::move(none));
        }
        return openNext();
    }

    /// Asks for a device on the adapter chosen, whose answer comes later.
    result::Status openChosen() {
        mrhiAdapterInfo info{};
        if (const mrhiResult kRead = mrhiAdapter_GetInfo(instance, chosen, &info); kRead != mrhi_success) {
            return failed("the adapter could not be read", kRead);
        }
        // A runtime presents from its own adapter, which may be a GPU.
        if (settings.adapters == Adapters::Software && info.kind != mrhi_adapterSoftware) {
            return refuse(result::ErrorClass::NotFound,
                          RenderError::NoAdapter,
                          "the runtime's adapter is not a software rasterizer");
        }
        mrhiFeatures features{};
        if (const mrhiResult kRead = mrhiAdapter_GetFeatures(instance, chosen, &features); kRead != mrhi_success) {
            return failed("the adapter's features could not be read", kRead);
        }
        adapter = AdapterDescription{.name = std::string{info.name, info.nameLength},
                                     .driver = std::string{info.driverVersion, info.driverVersionLength},
                                     .maker = info.vendorId,
                                     .found = names,
                                     .software = info.kind == mrhi_adapterSoftware,
                                     .blockCompression = features.textureCompressionBc,
                                     .astc = features.textureCompressionAstc,
                                     .etc2 = features.textureCompressionEtc2,
                                     .sharedTextures = features.sharedTextures,
                                     .timestamps = features.timestampQuery};
        mrhiDeviceDef def = mrhiDefaultDeviceDef();
        def.adapter = chosen;
        def.features.textureCompressionBc = features.textureCompressionBc;
        def.features.textureCompressionAstc = features.textureCompressionAstc;
        def.features.textureCompressionEtc2 = features.textureCompressionEtc2;
        def.features.sharedTextures = features.sharedTextures;
        def.features.timestampQuery = features.timestampQuery;
        def.budgets.frameUploadBytes =
            std::clamp(settings.frameTransferBytes, kFrameUploadBytes, kMostFrameTransferBytes);
        def.budgets.readbackBytes = std::clamp(settings.frameTransferBytes, kReadbackBytes, kMostFrameTransferBytes);
        def.budgets.framePasses = settings.framePasses;
        def.budgets.frameCommandBytes = settings.frameCommandBytes;
        // A frame joins every texture and mesh it draws, and every pass that
        // draws them declares each again. Maul RHI's defaults, 1,024 and
        // 4,096, refuse the frame of a scene with some hundreds of them;
        // these hold a scene's most, 4,096 textures and 1,024 meshes of
        // three buffers, in the passes of two views, and take some 18 MB of
        // memory.
        def.budgets.frameResources = 8192;
        def.budgets.frameAccesses = 262144;
        def.budgets.frameBarriers = 32768;
        // What it holds from one frame to the next, loaded ahead included, some
        // 5 MB more than the defaults.
        def.budgets.buffers = kDeviceBuffers;
        def.budgets.textures = kDeviceTextures;
        // Each answer the device owes holds a place among its notifications
        // from the question on, and a frame's submission asks for one: with
        // none left the frame is refused, and the run ends. A pipeline owes its
        // own for as long as it waits for its compile, so there is a place for
        // every pipeline there can be, as many again for those that went before
        // their answers were taken, and what frames, readbacks and present
        // times need beside them. Some 50 KB.
        def.budgets.notifications =
            (2 * def.budgets.pipelines) + def.budgets.readbacks + def.budgets.presentTimings + 64;
        // Where Maul RHI says which check or limit refused a call: a frame's
        // failure names its limit, a pipeline's refusal its check. Maul RHI
        // keeps none unless asked; frames take what is there as each begins.
        def.budgets.diagnostics = kDiagnostics;
        constexpr std::string_view kLabel = "rawframe.render";
        def.label = kLabel.data();
        def.labelLength = kLabel.size();
        if (!pipelineCache.empty()) {
            def.pipelineCache = pipelineCache.data();
            def.pipelineCacheBytes = pipelineCache.size();
        }
        // A runtime makes the device from the one Maul RHI would make,
        // which Maul RHI then adopts.
        mrhiDeviceVulkanAdopt adopt{};
        if (settings.vulkan != nullptr) {
            void* create = nullptr;
            void* physical = nullptr;
            if (const mrhiResult kDescribed = mrhiInstance_DescribeVulkanDevice(instance, &def, &create, &physical);
                kDescribed != mrhi_success) {
                return failed("the device could not be described for the runtime", kDescribed);
            }
            auto made = settings.vulkan->device(physical, create, reinterpret_cast<void*>(adopted->loader.entry()));
            if (!made.has_value()) {
                return std::unexpected<result::Error>{std::move(made.error())};
            }
            adopted->device = static_cast<VkDevice>(*made);
            adopt.chain.type = mrhi_structDeviceVulkanAdopt;
            adopt.device = *made;
            def.next = &adopt.chain;
        }
        mrhiRequestId request{};
        if (const mrhiResult kMade = mrhiCreateDevice(instance, &def, &device, &request); kMade != mrhi_success) {
            device = nullptr;
            return std::unexpected<result::Error>{refusal("the device could not be made", kMade)};
        }
        phase = Phase::Opening;
        return {};
    }
};

Device::Device(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

Device::~Device() = default;

std::optional<std::size_t> adapterNamed(std::span<const std::string> names, std::string_view part) {
    const auto kLower = [](char letter) {
        return letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter - 'A' + 'a') : letter;
    };
    for (std::size_t at = 0; at < names.size() && !part.empty(); ++at) {
        if (!std::ranges::search(names[at], part, {}, kLower, kLower).empty()) {
            return at;
        }
    }
    return std::nullopt;
}

result::Result<std::unique_ptr<Device>> Device::request(const DeviceSettings& settings) {
    auto state = std::make_unique<State>();
    state->settings = settings;
    // One past the bound is handed on as a damaged cache, so the outcome
    // says so, without being read.
    if (settings.pipelineCache.size() <= kMostPipelineCacheBytes) {
        state->pipelineCache.assign(settings.pipelineCache.begin(), settings.pipelineCache.end());
    } else {
        state->cacheTooLarge = true;
    }
    state->settings.pipelineCache = {};
    if (settings.vulkan != nullptr) {
        RAWFRAME_TRY(state->adoptInstance());
        return std::unique_ptr<Device>{new Device{std::move(state)}};
    }
    mrhiInstanceDef instance = mrhiDefaultInstanceDef();
    if (settings.tested != nullptr) {
        instance.next = &settings.tested->chain;
    }
    if (const mrhiResult kMade = mrhiCreateInstance(&instance, &state->instance); kMade != mrhi_success) {
        state->instance = nullptr;
        return failed("the device layer could not start", kMade);
    }
    return std::unique_ptr<Device>{new Device{std::move(state)}};
}

result::Result<bool> Device::open() {
    State& state = *state_;
    if (state.phase == Phase::Failed) {
        return std::unexpected<result::Error>{state.failure->clone()};
    }
    if (state.phase == Phase::Asking) {
        RAWFRAME_TRY(state.search());
    }
    mrhiInstanceNotification record{};
    while (state.phase != Phase::Ready && mrhiInstance_TakeNotification(state.instance, &record) == mrhi_success) {
        if (record.kind == mrhi_instanceAdaptersFound && state.phase == Phase::Finding) {
            RAWFRAME_TRY(state.found(record));
        } else if (record.kind == mrhi_instanceDeviceReady && state.phase == Phase::Opening) {
            std::optional<result::Error> why;
            Fault fault = Fault::Unknown;
            if (record.outcome != mrhi_success) {
                why = state.refusal("the device did not open", record.outcome);
                fault = state.refusedBy();
            }
            if (why.has_value()) {
                const result::Error& kWhy = *why;
                if (state.settings.vulkan != nullptr) {
                    RAWFRAME_TRY(state.fail(kWhy.clone()));
                }
                if (!state.refuses(kWhy, fault)) {
                    return std::unexpected<result::Error>{state.failure->clone()};
                }
                RAWFRAME_TRY(state.openNext());
                continue;
            }
            state.phase = Phase::Ready;
            if (execution::Executor* const kBuilders = state.settings.builders;
                kBuilders != nullptr && kBuilders->workerCount() > 1) {
                // Half of the workers at the most: the rest go on reading what
                // the game loads.
                state.builds =
                    std::make_unique<Builds>(*kBuilders,
                                             state.settings.builder,
                                             std::min<std::size_t>(kBuilders->workerCount() / 2, kMostBuildsAtOnce));
            }
            // Read once made; not held past it.
            state.pipelineCache = {};
        }
    }
    return state.phase == Phase::Ready;
}

const std::optional<AdapterDescription>& Device::adapter() const noexcept {
    return state_->adapter;
}

std::span<const RefusedAdapter> Device::refusedAdapters() const noexcept {
    return state_->refused;
}

std::span<const RefusedAdapter> Device::leftOutAdapters() const noexcept {
    return state_->leftOut;
}

mrhiDevice* Device::native() const noexcept {
    return state_->phase == Phase::Ready ? state_->free() : nullptr;
}

void Device::beside(std::function<void()> work) {
    State& state = *state_;
    state.settle();
    state.work = std::move(work);
    if (!state.companion.has_value()) {
        state.companion.emplace(
            [&state] {
                state.work();
            },
            state.settings.timeline,
            "handing over");
    }
    state.working = true;
    state.companion->begin();
}

void Device::settle() const noexcept {
    state_->settle();
}

bool Device::settleSoon() const noexcept {
    return state_->settleSoon();
}

void Device::compileWide(bool wide) noexcept {
    if (state_->builds == nullptr || state_->wide == wide) {
        return;
    }
    state_->wide = wide;
    const std::size_t kWorkers = state_->settings.builders->workerCount();
    const std::size_t kNarrow = std::min(kWorkers / 2, kMostBuildsAtOnce);
    state_->builds->allow(wide ? std::max(kNarrow, kWorkers - std::min(kWorkers, kWorkersNotCompiling)) : kNarrow);
}

bool Device::compilesWide() const noexcept {
    return state_->wide;
}

Builds* Device::builds() const noexcept {
    return state_->builds.get();
}

std::optional<VulkanObjects> Device::vulkan() const noexcept {
    if (state_->phase != Phase::Ready) {
        return std::nullopt;
    }
    VulkanObjects objects;
    void* getInstanceProcAddr = nullptr;
    void* getDeviceProcAddr = nullptr;
    if (mrhiDevice_GetVulkanDevice(state_->free(),
                                   &objects.instance,
                                   &objects.physicalDevice,
                                   &objects.device,
                                   &getInstanceProcAddr,
                                   &getDeviceProcAddr) != mrhi_success ||
        mrhiDevice_GetVulkanQueue(state_->free(), &objects.queueFamily, &objects.queueIndex) != mrhi_success) {
        return std::nullopt;
    }
    return objects;
}

bool Device::adoptable(std::uint32_t vulkanFormat) noexcept {
    return vulkanFormat == VK_FORMAT_R8G8B8A8_SRGB;
}

result::Result<std::uint64_t>
Device::adopt(void* image, std::uint32_t vulkanFormat, std::uint32_t width, std::uint32_t height) {
    State& state = *state_;
    if (state.phase != Phase::Ready || !adoptable(vulkanFormat) || image == nullptr) {
        return refuse(result::ErrorClass::FailedPrecondition,
                      RenderError::State,
                      "only an RGBA sRGB image is adopted, on a ready device");
    }
    mrhiTextureVulkanAdopt adopt{};
    adopt.chain.type = mrhi_structTextureVulkanAdopt;
    adopt.image = image;
    mrhiTextureDef def = mrhiDefaultTextureDef();
    def.next = &adopt.chain;
    def.format = mrhi_formatRgba8UnormSrgb;
    def.width = width;
    def.height = height;
    def.usage = mrhi_textureRenderTarget;
    mrhiTextureId texture{};
    if (const mrhiResult kMade = mrhiCreateTexture(state.free(), &def, &texture); kMade != mrhi_success) {
        return failed("the image could not be adopted", kMade);
    }
    const std::uint64_t kKey = requestKey(texture.index1, texture.generation);
    state.images[kKey] = {texture, window::PixelSize{.width = width, .height = height}};
    return kKey;
}

void Device::abandon(std::uint64_t texture) noexcept {
    const auto kFound = state_->images.find(texture);
    if (kFound == state_->images.end()) {
        return;
    }
    static_cast<void>(mrhiDestroyTexture(state_->free(), kFound->second.first));
    state_->images.erase(kFound);
    state_->sharing.erase(texture);
    std::erase(state_->handing, texture);
}

result::Result<std::uint64_t> Device::share(std::uint32_t width, std::uint32_t height) {
    State& state = *state_;
    if (state.phase != Phase::Ready || !state.adapter.has_value() || !state.adapter->sharedTextures) {
        return refuse(result::ErrorClass::FailedPrecondition,
                      RenderError::State,
                      "a texture is shared on a ready device with the shared textures feature");
    }
    mrhiTextureDef def = mrhiDefaultTextureDef();
    def.format = mrhi_formatRgba8UnormSrgb;
    def.width = width;
    def.height = height;
    def.usage = mrhi_textureRenderTarget | mrhi_textureSampled | mrhi_textureCopySource | mrhi_textureShared;
    mrhiTextureId texture{};
    if (const mrhiResult kMade = mrhiCreateTexture(state.free(), &def, &texture); kMade != mrhi_success) {
        return failed("a shared texture could not be made", kMade);
    }
    const std::uint64_t kKey = requestKey(texture.index1, texture.generation);
    state.images[kKey] = {texture, window::PixelSize{.width = width, .height = height}};
    state.sharing.insert(kKey);
    return kKey;
}

result::Result<SharedTexture> Device::describe(std::uint64_t texture) {
    State& state = *state_;
    const auto kFound = state.images.find(texture);
    if (kFound == state.images.end() || !state.sharing.contains(texture)) {
        return refuse(result::ErrorClass::NotFound, RenderError::State, "no such shared texture");
    }
    mrhiSharedTexture made{};
    if (const mrhiResult kMade = mrhiTexture_ExportShared(state.free(), kFound->second.first, &made);
        kMade != mrhi_success) {
        return failed("a shared texture could not be described", kMade);
    }
    SharedTexture described{.driver = static_cast<std::uint32_t>(made.driver),
                            .format = static_cast<std::uint32_t>(made.format),
                            .width = made.width,
                            .height = made.height,
                            .usage = static_cast<std::uint32_t>(made.usage),
                            .bytes = made.bytes,
                            .memory = made.memory,
                            .timeline = made.timeline,
                            .turn = made.turn,
                            .id = made.id};
    std::copy(std::begin(made.adapter), std::end(made.adapter), described.adapter.begin());
    return described;
}

result::Result<std::uint64_t> Device::openShared(const SharedTexture& shared) {
    State& state = *state_;
    if (state.phase != Phase::Ready) {
        return refuse(result::ErrorClass::FailedPrecondition, RenderError::State, "a texture opens on a ready device");
    }
    mrhiSharedTextureDef def = mrhiDefaultSharedTextureDef();
    def.shared.driver = static_cast<mrhiDriverKind>(shared.driver);
    std::copy(shared.adapter.begin(), shared.adapter.end(), std::begin(def.shared.adapter));
    def.shared.format = static_cast<mrhiFormat>(shared.format);
    def.shared.width = shared.width;
    def.shared.height = shared.height;
    def.shared.usage = static_cast<mrhiTextureUsage>(shared.usage);
    def.shared.bytes = shared.bytes;
    def.shared.memory = shared.memory;
    def.shared.timeline = shared.timeline;
    def.shared.turn = shared.turn;
    def.shared.id = shared.id;
    mrhiTextureId texture{};
    if (const mrhiResult kOpened = mrhiImportSharedTexture(state.free(), &def, &texture); kOpened != mrhi_success) {
        return failed("a shared texture could not be opened", kOpened);
    }
    const std::uint64_t kKey = requestKey(texture.index1, texture.generation);
    state.images[kKey] = {texture, window::PixelSize{.width = shared.width, .height = shared.height}};
    state.sharing.insert(kKey);
    return kKey;
}

bool Device::sharedReady(std::uint64_t texture) const noexcept {
    const auto kFound = state_->images.find(texture);
    bool ready = false;
    return kFound != state_->images.end() && state_->sharing.contains(texture) &&
           mrhiTexture_IsSharedReady(state_->free(), kFound->second.first, &ready) == mrhi_success && ready;
}

bool Device::shared(std::uint64_t texture) const noexcept {
    return state_->sharing.contains(texture);
}

void Device::handOver(std::uint64_t texture) {
    if (state_->sharing.contains(texture) && !std::ranges::contains(state_->handing, texture)) {
        state_->handing.push_back(texture);
    }
}

std::span<const std::uint64_t> Device::handingOver() const noexcept {
    return state_->handing;
}

void Device::handedOver(std::size_t count) noexcept {
    state_->handing.erase(state_->handing.begin(),
                          state_->handing.begin() +
                              static_cast<std::ptrdiff_t>(std::min(count, state_->handing.size())));
}

std::optional<window::PixelSize> Device::adoptedSize(std::uint64_t texture) const noexcept {
    const auto kFound = state_->images.find(texture);
    if (kFound == state_->images.end()) {
        return std::nullopt;
    }
    return kFound->second.second;
}

std::uint8_t Device::sampleCounts(std::uint32_t format) const noexcept {
    state_->settle();
    mrhiFormatCaps caps{};
    if (state_->phase != Phase::Ready ||
        mrhiAdapter_GetFormatCaps(state_->instance, state_->chosen, static_cast<mrhiFormat>(format), &caps) !=
            mrhi_success) {
        return 0;
    }
    return caps.sampleCounts;
}

void Device::pump() {
    if (state_->phase != Phase::Ready) {
        return;
    }
    mrhiDeviceNotification record{};
    while (mrhiDevice_TakeNotification(state_->free(), &record) == mrhi_success) {
        if (record.kind == mrhi_deviceLostNotice) {
            state_->lost = true;
            continue;
        }
        const std::uint64_t kRequest = requestKey(record.request.index1, record.request.generation);
        state_->answers[kRequest] = record.outcome;
        state_->pipelinesCome += state_->compiling.erase(kRequest);
    }
    if (state_->builds != nullptr) {
        state_->builds->pump();
    }
}

std::optional<result::Status> Device::answer(std::uint64_t request) {
    const auto kFound = state_->answers.find(request);
    if (kFound == state_->answers.end()) {
        return std::nullopt;
    }
    const mrhiResult kOutcome = kFound->second;
    state_->answers.erase(kFound);
    if (kOutcome != mrhi_success) {
        return result::Status{failed("the device's work failed", kOutcome)};
    }
    return result::Status{};
}

std::uint32_t Device::pipelinesOpen() const noexcept {
    return static_cast<std::uint32_t>(state_->compiling.size());
}

std::uint64_t Device::pipelinesCome() const noexcept {
    return state_->pipelinesCome;
}

bool Device::compiling() const noexcept {
    return !state_->compiling.empty();
}

void Device::compiles(std::uint64_t request) {
    state_->compiling.insert(request);
}

bool Device::lost() const noexcept {
    return state_->lost;
}

void Device::reserve(std::uint64_t bytes) noexcept {
    mrhiDeviceMemory now{};
    if (state_->phase != Phase::Ready || mrhiDevice_GetMemory(state_->free(), &now) != mrhi_success ||
        bytes <= now.textureBlockBytes) {
        return;
    }
    // Short of it a texture asks the system as it comes, as without.
    const std::uint64_t kMore = reservable(bytes - now.textureBlockBytes, now.budgetBytes, now.usedBytes);
    static_cast<void>(mrhiDevice_ReserveMemory(state_->free(), 0, now.textureBlockBytes + kMore));
}

DeviceMemory Device::memory() const noexcept {
    mrhiDeviceMemory now{};
    if (state_->phase != Phase::Ready || mrhiDevice_GetMemory(state_->free(), &now) != mrhi_success) {
        return {};
    }
    return {.bufferBlockBytes = now.bufferBlockBytes,
            .bufferBytes = now.bufferUsedBytes,
            .textureBlockBytes = now.textureBlockBytes,
            .textureBytes = now.textureUsedBytes};
}

std::uint32_t Device::frameTransferBytes() const noexcept {
    return std::clamp(state_->settings.frameTransferBytes, kFrameUploadBytes, kMostFrameTransferBytes);
}

std::uint32_t Device::readbackBytes() const noexcept {
    return std::clamp(state_->settings.frameTransferBytes, kReadbackBytes, kMostFrameTransferBytes);
}

std::uint64_t uiImageUploadBytes(const Device& device) noexcept {
    return std::uint64_t{kUiImageUploadBytes} + (device.frameTransferBytes() - kFrameUploadBytes);
}

std::string_view nameOf(PipelineCacheOutcome outcome) noexcept {
    constexpr std::array<std::string_view, 5> kNames{"none", "taken", "other_version", "other_driver", "damaged"};
    return kNames.at(static_cast<std::size_t>(outcome));
}

result::Result<std::vector<std::byte>> Device::pipelineCache() const {
    if (state_->phase != Phase::Ready) {
        return refuse(result::ErrorClass::Unavailable, RenderError::Device, "the device is not ready");
    }
    std::size_t size = 0;
    if (const mrhiResult kSized = mrhiDevice_GetPipelineCache(state_->free(), nullptr, 0, &size);
        kSized != mrhi_success) {
        return failed("the pipeline cache could not be sized", kSized);
    }
    if (size > kMostPipelineCacheBytes) {
        return refuse(result::ErrorClass::ResourceExhausted, RenderError::Device, "the pipeline cache is too large");
    }
    // A pipeline compiled between the two calls makes the cache larger than was
    // said: it is asked for again, as often as the last few can end.
    mrhiResult written = mrhi_errorCapacity;
    std::vector<std::byte> bytes;
    for (int asked = 0; written == mrhi_errorCapacity && asked < 8 && size <= kMostPipelineCacheBytes; ++asked) {
        bytes.resize(size);
        written = mrhiDevice_GetPipelineCache(state_->free(), bytes.data(), bytes.size(), &size);
    }
    if (written != mrhi_success) {
        return failed("the pipeline cache could not be written", written);
    }
    bytes.resize(size);
    return bytes;
}

PipelineCacheOutcome Device::pipelineCacheOutcome() const noexcept {
    if (state_->phase != Phase::Ready) {
        return PipelineCacheOutcome::None;
    }
    if (state_->cacheTooLarge) {
        return PipelineCacheOutcome::Damaged;
    }
    switch (mrhiDevice_GetPipelineCacheOutcome(state_->free())) {
    case mrhi_success:
        return PipelineCacheOutcome::Taken;
    case mrhi_errorVersion:
        return PipelineCacheOutcome::OtherVersion;
    case mrhi_errorStale:
        return PipelineCacheOutcome::OtherDriver;
    case mrhi_errorFormat:
        return PipelineCacheOutcome::Damaged;
    default:
        return PipelineCacheOutcome::None;
    }
}

} // namespace rawframe::render

namespace rawframe::render {

result::Result<std::uint64_t> Device::associate(const window::HandleBundle& bundle) {
    State& state = *state_;
    Source source;
    const mrhiChain* chain = source.chain(bundle);
    if (chain == nullptr) {
        return refuse(result::ErrorClass::Unsupported, RenderError::State, "a test window has nothing to present to");
    }
    state.settle();
    mrhiSurfaceDef def = mrhiDefaultSurfaceDef();
    def.next = chain;
    mrhiSurfaceId made{};
    if (const mrhiResult kMade = mrhiCreateSurface(state.instance, &def, &made); kMade != mrhi_success) {
        return failed("the window's surface could not be made", kMade);
    }
    if (state.phase == Phase::Asking && !state.compatible.has_value()) {
        state.compatible = made;
    }
    const std::uint64_t kKey = requestKey(made.index1, made.generation);
    state.surfaces.emplace(kKey, Held{.id = made});
    return kKey;
}

void Device::release(std::uint64_t surface) noexcept {
    State& state = *state_;
    const auto kFound = state.surfaces.find(surface);
    if (kFound == state.surfaces.end()) {
        return;
    }
    state.settle();
    static_cast<void>(mrhiDestroySurface(state.instance, kFound->second.id));
    state.surfaces.erase(kFound);
}

bool Device::fits(std::uint64_t surface, const window::SurfaceState& window, PresentPolicy policy) const noexcept {
    const auto kFound = state_->surfaces.find(surface);
    if (kFound == state_->surfaces.end() || window.generation == 0 || window.occluded || state_->lost) {
        return true;
    }
    const Held& held = kFound->second;
    return held.fits(window, policy) && held.facts == window.display;
}

result::Result<PreparedSurface>
Device::prepare(std::uint64_t surface, const window::SurfaceState& window, PresentPolicy policy, OutputMode output) {
    State& state = *state_;
    const auto kFound = state.surfaces.find(surface);
    if (state.phase != Phase::Ready || kFound == state.surfaces.end()) {
        return refuse(result::ErrorClass::FailedPrecondition, RenderError::State, "no such surface on a ready device");
    }
    Held& held = kFound->second;
    PreparedSurface prepared{.policy = held.used, .size = held.size};
    if (window.generation == 0 || window.occluded || state.lost) {
        return prepared;
    }
    const bool kFits = held.fits(window, policy);
    // What the surface offers, read again when it is configured and when
    // its display's facts change.
    mrhiSurfaceCaps caps{};
    state.settle();
    if (!kFits || held.facts != window.display) {
        if (const mrhiResult kRead = mrhiSurface_GetCaps(state.instance, held.id, state.chosen, &caps);
            kRead != mrhi_success) {
            return failed("the surface's capabilities could not be read", kRead);
        }
        held.offered = offeredBy(caps);
        held.facts = window.display;
    }
    OutputRecord record = resolveOutput(held.offered, window.display, output, kDrawn);
    if (held.output.revision == 0 || !record.sameAs(held.output)) {
        record.revision = held.output.revision + 1;
        held.output = record;
        prepared.outputChanged = true;
    }
    prepared.output = held.output;
    if (!kFits) {
        if (!caps.presentable) {
            return refuse(result::ErrorClass::Unavailable, RenderError::Device, "the adapter cannot present there");
        }
        mrhiSurfaceConfig config = mrhiDefaultSurfaceConfig();
        config.surface = held.id;
        for (std::uint32_t at = 0; at < caps.colorCount; ++at) {
            if (standardColor(caps.colors[at])) {
                config.color = caps.colors[at];
                break;
            }
        }
        config.presentMode = presentModeFor(policy, caps.presentModes);
        config.width = window.pixelSize.width;
        config.height = window.pixelSize.height;
        const mrhiResult kConfigured = mrhiDevice_ConfigureSurface(state.free(), &config);
        held.configured = kConfigured == mrhi_success;
        if (kConfigured == mrhi_errorOutOfDate) {
            // The window moved on meanwhile: the next frame tries again.
            return prepared;
        }
        if (kConfigured != mrhi_success) {
            return failed("the surface could not be configured", kConfigured);
        }
        held.outOfDate = false;
        held.asked = policy;
        held.used = policyOf(config.presentMode);
        held.size = window.pixelSize;
        held.format = config.color.format;
        prepared.reconfigured = true;
    }
    prepared.drawable = true;
    prepared.policy = held.used;
    prepared.size = held.size;
    return prepared;
}

result::Result<std::optional<std::uint64_t>> Device::acquire(std::uint64_t surface) {
    State& state = *state_;
    const auto kFound = state.surfaces.find(surface);
    if (kFound == state.surfaces.end() || !kFound->second.configured) {
        return refuse(result::ErrorClass::FailedPrecondition, RenderError::State, "no such configured surface");
    }
    mrhiResourceId image{};
    const mrhiResult kAcquired = mrhiAcquireSurfaceImage(state.free(), kFound->second.id, &image);
    switch (kAcquired) {
    case mrhi_success:
        return requestKey(image.index1, image.generation);
    case mrhi_suboptimal:
        kFound->second.outOfDate = true;
        return requestKey(image.index1, image.generation);
    case mrhi_occluded:
        return std::nullopt;
    case mrhi_errorOutOfDate:
        kFound->second.outOfDate = true;
        return std::nullopt;
    case mrhi_errorDeviceLost:
        state.lost = true;
        return std::nullopt;
    default:
        return failed("the surface's image could not be acquired", kAcquired);
    }
}

std::uint32_t Device::surfaceFormat(std::uint64_t surface) const noexcept {
    const auto kFound = state_->surfaces.find(surface);
    if (kFound == state_->surfaces.end()) {
        return mrhi_formatNone;
    }
    return kFound->second.format;
}

} // namespace rawframe::render
