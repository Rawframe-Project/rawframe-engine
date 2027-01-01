// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A Vulkan device: opened with the floor's features and the granted
// ones, a queue per family its passes run on (vulkan_frame.h's lanes),
// and a timeline semaphore for the frames. The memory
// a declared resource takes is read from the create info alone (Vulkan
// 1.3's device memory requirements). Buffers, textures, views and
// samplers are made in device-local memory, query sets as query pools;
// shader modules and pipelines are made at the call; configured
// surfaces get swapchains (vulkan_swapchain.c). Frames run.

#include "vulkan_device.h"

#include "allocator.h"
#include "command.h"
#include "invariant.h"
#include "vulkan_adapter.h"
#include "vulkan_frame.h"
#include "vulkan_heap.h"
#include "vulkan_label.h"
#include "vulkan_layout.h"
#include "vulkan_object.h"
#include "vulkan_pipeline.h"
#include "vulkan_recipe.h"
#include "vulkan_refusal.h"
#include "vulkan_resource.h"
#include "vulkan_shared.h"
#include "vulkan_swapchain.h"
#include "vulkan_timing.h"

#include "maul-rhi/vulkan.h"

#include <stdalign.h>
#include <stdckdint.h>
#include <string.h>

typedef struct VulkanDevice
{
    mrhiAllocator allocator;
    const mrhiVulkan* vulkan;
    mrhiVulkanDevice api;
    VkPhysicalDevice physical;
    VkDevice device;
    // The graphics queue and family, which present and take native
    // passes; by pass class, the family of the class's own queue
    // (UINT32_MAX for none) and the queue its lane runs on; and the
    // families buffers and images are shared by.
    VkQueue queue;
    uint32_t family;
    uint32_t families[MRHI_PASS_CLASSES];
    VkQueue queues[MRHI_PASS_CLASSES];
    mrhiVulkanSharing sharing;
    // Its value is the last frame finished.
    VkSemaphore timeline;
    VkFormat depthStencil;
    // The alignment every placement in the frame's memory keeps, so that
    // buffers and images may lie side by side.
    VkDeviceSize granularity;
    // The unit mapped memory is invalidated in.
    VkDeviceSize atom;
    // The memory types allocated lazily, where a tile GPU keeps
    // transient targets on chip.
    uint32_t lazyTypes;
    double timestampPeriod;
    // Made elsewhere and adopted: never destroyed here.
    bool adopted;
    size_t bytes;
    mrhiVulkanMemory memory;
    mrhiVulkanViews views;
    mrhiVulkanObjects objects;
    mrhiVulkanPipelines pipelines;
    mrhiVulkanHeaps heaps;
    mrhiVulkanFrames frames;
    mrhiVulkanSwapchains swapchains;
    // Its sharing, read when it is granted shared_textures.
    mrhiVulkanShares shares;
    // Its timed presents, none unless it is granted present_timing.
    mrhiVulkanTiming timing;
} VulkanDevice;

static void Destroy(void* self)
{
    VulkanDevice* device = self;
    // Nothing runs once a device is destroyed; a lost device answers at
    // once.
    (void)device->api.vkDeviceWaitIdle(device->device);
    mrhiVulkanCloseViews(&device->views);
    mrhiVulkanSwapchainsDestroy(&device->swapchains);
    // The core has destroyed every object, which retires with the frames.
    mrhiVulkanFramesDestroy(&device->frames);
    mrhiVulkanPipelinesDestroy(&device->pipelines);
    mrhiVulkanHeapsEnd(&device->heaps);
    mrhiVulkanMemoryDestroy(&device->memory);
    device->api.vkDestroySemaphore(device->device, device->timeline, nullptr);
    if (!device->adopted)
    {
        device->api.vkDestroyDevice(device->device, nullptr);
    }
    mrhiAllocator allocator = device->allocator;
    mrhiRelease(&allocator, device, device->bytes, alignof(VulkanDevice));
}

static mrhiResult CreateSampler(void* self, const mrhiSamplerDef* def, uint64_t* handleOut)
{
    VulkanDevice* device = self;
    return mrhiVulkanCreateSampler(&device->objects, def, handleOut);
}

static void DestroySampler(void* self, uint64_t handle)
{
    VulkanDevice* device = self;
    mrhiVulkanRetireLater(&device->frames, mrhiVulkanRetiredSampler, handle);
}

static mrhiResult CreateHeap(void* self, const mrhiHeapDef* def, uint64_t* handleOut)
{
    VulkanDevice* device = self;
    mrhiResult status = mrhiVulkanCreateHeap(&device->heaps, handleOut);
    if (status == mrhi_success)
    {
        mrhiVulkanName(&device->api, device->device, VK_OBJECT_TYPE_DESCRIPTOR_SET,
                       MRHI_VULKAN_HANDLE(mrhiVulkanHeapSet(&device->heaps, *handleOut)),
                       def->label, def->labelLength);
    }
    return status;
}

static void DestroyHeap(void* self, uint64_t handle)
{
    VulkanDevice* device = self;
    mrhiVulkanRetireLater(&device->frames, mrhiVulkanRetiredHeap, handle);
}

