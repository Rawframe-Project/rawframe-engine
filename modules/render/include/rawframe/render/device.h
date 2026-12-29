#pragma once

// The one device: Maul RHI's instance, the
// adapter chosen, and the device opened on it, owned here and lent to the
// canvas and scene renderers; nothing else holds a device. Opening is a
// request answered later, as Maul RHI answers every request, so a client
// on the web, whose answers arrive between frames, opens it the same way:
// ask, then look each frame until it is ready. Client only; a dedicated
// server links none of it.
//
// The device side of the window seam lives here too: a window's surface is made from its handle bundle, configured at
// `prepare` to the window's size and the present policy, and its image
// acquired into a frame.

#include "rawframe/composition/participant.h"
#include "rawframe/execution/executor.h"
#include "rawframe/execution/time.h"
#include "rawframe/execution/timeline.h"
#include "rawframe/render/output.h"
#include "rawframe/result/result.h"
#include "rawframe/window/handles.h"
#include "rawframe/window/surfaces.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

// Maul RHI's own; only the rendering cluster (render, render_canvas,
// render_scene) includes its headers and so can use one.
struct mrhiDevice;
struct mrhiTestDriverDef;

namespace rawframe::render {

/// Where an OpenXR runtime makes the device's Vulkan objects
/// (XR_KHR_vulkan_enable2): the runtime chooses the
/// adapter and makes the instance and the device from what the device
/// layer would make them with, and the device layer adopts both. Vulkan's
/// own objects pass as opaque pointers, so the one who makes them (the XR
/// module) and the one who uses them (this module, over Maul RHI) share no
/// header but this one. Each is asked once, in this order, while the device
/// opens.
class VulkanMaker {
public:
    VulkanMaker() = default;
    VulkanMaker(const VulkanMaker&) = delete;
    VulkanMaker& operator=(const VulkanMaker&) = delete;
    virtual ~VulkanMaker() = default;