static void WriteHeapEntry(void* self, uint64_t heap, uint32_t index,
                           const mrhiDriverHeapEntry* entry)
{
    const VulkanDevice* device = self;
    mrhiVulkanWriteHeapEntry(&device->heaps, heap, index, entry);
}

static void WriteHeapSampler(void* self, uint64_t heap, uint32_t index, uint64_t sampler)
{
    const VulkanDevice* device = self;
    mrhiVulkanWriteHeapSampler(&device->heaps, heap, index, sampler);
}

static mrhiResult CreateQuerySet(void* self, const mrhiQuerySetDef* def, uint64_t* handleOut)
{
    VulkanDevice* device = self;
    return mrhiVulkanCreateQuerySet(&device->objects, def, handleOut);
}

static void DestroyQuerySet(void* self, uint64_t handle)
{
    VulkanDevice* device = self;
    mrhiVulkanRetireLater(&device->frames, mrhiVulkanRetiredQuerySet, handle);
}

static mrhiResult CreateBuffer(void* self, const mrhiBufferDef* def, uint64_t* handleOut)
{
    VulkanDevice* device = self;
    return mrhiVulkanCreateBuffer(&device->objects, def, handleOut);
}

static void DestroyBuffer(void* self, uint64_t handle)
{
    VulkanDevice* device = self;
    mrhiVulkanRetireLater(&device->frames, mrhiVulkanRetiredBuffer, handle);
}

static mrhiResult CreateTexture(void* self, const mrhiTextureDef* def, uint64_t* handleOut)
{
    VulkanDevice* device = self;
    return (def->usage & mrhi_textureShared) != 0
               ? mrhiVulkanMakeShared(&device->objects, &device->shares, def, handleOut)
               : mrhiVulkanCreateTexture(&device->objects, def, handleOut);
}

static void DestroyTexture(void* self, uint64_t handle)
{
    VulkanDevice* device = self;
    // The program may destroy an image of its own once the frames that use
    // it have finished, before the texture retires. A frame open now keeps
    // no view of it either.
    mrhiVulkanTexture* texture = &device->objects.textures[handle - 1];
    texture->ended = true;
    if (texture->adopted)
    {
        mrhiVulkanDropViews(&device->views, texture->number, false);
    }
    mrhiVulkanRetireLater(&device->frames, mrhiVulkanRetiredTexture, handle);
}

static mrhiResult CreateView(void* self, uint64_t texture, const mrhiViewDef* def,
                             uint64_t* handleOut)
{
    VulkanDevice* device = self;
    return mrhiVulkanCreateView(&device->objects, texture, def, handleOut);
}

static void DestroyView(void* self, uint64_t handle)
{
    VulkanDevice* device = self;
    mrhiVulkanRetireLater(&device->frames, mrhiVulkanRetiredView, handle);
}

static void TextureMemory(const void* self, const mrhiTextureDef* def, uint64_t* bytesOut,
                          uint64_t* alignmentOut)
{
    const VulkanDevice* device = self;
    mrhiVulkanImage image;
    mrhiVulkanImageOf(def, device->depthStencil, &device->sharing, &image);
    const VkDeviceImageMemoryRequirements query = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_IMAGE_MEMORY_REQUIREMENTS,
        .pCreateInfo = &image.info,
    };
    VkMemoryRequirements2 needs = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
    device->api.vkGetDeviceImageMemoryRequirements(device->device, &query, &needs);
    bool onChip = (def->usage & mrhi_textureTransient) != 0 &&
                  (needs.memoryRequirements.memoryTypeBits & device->lazyTypes) != 0;
    VkDeviceSize alignment = needs.memoryRequirements.alignment;
    *bytesOut = onChip ? 0 : needs.memoryRequirements.size;
    *alignmentOut = alignment > device->granularity ? alignment : device->granularity;
}

static void BufferMemory(const void* self, const mrhiBufferDef* def, uint64_t* bytesOut,
                         uint64_t* alignmentOut)
{
    const VulkanDevice* device = self;
    const VkBufferCreateInfo info = mrhiVulkanBufferOf(def, &device->sharing);
    const VkDeviceBufferMemoryRequirements query = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_BUFFER_MEMORY_REQUIREMENTS,
        .pCreateInfo = &info,
    };
    VkMemoryRequirements2 needs = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
    device->api.vkGetDeviceBufferMemoryRequirements(device->device, &query, &needs);
    VkDeviceSize alignment = needs.memoryRequirements.alignment;
    *bytesOut = needs.memoryRequirements.size;
    *alignmentOut = alignment > device->granularity ? alignment : device->granularity;
}

static uint8_t* UploadRegion(void* self, uint32_t region)
{
    const VulkanDevice* device = self;
    MRHI_ASSERT(region < device->frames.slotCount);
    return device->frames.slots[region].stagingBytes;
}

static mrhiResult ReserveMemory(void* self, uint64_t bufferBytes, uint64_t textureBytes)
{
    VulkanDevice* device = self;
    const uint64_t bytes[2] = {
        [mrhiVulkanBuffers] = bufferBytes,
        [mrhiVulkanTextures] = textureBytes,
    };
    return mrhiVulkanKeepBlocks(&device->memory, bytes);
}

// The kernel that guards dispatches was made with the device, and draws need
// none.
static mrhiResult PrepareIndirect(void* self, bool dispatches, bool draws)
{
    (void)self;
    (void)dispatches;
    (void)draws;
    return mrhi_success;
}

static void DeviceMemory(void* self, mrhiDeviceMemory* memoryOut)
{
    const VulkanDevice* device = self;
    mrhiVulkanReportMemory(&device->memory, memoryOut);
    for (uint32_t i = 0; i < device->frames.slotCount; ++i)
    {
        mrhiCountBlocks(&device->frames.slots[i].transients.blocks, memoryOut);
    }
}

static mrhiResult ExportTexture(void* self, uint64_t texture, mrhiSharedTexture* sharedOut)
{
    const VulkanDevice* device = self;
    return mrhiVulkanExportShared(&device->objects, &device->shares, texture, sharedOut);
}

static mrhiResult ImportTexture(void* self, const mrhiSharedTexture* shared,
                                const mrhiTextureDef* def, uint64_t* handleOut)
{
    VulkanDevice* device = self;
    return mrhiVulkanImportShared(&device->objects, &device->shares, shared, def, handleOut);
}

MRHI_NODISCARD static bool SharedReady(void* self, uint64_t texture, uint64_t value)
{
    const VulkanDevice* device = self;
    return mrhiVulkanSharedReady(&device->objects, texture, value);
}

static double TimestampPeriod(void* self)
{
    const VulkanDevice* device = self;
    return device->timestampPeriod;
}

static void LossReport(void* self, mrhiDeviceLossReport* reportOut)
{
    (void)self;
    static const char message[] = "Vulkan reported VK_ERROR_DEVICE_LOST";
    *reportOut = (mrhiDeviceLossReport){.messageLength = sizeof(message) - 1};
    memcpy(reportOut->message, message, sizeof(message) - 1);
}

static mrhiResult ConfigureSurface(void* self, uint64_t surface, const mrhiSurfaceConfig* config,
                                   uint64_t oldSwapchain, uint64_t* swapchainOut)
{
    VulkanDevice* device = self;
    // The core configures only surfaces the adapter presents to, which
    // needs VK_KHR_swapchain, enabled wherever it is offered.
    MRHI_ASSERT(device->api.vkCreateSwapchainKHR != nullptr);
    static_assert(sizeof(VkSurfaceKHR) == sizeof(uint64_t), "a handle holds a surface");
    VkSurfaceKHR handle;
    memcpy((void*)&handle, &surface, sizeof(surface));
    mrhiResult status =
        mrhiVulkanConfigure(&device->swapchains, handle, config, oldSwapchain, swapchainOut);
    // The old swapchain's presents are never reported once it retires.
    if (oldSwapchain != 0 && *swapchainOut != oldSwapchain)
    {
        mrhiVulkanEndTiming(&device->timing, oldSwapchain);
    }
    return status;
}

static void UnconfigureSurface(void* self, uint64_t swapchain)
{
    VulkanDevice* device = self;
    mrhiVulkanEndTiming(&device->timing, swapchain);
    mrhiVulkanUnconfigure(&device->swapchains, swapchain);
}

static mrhiResult AcquireImage(void* self, uint64_t swapchain, uint64_t* imageOut)
{
    VulkanDevice* device = self;
    return mrhiVulkanAcquire(&device->swapchains, swapchain, imageOut);
}

static void ReleaseImage(void* self, uint64_t swapchain, uint64_t image)
{
    VulkanDevice* device = self;
    mrhiVulkanGiveBack(&device->swapchains, swapchain, image);
}

static mrhiResult CreateShader(void* self, const mrhiShaderDef* def, const mrhiContainer* container,
                               uint64_t* handleOut)
{
    VulkanDevice* device = self;
    return mrhiVulkanCreateShader(&device->pipelines, def, container, handleOut);
}

static void DestroyShader(void* self, uint64_t handle)
{
    VulkanDevice* device = self;
    mrhiVulkanDestroyShader(&device->pipelines, handle);
}

static mrhiResult CreateCompute(void* self, const mrhiDriverComputePipeline* pipeline, uint64_t tag,
                                uint64_t* handleOut)
{
    VulkanDevice* device = self;
    return mrhiVulkanCreateCompute(&device->pipelines, pipeline, tag, handleOut);
}

static mrhiResult CreateGraphics(void* self, const mrhiDriverGraphicsPipeline* pipeline,
                                 uint64_t tag, uint64_t* handleOut)
{
    VulkanDevice* device = self;
    return mrhiVulkanCreateGraphics(&device->pipelines, pipeline, tag, handleOut);
}

static mrhiResult BuildPipeline(void* self, uint64_t handle,
                                const mrhiDriverComputePipeline* compute,
                                const mrhiDriverGraphicsPipeline* graphics)
{
    VulkanDevice* device = self;
    return mrhiVulkanBuild(&device->pipelines, handle, compute, graphics);
}

static void DestroyPipeline(void* self, uint64_t handle)
{
    VulkanDevice* device = self;
    mrhiVulkanForgetPipeline(&device->pipelines, handle);
    mrhiVulkanRetireLater(&device->frames, mrhiVulkanRetiredPipeline, handle);
}

MRHI_NODISCARD static bool ImportPipelineCache(void* self, const void* bytes, size_t size)
{
    VulkanDevice* device = self;
    return mrhiVulkanImportCache(&device->pipelines, bytes, size);
}