    /// A `VkInstance` made from `createInfo`, a `VkInstanceCreateInfo`,
    /// through `getInstanceProcAddr`, the Vulkan loader's.
    [[nodiscard]] virtual result::Result<void*> instance(const void* createInfo, void* getInstanceProcAddr) = 0;
    /// The `VkPhysicalDevice` of `instance` the runtime presents from.
    [[nodiscard]] virtual result::Result<void*> physicalDevice(void* instance) = 0;
    /// A `VkDevice` made on `physicalDevice` from `createInfo`, a
    /// `VkDeviceCreateInfo`.
    [[nodiscard]] virtual result::Result<void*>
    device(void* physicalDevice, const void* createInfo, void* getInstanceProcAddr) = 0;
};

/// The bytes one frame may upload, and those its readbacks may hold, on
/// the device: a 1080p picture read back fits, and a frame's
/// textures upload within the first. Maul RHI keeps as many upload bytes
/// again for each frame in flight.
inline constexpr std::uint32_t kFrameUploadBytes = std::uint32_t{16} << 20U;
/// The UI's share of a frame's uploads, for its images, at the default. One
/// image past it takes several frames, so an editor's viewport asks for a streamed
/// picture within it, and an editor asks its device for more
/// (`DeviceSettings::frameTransferBytes`).
inline constexpr std::uint32_t kUiImageUploadBytes = kFrameUploadBytes / 4;
/// The most a device may be asked to upload a frame.
inline constexpr std::uint32_t kMostFrameTransferBytes = std::uint32_t{256} << 20U;
inline constexpr std::uint32_t kReadbackBytes = std::uint32_t{16} << 20U;
/// And what the words that the frames running tell (`Frame::told`) take of them
/// at the most, each at a 512-byte boundary.
inline constexpr std::uint32_t kWordReadbackBytes = std::uint32_t{64} << 10U;
/// What reading back a picture of `width` by `height` takes of them: 8-bit RGBA
/// rows at a 256-byte pitch, the whole at a 512-byte boundary.
[[nodiscard]] constexpr std::uint64_t pictureReadbackBytes(std::uint32_t width, std::uint32_t height) noexcept {
    const std::uint64_t kPitch = (std::uint64_t{width} * 4 + 255) / 256 * 256;
    return (kPitch * height + 511) / 512 * 512;
}

/// The buffers and the textures the device holds at once, whoever draws them:
/// what one frame draws at the most, what a scene loads ahead of it, and what a
/// cut brings in one frame while what it let go is still in use
/// (render_scene_gpu/src/together.h).
inline constexpr std::uint32_t kDeviceBuffers = 16384;
inline constexpr std::uint32_t kDeviceTextures = 6144;

/// Which adapters may serve a device.
enum class Adapters : std::uint8_t {
    /// A GPU only: a product's choice.
    Hardware,
    /// A GPU first; where there is none, a rasterizer running on the CPU. Not
    /// where there is one that makes no device: a game drawn on the processor
    /// in its place would run at a picture or two a second.
    Any,
    /// A rasterizer running on the CPU only, where one is listed: a test
    /// that needs a device slower than any GPU, the same on every machine.
    Software,
};

struct DeviceSettings {
    Adapters adapters = Adapters::Hardware;
    /// A part of the name of the adapter to open, whatever its case; where none
    /// that may serve has it, as where it is empty, the fastest kind is opened.
    /// A headset's runtime names its own.
    std::string adapter;
    /// The passes one frame may declare, and the bytes its commands may
    /// take. Every view a frame draws (a preview split four ways, a
    /// headset's eyes, the render textures) records its whole scene's
    /// passes and commands into the one frame. Plaza split four ways takes
    /// more than Maul RHI's defaults of 256 passes and 1 MiB, and at most
    /// 288 and 1.5 MiB; a scene with more draws takes more commands. A frame
    /// past either is refused with Maul RHI's capacity error.
    std::uint32_t framePasses = 512;
    std::uint32_t frameCommandBytes = std::uint32_t{4} << 20U;
    /// Who makes the Vulkan objects, when an OpenXR runtime does; the
    /// device layer makes its own when none. Outlives the device.
    VulkanMaker* vulkan = nullptr;
    /// A pipeline cache an earlier device wrote (`Device::pipelineCache`),
    /// so the driver builds the pipelines it already built from what it
    /// kept; copied by `request`. Maul RHI checks it as hostile input and
    /// uses it only when it came from the same driver, adapter and ABI
    /// version (`Device::pipelineCacheOutcome` says), never failing the
    /// device over it. At most `kMostPipelineCacheBytes`.
    std::span<const std::byte> pipelineCache;
    /// The bytes one frame may upload, and read back, `kFrameUploadBytes`
    /// to `kMostFrameTransferBytes`; Maul RHI keeps as many again for each
    /// frame in flight. What is past the default goes to the UI's images
    /// (`uiImageUploadBytes`): an editor showing a large picture each frame,
    /// and the client streaming it, ask for more.
    std::uint32_t frameTransferBytes = kFrameUploadBytes;
    /// Whose workers compile the pipelines, beside the frames, and as whom;
    /// outlives the device. Without one, or where it has fewer than two
    /// workers, each is compiled as it is asked for: a compile would hold up
    /// all else that the one worker has to do.
    execution::Executor* builders = nullptr;
    execution::OwnerId builder;
    /// Where the thread that hands frames over records what it does; outlives
    /// the device, null for nowhere.
    execution::Timeline* timeline = nullptr;
    /// Adapters without a GPU in place of the system's, for tests; outlive the
    /// device. Only a build with tests has the driver they run on.
    const mrhiTestDriverDef* tested = nullptr;
};

/// The most pipelines compiled at a time while a game plays, which has a use
/// for the processor too: two of what is not seen yet, and one that is.
inline constexpr std::size_t kMostBuildsAtOnce = 3;
/// The workers that go on reading files while all others compile
/// (`Device::compileWide`).
inline constexpr std::size_t kWorkersNotCompiling = 2;

/// The largest pipeline cache a device is handed: a driver's cache of a
/// game's few hundred pipelines takes some megabytes.
inline constexpr std::size_t kMostPipelineCacheBytes = std::size_t{64} << 20U;

/// What became of the pipeline cache a device was handed.
enum class PipelineCacheOutcome : std::uint8_t {
    /// It was handed none.
    None,
    /// The driver took it.
    Taken,
    /// Written by another version of Maul RHI or its envelope.
    OtherVersion,
    /// Written by another driver or adapter, or the driver declined it.
    OtherDriver,
    /// Damaged, or past `kMostPipelineCacheBytes`.
    Damaged,
};

/// Its name in records: none, taken, other_version, other_driver, damaged.
[[nodiscard]] std::string_view nameOf(PipelineCacheOutcome outcome) noexcept;

/// The device's Vulkan objects, borrowed for its life: what an OpenXR
/// session is bound to (`XrGraphicsBindingVulkan2KHR`).
struct VulkanObjects {
    void* instance = nullptr;
    void* physicalDevice = nullptr;
    void* device = nullptr;
    std::uint32_t queueFamily = 0;
    std::uint32_t queueIndex = 0;
};

/// The place among `names` of the first that has `part` in it, whatever the case
/// of its letters; none for an empty `part`.
[[nodiscard]] std::optional<std::size_t> adapterNamed(std::span<const std::string> names, std::string_view part);

/// What a device holds of the system's memory in blocks, for what is small, and
/// how much of it buffers and textures take. Large ones have memory of their own.
struct DeviceMemory {
    std::uint64_t bufferBlockBytes = 0;
    std::uint64_t bufferBytes = 0;
    std::uint64_t textureBlockBytes = 0;
    std::uint64_t textureBytes = 0;
};

/// The card's memory that is left for the pictures' own targets, the shadows and
/// what comes later, before any is taken ahead.
inline constexpr std::uint64_t kLeftForTargets = std::uint64_t{512} << 20U;
/// What is taken ahead at most where the driver tells no budget.
inline constexpr std::uint64_t kAheadWithoutBudget = std::uint64_t{128} << 20U;

/// How many of `bytes` may be asked for ahead on a card whose system lets this
/// process use `budget`, nought where it does not tell, of which `used` are: half
/// of what is left past `kLeftForTargets`.
[[nodiscard]] constexpr std::uint64_t
reservable(std::uint64_t bytes, std::uint64_t budget, std::uint64_t used) noexcept {
    const std::uint64_t kLeft = budget - std::min(budget, used);
    return std::min(bytes, budget == 0 ? kAheadWithoutBudget : (kLeft - std::min(kLeft, kLeftForTargets)) / 2);
}

/// What the device was opened on.
struct AdapterDescription {
    std::string name;
    /// Its driver's version as the system writes it; empty where that does not say.
    std::string driver;
    /// The PCI id of the card's maker; nought where the system hides it.
    std::uint32_t maker = 0;
    /// The names of all that could have served, the fastest kind first.
    std::vector<std::string> found;
    /// A rasterizer running on the CPU.
    bool software = false;
    /// Whether it takes BC-compressed textures (BC7 is the desktop form a
    /// cooked texture may have); asked for whenever it does.
    bool blockCompression = false;
    /// Whether it takes ASTC LDR textures (ASTC 4x4 is the phone's form),
    /// and ETC2 and EAC ones (ETC2 RGBA8, a phone's without ASTC); each
    /// asked for whenever it does.
    bool astc = false;
    bool etc2 = false;
    /// Whether it shares textures with a device in another process, the
    /// two taking turns on each; asked for whenever it does.
    bool sharedTextures = false;
    /// Whether it writes the GPU's time at a pass's start and end, which a
    /// frame that times its passes reads; asked for whenever it does.
    bool timestamps = false;
};

/// What is to be mended where an adapter cannot be used, what is easiest to first:
/// its driver, one of the two (a version that is too low is the driver's or the
/// card's), nobody can say, or the card itself.
enum class Fault : std::uint8_t {
    Driver,
    Either,
    Unknown,
    Card
};

/// An adapter that made no device, and why; also a graphics card of the system
/// that lacks what the device layer needs, where it lists rasterizers alone.
struct RefusedAdapter {
    std::string name;
    /// Its driver's version as the system writes it; empty where that does not say.
    std::string driver;
    std::string why;
    /// No graphics card: a rasterizer running on the CPU; of those left out, also
    /// what a virtual machine shows its guest.
    bool software = false;
    Fault fault = Fault::Unknown;
    /// The PCI id of the card's maker; nought where the system hides it.
    std::uint32_t maker = 0;
};

/// A texture another process shares, as its maker described it: plain
/// data, every field hostile to the importer. Its handles are the maker's
/// own (an NT handle on Windows, a file descriptor on Linux and Android, a
/// mach send right on macOS), moved into the importing process before it
/// opens the texture; `adapter` names the adapter it lives on.
struct SharedTexture {
    std::uint32_t driver = 0;
    std::array<std::uint8_t, 32> adapter{};
    std::uint32_t format = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t usage = 0;
    std::uint64_t bytes = 0;
    std::uint64_t memory = 0;
    std::uint64_t timeline = 0;
    std::uint64_t turn = 0;
    std::uint64_t id = 0;
    friend bool operator==(const SharedTexture&, const SharedTexture&) noexcept = default;
};

/// The bytes `shared` crosses between processes as: `rfshr1`, two bytes of
/// nought, then every field little-endian in its order.
[[nodiscard]] std::vector<std::byte> bytesOf(const SharedTexture& shared);
/// The description those bytes hold; none for bytes that are not one
/// whole, of the length and mark bytesOf writes.
[[nodiscard]] std::optional<SharedTexture> sharedOf(std::span<const std::byte> bytes) noexcept;
/// Closes the handles a description holds in this process: the maker's
/// once the importer has its own, the importer's once it opened them.
void closeHandles(const SharedTexture& shared) noexcept;

/// The present policies. Each falls back along its chain to what
/// the surface offers: adaptive and low-latency vsync to vsync, immediate
/// to low-latency vsync, then vsync, which every surface offers.
enum class PresentPolicy : std::uint8_t {
    Vsync,
    AdaptiveVsync,
    LowLatencyVsync,
    Immediate,
};

/// What `prepare` found for a surface this frame.
struct PreparedSurface {
    /// Whether the frame may draw to it: false while the window is hidden
    /// or without size, and while it could not be configured this frame.
    bool drawable = false;
    /// Configured again this frame: a new size, policy, or an image out of
    /// date.
    bool reconfigured = false;
    /// The policy it presents by, once configured: the one asked for, or
    /// the first of its chain the surface offers.
    PresentPolicy policy = PresentPolicy::Vsync;
    /// Its images' size.
    window::PixelSize size;
    /// Its window's HDR capability record, and whether this frame
    /// moved its revision.
    OutputRecord output;
    bool outputChanged = false;
};

/// A request of the device's, as the rendering cluster names it to find its
/// answer: Maul RHI's request id, index and generation.
[[nodiscard]] constexpr std::uint64_t requestKey(std::uint32_t index1, std::uint32_t generation) noexcept {
    return (std::uint64_t{index1} << 32U) | generation;
}

class Device;
class Builds;

/// The UI's share of `device`'s frame uploads for its images:
/// `kUiImageUploadBytes`, and all the device was given past the default.
[[nodiscard]] std::uint64_t uiImageUploadBytes(const Device& device) noexcept;

/// How long an iteration waits for the frame before it to be handed over. Past
/// that it makes none, and the next one looks again.
inline constexpr execution::MonotonicDuration kLongestHandingOver = execution::MonotonicDuration::fromMilliseconds(50);

class Device {
public:
    /// Asks for a device: an instance now, its adapters at the first
    /// `open`, which only lists those presenting to the first surface
    /// associated before it, if any.
    [[nodiscard]] static result::Result<std::unique_ptr<Device>> request(const DeviceSettings& settings);

    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;
    ~Device();