static size_t ExportPipelineCache(void* self, void* bytes, size_t capacity)
{
    VulkanDevice* device = self;
    return mrhiVulkanExportCache(&device->pipelines, bytes, capacity);
}

// Finished pipelines, then finished frames.
static size_t Poll(void* self, mrhiDriverEvent* events, size_t capacity)
{
    VulkanDevice* device = self;
    size_t moved = mrhiVulkanPollPipelines(&device->pipelines, events, capacity);
    return moved + mrhiVulkanPollFrames(&device->frames, events + moved, capacity - moved);
}

static mrhiResult SubmitFrame(void* self, const mrhiDriverFrame* frame, uint64_t tag,
                              mrhiDiagnosticCode* budgetOut)
{
    VulkanDevice* device = self;
    mrhiResult status = mrhiVulkanSubmit(&device->frames, frame, tag, budgetOut);
    if (status == mrhi_success)
    {
        mrhiVulkanKeepTimed(&device->timing, frame, tag, device->frames.submitted);
    }
    return status;
}

static size_t PresentTimes(void* self, mrhiDriverPresentTime* times, size_t capacity)
{
    VulkanDevice* device = self;
    // A lost device's times are the core's to answer.
    return device->frames.lost
               ? 0
               : mrhiVulkanAnswerTimed(&device->timing, device->frames.finished, times, capacity);
}

MRHI_NODISCARD static bool WaitFrame(void* self, uint64_t tag, uint64_t timeoutNs)
{
    VulkanDevice* device = self;
    return mrhiVulkanWaitFrame(&device->frames, tag, timeoutNs);
}

static const mrhiDeviceDriverVtable s_vtable = {
    .spiVersion = MRHI_SPI_VERSION,
    .size = sizeof(mrhiDeviceDriverVtable),
    .destroy = Destroy,
    .createSampler = CreateSampler,
    .destroySampler = DestroySampler,
    .createBuffer = CreateBuffer,
    .destroyBuffer = DestroyBuffer,
    .createTexture = CreateTexture,
    .destroyTexture = DestroyTexture,
    .createView = CreateView,
    .destroyView = DestroyView,
    .configureSurface = ConfigureSurface,
    .unconfigureSurface = UnconfigureSurface,
    .createShader = CreateShader,
    .destroyShader = DestroyShader,
    .createComputePipeline = CreateCompute,
    .createGraphicsPipeline = CreateGraphics,
    .buildPipeline = BuildPipeline,
    .destroyPipeline = DestroyPipeline,
    .lossReport = LossReport,
    .acquireImage = AcquireImage,
    .releaseImage = ReleaseImage,
    .createQuerySet = CreateQuerySet,
    .destroyQuerySet = DestroyQuerySet,
    .createHeap = CreateHeap,
    .destroyHeap = DestroyHeap,
    .writeHeapEntry = WriteHeapEntry,
    .writeHeapSampler = WriteHeapSampler,
    .exportTexture = ExportTexture,
    .importTexture = ImportTexture,
    .sharedReady = SharedReady,
    .presentTimes = PresentTimes,
    .timestampPeriod = TimestampPeriod,
    .importPipelineCache = ImportPipelineCache,
    .exportPipelineCache = ExportPipelineCache,
    .textureMemory = TextureMemory,
    .bufferMemory = BufferMemory,
    .uploadRegion = UploadRegion,
    .reserveMemory = ReserveMemory,
    .prepareIndirect = PrepareIndirect,
    .deviceMemory = DeviceMemory,
    .submitFrame = SubmitFrame,
    .poll = Poll,
    .waitFrame = WaitFrame,
};

// Reads what the device keeps of its physical device: the timestamp
// period, the granularity, the lazily allocated types, the depth and
// stencil format.
static void ReadPhysical(VulkanDevice* device, VkPhysicalDeviceMemoryProperties* memoryOut)
{
    const mrhiVulkan* vulkan = device->vulkan;
    VkPhysicalDeviceVulkan13Properties properties13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES};
    VkPhysicalDeviceVulkan11Properties properties11 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES, .pNext = &properties13};
    VkPhysicalDeviceProperties2 properties = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &properties11};
    vulkan->vkGetPhysicalDeviceProperties2(device->physical, &properties);
    device->timestampPeriod = (double)properties.properties.limits.timestampPeriod;
    device->granularity = properties.properties.limits.bufferImageGranularity;
    device->objects.maxAnisotropy = properties.properties.limits.maxSamplerAnisotropy;
    device->pipelines.properties = properties.properties;
    // A buffer needs an allocation as large.
    VkDeviceSize largest = properties13.maxBufferSize < properties11.maxMemoryAllocationSize
                               ? properties13.maxBufferSize
                               : properties11.maxMemoryAllocationSize;
    device->sharing.vertexRoom = mrhiVertexRoomOf(properties.properties.vendorID, largest);
    device->atom = properties.properties.limits.nonCoherentAtomSize;
    *memoryOut = (VkPhysicalDeviceMemoryProperties){0};
    vulkan->vkGetPhysicalDeviceMemoryProperties(device->physical, memoryOut);
    for (uint32_t i = 0; i < memoryOut->memoryTypeCount; ++i)
    {
        bool lazy = (memoryOut->memoryTypes[i].propertyFlags &
                     VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT) != 0;
        device->lazyTypes |= lazy ? 1u << i : 0u;
    }
    device->depthStencil = mrhiVulkanDepthStencil(vulkan, device->physical);
}

// Makes the device, its queue and its timeline.
// The VkDevice a def adopts (mrhiDeviceVulkanAdopt), or none.
static VkDevice AdoptedOf(const mrhiDeviceDef* def)
{
    for (const mrhiChain* node = def->next; node != nullptr; node = node->next)
    {
        if (node->type == mrhi_structDeviceVulkanAdopt)
        {
            return (VkDevice)((const mrhiDeviceVulkanAdopt*)node)->device;
        }
    }
    return VK_NULL_HANDLE;
}

static VkResult Open(VulkanDevice* device, const mrhiDeviceDef* def, mrhiDeviceRefusal* refusal)
{
    mrhiVulkanRecipe recipe;
    mrhiResult composed =
        mrhiVulkanComposeDevice(device->vulkan, &device->allocator, device->physical, def, &recipe);
    if (composed != mrhi_success)
    {
        mrhiRefusePart(refusal,
                       composed == mrhi_errorCapacity ? mrhi_refusedHostMemory : mrhi_refusedOpen,
                       0, 0);
        return composed == mrhi_errorCapacity ? VK_ERROR_OUT_OF_HOST_MEMORY
                                              : VK_ERROR_INITIALIZATION_FAILED;
    }
    uint32_t family = device->families[mrhi_passGraphics];
    device->family = family;
    device->swapchains.mutableFormat = recipe.mutableFormat;
    bool swapchain = recipe.swapchain;
    // A device made elsewhere from this recipe is adopted, never made or
    // destroyed here.
    device->adopted = AdoptedOf(def) != VK_NULL_HANDLE;
    VkResult result = VK_SUCCESS;
    if (device->adopted)
    {
        device->device = AdoptedOf(def);
    }
    else
    {
        result = mrhiVulkanTook(device->vulkan->vkCreateDevice(device->physical, &recipe.info,
                                                               nullptr, &device->device),
                                refusal, mrhi_refusedOpen, 0);
    }
    mrhiVulkanEndRecipe(&device->allocator, &recipe);
    if (result != VK_SUCCESS)
    {
        return result;
    }
    bool shares = def->features.sharedTextures;
    bool timing = def->features.presentTiming;
    if (!mrhiLoadVulkanDevice(device->vulkan, device->device, swapchain, timing, &device->api) ||
        (shares &&
         !mrhiVulkanLoadSharing(device->vulkan, device->physical, device->device, &device->shares)))
    {
        PFN_vkDestroyDevice destroy = device->api.vkDestroyDevice;
        if (destroy != nullptr && !device->adopted)
        {
            destroy(device->device, nullptr);
        }
        mrhiRefusePart(refusal, mrhi_refusedOpen, 0, 0);
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    device->api.vkGetDeviceQueue(device->device, family, 0, &device->queue);
    for (uint32_t c = 0; c < MRHI_PASS_CLASSES; ++c)
    {
        device->queues[c] = device->queue;
        if (device->families[c] != UINT32_MAX)
        {
            device->api.vkGetDeviceQueue(device->device, device->families[c], 0,
                                         &device->queues[c]);
        }
    }
    mrhiVulkanName(&device->api, device->device, VK_OBJECT_TYPE_DEVICE,
                   MRHI_VULKAN_DISPATCHABLE(device->device), def->label, def->labelLength);
    const VkSemaphoreTypeCreateInfo timeline = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
        .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
    };
    const VkSemaphoreCreateInfo semaphore = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
        .pNext = &timeline,
    };
    result = mrhiVulkanTook(
        device->api.vkCreateSemaphore(device->device, &semaphore, nullptr, &device->timeline),
        refusal, mrhi_refusedQueue, 0);
    if (result != VK_SUCCESS && !device->adopted)
    {
        device->api.vkDestroyDevice(device->device, nullptr);
    }
    return result;
}