    /// Moves the opening on: true once the device is ready, false while it
    /// is still opening, and an error once it failed (`NoAdapter` when no
    /// adapter the settings allow answered). Where an adapter makes no device
    /// the next one is tried. Never waits.
    [[nodiscard]] result::Result<bool> open();

    /// Once found.
    [[nodiscard]] const std::optional<AdapterDescription>& adapter() const noexcept;
    /// Those that made no device, in the order they were tried.
    [[nodiscard]] std::span<const RefusedAdapter> refusedAdapters() const noexcept;
    /// The adapters there are that the device layer cannot use, whichever serves:
    /// their names, their drivers and what they lack.
    [[nodiscard]] std::span<const RefusedAdapter> leftOutAdapters() const noexcept;

    /// The device, once ready; for the rendering cluster only.
    [[nodiscard]] mrhiDevice* native() const noexcept;
    /// What compiles its pipelines beside the frames, once ready; none where
    /// each is compiled as it is asked for. For `createPipeline` only.
    [[nodiscard]] Builds* builds() const noexcept;
    /// Whether as many pipelines are compiled at once as there are workers but
    /// `kWorkersNotCompiling`: while nothing is drawn yet, and nothing else
    /// wants the processor as much. `kMostBuildsAtOnce` otherwise.
    void compileWide(bool wide) noexcept;
    [[nodiscard]] bool compilesWide() const noexcept;
    /// Its Vulkan objects, once ready on a Vulkan adapter; none otherwise.
    [[nodiscard]] std::optional<VulkanObjects> vulkan() const noexcept;