// Sets up the memory and the object tables in the device's block, all
// entries empty.
static void PlaceTables(VulkanDevice* device, const mrhiVulkanLayout* at,
                        const mrhiDeviceBudgets* limits,
                        const VkPhysicalDeviceMemoryProperties* properties)
{
    unsigned char* block = (unsigned char*)device;
    memset(block + sizeof(VulkanDevice), 0, at->layout.size - sizeof(VulkanDevice));
    mrhiVulkanMemoryInit(&device->memory, &device->api, device->device, properties,
                         (mrhiVulkanPool*)(block + at->pools),
                         (mrhiVulkanBlock*)(block + at->blocks), at->blockCount,
                         (mrhiTlsfNode*)(block + at->nodes), at->nodeCount);
    mrhiVulkanObjects* objects = &device->objects;
    objects->api = &device->api;
    objects->device = device->device;
    objects->memory = &device->memory;
    objects->depthStencil = device->depthStencil;
    objects->sharing = &device->sharing;
    objects->buffers = (mrhiVulkanBuffer*)(block + at->buffers);
    objects->textures = (mrhiVulkanTexture*)(block + at->textures);
    objects->frameViews = &device->views;
    objects->views = (mrhiVulkanObjectView*)(block + at->views);
    objects->samplers = (VkSampler*)(block + at->samplers);
    objects->querySets = (mrhiVulkanQuerySet*)(block + at->querySets);
    uint32_t* slots = (uint32_t*)(block + at->slots);
    mrhiVulkanSlotsInit(&objects->bufferSlots, slots, limits->buffers);
    slots += limits->buffers;
    mrhiVulkanSlotsInit(&objects->textureSlots, slots, limits->textures);
    slots += limits->textures;
    mrhiVulkanSlotsInit(&objects->viewSlots, slots, limits->views);
    slots += limits->views;
    mrhiVulkanSlotsInit(&objects->samplerSlots, slots, limits->samplers);
    slots += limits->samplers;
    mrhiVulkanSlotsInit(&objects->querySetSlots, slots, limits->querySets);
    slots += limits->querySets;
    mrhiVulkanPipelines* pipelines = &device->pipelines;
    pipelines->allocator = &device->allocator;
    pipelines->api = &device->api;
    pipelines->device = device->device;
    pipelines->depthStencil = device->depthStencil;
    pipelines->shaders = (VkShaderModule*)(block + at->shaders);
    pipelines->pipelines = (mrhiVulkanPipeline*)(block + at->pipelines);
    pipelines->pending = (mrhiDriverEvent*)(block + at->pending);
    pipelines->pendingHandles = (uint64_t*)(block + at->pendingHandles);
    pipelines->constants = (mrhiVulkanConstant*)(block + at->constants);
    mrhiVulkanSlotsInit(&pipelines->shaderSlots, slots, limits->shaders);
    slots += limits->shaders;
    mrhiVulkanSlotsInit(&pipelines->pipelineSlots, slots, limits->pipelines);
    slots += limits->pipelines;
    mrhiVulkanHeaps* heaps = &device->heaps;
    heaps->api = &device->api;
    heaps->device = device->device;
    heaps->objects = objects;
    heaps->heaps = (mrhiVulkanHeap*)(block + at->heaps);
    mrhiVulkanSlotsInit(&heaps->heapSlots, slots, limits->heaps);
}

// Sets up the swapchains over their tables in the device's block.
static void PlaceSwapchains(VulkanDevice* device, const mrhiVulkanLayout* at, uint32_t surfaces)
{
    unsigned char* block = (unsigned char*)device;
    bool mutableFormat = device->swapchains.mutableFormat;
    device->swapchains = (mrhiVulkanSwapchains){
        .vulkan = device->vulkan,
        .api = &device->api,
        .physical = device->physical,
        .device = device->device,
        .queue = device->queue,
        .timeline = device->timeline,
        .mutableFormat = mutableFormat,
        .depthStencil = device->depthStencil,
        .views = &device->views,
        .slots = (mrhiVulkanSwapchain*)(block + at->swapchains),
        .capacity = surfaces,
        .waits = (VkSemaphoreSubmitInfo*)(block + at->waits),
        .signals = (VkSemaphoreSubmitInfo*)(block + at->signals),
        .presentChains = (VkSwapchainKHR*)(block + at->presentChains),
        .presentImages = (uint32_t*)(block + at->presentImages),
        .presentWaits = (VkSemaphore*)(block + at->presentWaits),
        .presentResults = (VkResult*)(block + at->presentResults),
        .presentSlots = (uint32_t*)(block + at->presentSlots),
        .presentIds = (uint64_t*)(block + at->presentIds),
        .presentTimings = (VkPresentTimingInfoEXT*)(block + at->presentTimings),
    };
}

// Sets up the kept views over their tables in the device's block.
static void PlaceViews(VulkanDevice* device, const mrhiVulkanLayout* at)
{
    unsigned char* block = (unsigned char*)device;
    uint32_t buckets = mrhiVulkanViewBuckets(at->keptViewCount);
    device->views = (mrhiVulkanViews){
        .api = &device->api,
        .device = device->device,
        .depthStencil = device->depthStencil,
        .entries = (mrhiVulkanView*)(block + at->keptViews),
        .capacity = at->keptViewCount,
        .byShape = (uint32_t*)(block + at->viewBuckets),
        .byImage = (uint32_t*)(block + at->viewBuckets) + buckets,
        .bucketCount = buckets,
    };
    memset(device->views.byShape, 0, 2 * (size_t)buckets * sizeof(uint32_t));
}

// Sets up the frames over their tables in the device's block.
static void PlaceFrames(VulkanDevice* device, const mrhiVulkanLayout* at, const mrhiDeviceDef* def)
{
    unsigned char* block = (unsigned char*)device;
    const mrhiDeviceBudgets* limits = &def->budgets;
    mrhiVulkanFrames* frames = &device->frames;
    *frames = (mrhiVulkanFrames){
        .api = &device->api,
        .device = device->device,
        .timeline = device->timeline,
        .sharing = &device->sharing,
        .depthStencil = device->depthStencil,
        .memory = &device->memory.properties,
        .objects = &device->objects,
        .pipelines = &device->pipelines,
        .heaps = &device->heaps,
        .swapchains = &device->swapchains,
        .views = &device->views,
        .slots = (mrhiVulkanSlot*)(block + at->frames),
        .slotCount = def->limits.framesInFlight,
        .partLimit = at->partLimit,
        .batchLimit = at->batchLimit,
        .followed = (bool*)(block + at->followed),
        .passBatches = (uint32_t*)(block + at->passBatches),
        .passLanes = (uint32_t*)(block + at->passLanes),
        .readbackLimit = limits->readbacks,
        .viewLimit = at->viewLimit,
        .atom = device->atom,
        .retire = (mrhiVulkanRetire*)(block + at->retire),
        .retireCapacity = at->retireCount,
    };
    mrhiVulkanFramesLanes(frames, device->families);
    for (uint32_t l = 0; l < MRHI_VULKAN_LANES; ++l)
    {
        frames->queues[l] = device->queues[l];
    }
    MRHI_ASSERT(frames->poolCount == at->poolCount);
    for (uint32_t i = 0; i < frames->slotCount; ++i)
    {
        mrhiVulkanTransient* transients =
            (mrhiVulkanTransient*)(block + at->transients) + (size_t)i * 2 * limits->frameResources;
        frames->slots[i] = (mrhiVulkanSlot){
            .transients = {.used = transients,
                           .kept = transients + limits->frameResources,
                           .limit = limits->frameResources},
            .readbacks = (mrhiVulkanRange*)(block + at->readbacks) + (size_t)i * limits->readbacks,
            .views = (VkImageView*)(block + at->frameViews) + (size_t)i * at->viewLimit,
            .submits = (VkCommandBufferSubmitInfo*)(block + at->submits) +
                       (size_t)i * (at->partLimit + MRHI_MAX_NATIVE_PASSES),
            .batches = (mrhiVulkanBatch*)(block + at->batches) + (size_t)i * at->batchLimit,
            .infos = (VkSubmitInfo2*)(block + at->infos) + (size_t)i * at->batchLimit,
            .semaphores = (VkSemaphoreSubmitInfo*)(block + at->semaphores) +
                          (size_t)i * at->batchLimit * (MRHI_VULKAN_LANES + 1),
        };
        for (uint32_t p = 0; p < at->poolCount; ++p)
        {
            frames->slots[i].parts[p] = (VkCommandBuffer*)(block + at->parts) +
                                        ((size_t)p * frames->slotCount + i) * at->partLimit;
        }
    }
}

// The queue family each pass class runs on (mrhiVulkanQueueFamilies): an
// adopted device has the graphics family's queue only, the one the
// program gave.
static void FamiliesOf(const mrhiVulkan* vulkan, VkPhysicalDevice physical,
                       const mrhiDeviceDef* def, uint32_t familiesOut[MRHI_PASS_CLASSES])
{
    mrhiVulkanQueueFamilies(vulkan, physical, familiesOut);
    if (AdoptedOf(def) != VK_NULL_HANDLE)
    {
        familiesOut[mrhi_passAsyncCompute] = UINT32_MAX;
        familiesOut[mrhi_passTransfer] = UINT32_MAX;
    }
}

// The def with room for twice the objects the core allows: a destroyed
// object keeps its slot until the next frame submitted finishes, so a
// program may replace every object once between submissions. False
// when the counts overflow.
MRHI_NODISCARD static bool WithRetiring(const mrhiDeviceDef* def, mrhiDeviceDef* heldOut)
{
    *heldOut = *def;
    mrhiDeviceBudgets* limits = &heldOut->budgets;
    return !ckd_mul(&limits->buffers, limits->buffers, 2u) &&
           !ckd_mul(&limits->textures, limits->textures, 2u) &&
           !ckd_mul(&limits->views, limits->views, 2u) &&
           !ckd_mul(&limits->samplers, limits->samplers, 2u) &&
           !ckd_mul(&limits->querySets, limits->querySets, 2u) &&
           !ckd_mul(&limits->pipelines, limits->pipelines, 2u);
}

// Opens what a placed device makes of Vulkan's objects before its first use:
// its heaps' layout, its pipelines' parts and its frames.
static mrhiResult OpenParts(VulkanDevice* device, const mrhiDeviceDef* def,
                            mrhiDeviceRefusal* refusalOut)
{
    // A device without bindless sampling has no heap layout.
    bool sampling = def->features.bindlessSampling;
    device->heaps.entries = sampling ? def->limits.heapSize : 0;
    device->heaps.samplers = sampling ? def->limits.samplerHeapSize : 0;
    device->heaps.heterogeneous = def->features.bindlessHeterogeneous;
    mrhiResult status = mrhiVulkanHeapsInit(&device->heaps, refusalOut);
    device->pipelines.heapLayout = device->heaps.layout;
    if (status == mrhi_success)
    {
        status = mrhiVulkanPipelinesInit(&device->pipelines, refusalOut);
    }
    device->frames.workgroupsPerDimension = def->limits.workgroupsPerDimension;
    device->frames.multiDraw = def->features.multiDrawIndirectCount;
    if (status == mrhi_success)
    {
        status =
            mrhiVulkanFramesInit(&device->frames, &def->budgets, def->limits.textureDimension2d,
                                 def->fillTransients, refusalOut);
    }
    return status;
}