    /// Does `work`, the submission of a frame, on a thread of the device's own
    /// and returns at once; where there are no threads, after it. Every call
    /// that reaches the graphics library waits until it is done, so it gains the
    /// time of what follows that needs none. For the framer only.
    void beside(std::function<void()> work);
    /// Waits for the work given to `beside`, if it is not done.
    void settle() const noexcept;
    /// The same for no longer than `kLongestHandingOver`: whether it is done. For
    /// what may run on the thread the windows' messages come to: a system can hold
    /// a picture back until that thread takes one.
    [[nodiscard]] bool settleSoon() const noexcept;

    /// Whether an image made elsewhere in `vulkanFormat`, a `VkFormat`, may
    /// be adopted: 8-bit RGBA sRGB (`VK_FORMAT_R8G8B8A8_SRGB`), what the
    /// frame's picture is placed into.
    [[nodiscard]] static bool adoptable(std::uint32_t vulkanFormat) noexcept;
    /// A `VkImage` made elsewhere, an OpenXR runtime's swapchain image,
    /// adopted on a ready Vulkan device as a texture the frames draw into
    /// (`FrameTarget::images`), never destroyed here: it rests in the color
    /// attachment layout, owned by the device's queue, between the frames
    /// that use it, as Maul RHI requires. The key names it until
    /// `abandon`.
    [[nodiscard]] result::Result<std::uint64_t>
    adopt(void* image, std::uint32_t vulkanFormat, std::uint32_t width, std::uint32_t height);
    /// No longer drawn into: its texture ends, the image stays its maker's.
    void abandon(std::uint64_t texture) noexcept;
    /// An adopted texture's size, in pixels; none for a key not adopted.
    [[nodiscard]] std::optional<window::PixelSize> adoptedSize(std::uint64_t texture) const noexcept;

    /// A texture `width` by `height` (RGBA8 sRGB) another process may share,
    /// made on a ready device with the shared textures feature: the frames
    /// place their picture into it (`FrameTarget::images`), each in its
    /// turn, and hand it to the other side. The key names it until
    /// `abandon`.
    [[nodiscard]] result::Result<std::uint64_t> share(std::uint32_t width, std::uint32_t height);
    /// A shared texture described for another process, with new handles
    /// that the other process opens once and this one closes after
    /// (`closeHandles`); in its maker's turn only.
    [[nodiscard]] result::Result<SharedTexture> describe(std::uint64_t texture);
    /// A texture another process shares opened here, sampled and a copy
    /// source, its handles still the caller's to close; refused for a
    /// description another driver or adapter made, or one this device has
    /// opened already. The key names it until `abandon`.
    [[nodiscard]] result::Result<std::uint64_t> openShared(const SharedTexture& shared);
    /// Whether a shared texture is this side's turn, the other side's work
    /// on it done: a frame uses it only then, so it never waits on the
    /// other process.
    [[nodiscard]] bool sharedReady(std::uint64_t texture) const noexcept;
    /// Whether a key names a shared texture, made here or opened.
    [[nodiscard]] bool shared(std::uint64_t texture) const noexcept;
    /// A shared texture handed to the other side by the next frame made,
    /// though nothing in it uses the texture: an editor gives back the
    /// picture it showed once it shows a newer one. Asked once however
    /// often; one not this side's when that frame is made is let go.
    void handOver(std::uint64_t texture);
    /// Those asked, in order, for the framer: it hands them over in the
    /// frame it makes and, once that frame is submitted, says how many of
    /// the first it took.
    [[nodiscard]] std::span<const std::uint64_t> handingOver() const noexcept;
    void handedOver(std::size_t count) noexcept;