mrhiResult mrhiCreateVulkanDevice(const mrhiAllocator* allocator, const mrhiVulkan* vulkan,
                                  VkPhysicalDevice physical, const mrhiDeviceDef* asked,
                                  mrhiDeviceDriver* deviceOut, mrhiDeviceRefusal* refusalOut)
{
    mrhiDeviceDef held;
    if (!WithRetiring(asked, &held))
    {
        return mrhi_errorCapacity;
    }
    const mrhiDeviceDef* def = &held;
    uint32_t families[MRHI_PASS_CLASSES];
    FamiliesOf(vulkan, physical, def, families);
    mrhiVulkanFrames lanes = {0};
    mrhiVulkanFramesLanes(&lanes, families);
    mrhiVulkanLayout at = mrhiVulkanLayoutOf(def, &lanes, sizeof(VulkanDevice));
    VulkanDevice* device = at.layout.overflow
                               ? nullptr
                               : mrhiAllocate(allocator, at.layout.size, alignof(VulkanDevice));
    if (device == nullptr)
    {
        mrhiRefusePart(refusalOut, mrhi_refusedHostMemory, at.layout.size, 0);
        return mrhi_errorCapacity;
    }
    *device = (VulkanDevice){
        .allocator = *allocator,
        .vulkan = vulkan,
        .physical = physical,
        .bytes = at.layout.size,
        .families = {families[0], families[1], families[2]},
        .sharing = {.count = lanes.poolCount},
    };
    for (uint32_t p = 0; p < lanes.poolCount; ++p)
    {
        device->sharing.families[p] = lanes.poolFamilies[p];
    }
    VkPhysicalDeviceMemoryProperties properties;
    ReadPhysical(device, &properties);
    VkResult result = Open(device, def, refusalOut);
    if (result != VK_SUCCESS)
    {
        mrhiRelease(allocator, device, at.layout.size, alignof(VulkanDevice));
        mrhiResult status = mrhiVulkanStatus(result);
        // The program's allocator failing is not the system's memory.
        return refusalOut->part == mrhi_refusedHostMemory ? mrhi_errorCapacity
               : status == mrhi_errorDeviceLost           ? mrhi_errorPlatform
                                                          : status;
    }
    PlaceTables(device, &at, &def->budgets, &properties);
    mrhiVulkanReadKept(&device->objects, device->vulkan, allocator, device->physical);
    PlaceViews(device, &at);
    PlaceSwapchains(device, &at, def->budgets.surfaces);
    // A swapchain's queue holds reports of presents given up on until
    // they come, beside those owed, and never fewer than 64, since a
    // driver may hold reports back and release them in bursts. A present
    // asks for its time only while its swapchain's queue has room.
    uint32_t timed = def->features.presentTiming ? def->budgets.presentTimings : 0;
    uint32_t queue = timed > UINT32_MAX / 2 ? UINT32_MAX : timed * 2;
    device->swapchains.timingQueue = timed == 0 ? 0 : queue > 64 ? queue : 64;
    mrhiVulkanLayTiming(&device->timing, (mrhiVulkanTimed*)((unsigned char*)device + at.timed),
                        timed, &device->swapchains);
    PlaceFrames(device, &at, def);
    mrhiResult status = OpenParts(device, def, refusalOut);
    if (status != mrhi_success)
    {
        Destroy(device);
        return status;
    }
    *deviceOut = (mrhiDeviceDriver){.vtable = &s_vtable, .self = device};
    return mrhi_success;
}

bool mrhiVulkanDeviceQueue(const mrhiDeviceDriver* driver, uint32_t* familyOut, uint32_t* indexOut)
{
    if (driver->vtable != &s_vtable)
    {
        return false;
    }
    const VulkanDevice* device = driver->self;
    *familyOut = device->family;
    *indexOut = 0;
    return true;
}

bool mrhiVulkanDeviceNative(const mrhiDeviceDriver* driver, mrhiVulkanNative* nativeOut)
{
    if (driver->vtable != &s_vtable)
    {
        return false;
    }
    const VulkanDevice* device = driver->self;
    *nativeOut = (mrhiVulkanNative){
        .instance = device->vulkan->instance,
        .physical = device->physical,
        .device = device->device,
        .getInstanceProcAddr = device->vulkan->vkGetInstanceProcAddr,
        .getDeviceProcAddr = device->vulkan->vkGetDeviceProcAddr,
    };
    return true;
}

bool mrhiVulkanDeviceTexture(const mrhiDeviceDriver* driver, uint64_t handle,
                             const mrhiTextureDef* def, mrhiVulkanTextureInfo* textureOut)
{
    if (driver->vtable != &s_vtable)
    {
        return false;
    }
    const VulkanDevice* device = driver->self;
    const mrhiVulkanTexture* texture = &device->objects.textures[handle - 1];
    mrhiVulkanImage image;
    mrhiVulkanImageOf(def, device->objects.depthStencil, &device->sharing, &image);
    *textureOut = (mrhiVulkanTextureInfo){
        .image = (void*)texture->image,
        .memory = (void*)texture->allocation.memory,
        .memoryOffset = texture->allocation.offset,
        .format = (uint32_t)image.info.format,
        .usage = texture->usage,
        .createFlags = image.info.flags,
    };
    return true;
}