    /// The samples a pixel the adapter renders `format`, a Maul RHI format,
    /// with, as Maul RHI's mask: the bit worth n set when n samples are;
    /// nought before the device is ready. For the rendering cluster
    /// only.
    [[nodiscard]] std::uint8_t sampleCounts(std::uint32_t format) const noexcept;

    /// Takes every answer the device has for its requests (a frame done, a
    /// pipeline made, a readback ready) and keeps each until its asker takes
    /// it: one queue, several clients. Once a frame, and before looking for
    /// an answer.
    void pump();
    /// The answer to `request`, taken: success, or the error that ended it;
    /// none while it is owed.
    [[nodiscard]] std::optional<result::Status> answer(std::uint64_t request);
    /// Whether a pipeline asked for by `createPipeline` is still compiled, as
    /// far as the last `pump` knows: a frame made meanwhile may lack what is
    /// drawn with it, so it does not stand for the ones after it.
    [[nodiscard]] bool compiling() const noexcept;
    /// How many are, and how many came of it so far, refused ones too.
    [[nodiscard]] std::uint32_t pipelinesOpen() const noexcept;
    [[nodiscard]] std::uint64_t pipelinesCome() const noexcept;
    /// Notes a pipeline's request, for `createPipeline` only.
    void compiles(std::uint64_t request);
    /// Whether the device was lost: the terminal failure of
    /// presentation in generation 1.
    [[nodiscard]] bool lost() const noexcept;

    /// Asks the system for room for textures of `bytes` in all, those there
    /// counted, before they come: it takes tens of milliseconds at once, so
    /// before the first picture. As much of it as is `reservable`: whatever finds
    /// no room there has some made as it comes. Meshes ask for theirs themselves.
    void reserve(std::uint64_t bytes) noexcept;
    /// How the memory it holds in blocks stands now.
    [[nodiscard]] DeviceMemory memory() const noexcept;

    /// The bytes one frame may upload, as its settings asked.
    [[nodiscard]] std::uint32_t frameTransferBytes() const noexcept;
    /// The bytes one frame may read back: as many, at least
    /// `kReadbackBytes`.
    [[nodiscard]] std::uint32_t readbackBytes() const noexcept;

    /// The driver's pipeline cache as it is now, in Maul RHI's checked
    /// envelope, for a later device's `DeviceSettings::pipelineCache`; an
    /// error before the device is ready, or when the driver cannot write
    /// it or it is past `kMostPipelineCacheBytes`.
    [[nodiscard]] result::Result<std::vector<std::byte>> pipelineCache() const;
    /// What became of the cache the settings handed, once ready; `None`
    /// before.
    [[nodiscard]] PipelineCacheOutcome pipelineCacheOutcome() const noexcept;

    /// Makes a surface from a window's handle bundle, the seam's one
    /// crossing for its generation; the key names it from then on. One
    /// made before the first `open` chooses the adapter.
    [[nodiscard]] result::Result<std::uint64_t> associate(const window::HandleBundle& bundle);
    /// Ends a surface: its configuration, then it. Its images are retired
    /// after the frames that used them.
    void release(std::uint64_t surface) noexcept;
    /// Whether `prepare` would find the surface as `state` and `policy` ask,
    /// with nothing to read or configure; one that is not shown has nothing.
    [[nodiscard]] bool
    fits(std::uint64_t surface, const window::SurfaceState& state, PresentPolicy policy) const noexcept;
    /// The `prepare` for one surface, once a frame before a frame
    /// draws to it: configured again when its window's size, the policy,
    /// or an image out of date says so, at most once a frame.
    /// Its HDR capability record is derived again each time, from what the
    /// surface offers (read again when it is configured or its display's
    /// facts change) and the display's facts, `output` resolved against it.
    [[nodiscard]] result::Result<PreparedSurface> prepare(std::uint64_t surface,
                                                          const window::SurfaceState& state,
                                                          PresentPolicy policy,
                                                          OutputMode output = OutputMode::SdrSrgb);
    /// In an open frame: the surface's next image as the frame's resource,
    /// named as `requestKey` names ids, presented when the frame is
    /// submitted; none when it has none this frame (hidden, or out of date,
    /// which the next `prepare` mends). For the rendering cluster only.
    [[nodiscard]] result::Result<std::optional<std::uint64_t>> acquire(std::uint64_t surface);
    /// A prepared surface's format, as Maul RHI names it; for the
    /// rendering cluster's pipelines only.
    [[nodiscard]] std::uint32_t surfaceFormat(std::uint64_t surface) const noexcept;

    struct State;

private:
    explicit Device(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

/// The process's one device as the rendering cluster reaches it:
/// the device participant (registrar.h) asks for it, opens it, and lends
/// it once it is ready. One thread uses it at a time, so it is for the Host's
/// `present` phase alone.
class DeviceHolder {
public:
    DeviceHolder() = default;
    DeviceHolder(const DeviceHolder&) = delete;
    DeviceHolder& operator=(const DeviceHolder&) = delete;
    virtual ~DeviceHolder() = default;

    /// The device, ready and not lost; none while it opens, when the
    /// process asked for none, and once it failed or was lost.
    [[nodiscard]] virtual Device* ready() noexcept = 0;
    /// Why no device could be had, once one was asked for and none came;
    /// none before, while it opens, and once it is ready.
    [[nodiscard]] virtual std::optional<std::string> failure() const = 0;
    /// The device drew and can no more, for `why` and by that `fault`: the program
    /// ends, and tells the person where its settings ask for it
    /// (`render.unavailable_says`).
    virtual void stopped(std::string why, Fault fault) noexcept = 0;
    /// The process's windows as they were when this frame was taken over from
    /// the program; none without windows. What draws reads them here and never
    /// from the program, which goes on changing them.
    [[nodiscard]] virtual std::span<const window::SurfaceState> windows() const noexcept = 0;
    /// The `prepare` for a window's surface, by the process's
    /// present policy: the surface and what was found, or none while the
    /// window has no surface on the device. Once a frame, before drawing.
    [[nodiscard]] virtual std::optional<std::pair<std::uint64_t, PreparedSurface>>
    prepare(window::WindowId window) noexcept = 0;
};

inline constexpr composition::Capability<DeviceHolder> kDevice{"rawframe.render.device"};

} // namespace rawframe::render
