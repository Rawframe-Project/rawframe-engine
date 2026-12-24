// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The Vulkan driver's shared textures (vulkan_shared.h). Their handles
// are opaque: a device opens only what a device on the same physical
// device and driver exported, as their deviceUUID and driverUUID say,
// and makes its image with the maker's create info, so that the memory
// fits. An imported file descriptor is the
// driver's once imported, so the program's is duplicated first; an NT
// handle stays the program's.

#include "vulkan_shared.h"

#include "invariant.h"
#include "vulkan_adapter.h"
#include "vulkan_label.h"
#include "vulkan_resource.h"

#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
// The Win32 header needs the types windows.h declares.
#include <vulkan/vulkan_win32.h>
#define MEMORY_HANDLE    VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT
#define SEMAPHORE_HANDLE VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT
#else
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <unistd.h>
#define MEMORY_HANDLE    VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT
#define SEMAPHORE_HANDLE VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT
#endif

#if defined(_WIN32)
const char* const mrhiVulkanSharingExtensions[MRHI_VULKAN_SHARING_EXTENSIONS] = {
    VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME, VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME};
#else
const char* const mrhiVulkanSharingExtensions[MRHI_VULKAN_SHARING_EXTENSIONS] = {
    VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME, VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME};
#endif

static const mrhiFormat s_shareable[MRHI_VULKAN_SHAREABLE] = {
    mrhi_formatRgba8Unorm, mrhi_formatRgba8UnormSrgb, mrhi_formatBgra8Unorm,
    mrhi_formatBgra8UnormSrgb, mrhi_formatRgba16Float};

static mrhiResult StatusOf(VkResult result)
{
    switch (result)
    {
    case VK_SUCCESS:
        return mrhi_success;
    case VK_ERROR_OUT_OF_HOST_MEMORY:
    case VK_ERROR_OUT_OF_DEVICE_MEMORY:
        return mrhi_errorCapacity;
    case VK_ERROR_INVALID_EXTERNAL_HANDLE:
        return mrhi_errorInvalid;
    default:
        return mrhi_errorPlatform;
    }
}

// The usages a shared image of a format is made with: every one a shared
// texture may take, storage where the format has it.
static VkImageUsageFlags UsagesOf(const mrhiVulkan* vulkan, VkPhysicalDevice device,
                                  VkFormat format)
{
    VkFormatProperties features = {0};
    vulkan->vkGetPhysicalDeviceFormatProperties(device, format, &features);
    bool storage = (features.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) != 0;
    return VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
           VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
           (storage ? VK_IMAGE_USAGE_STORAGE_BIT : 0u);
}

// Whether a format's optimal 2D image of its shared usages is exportable
// and importable as memory of the platform's handle.
MRHI_NODISCARD static bool Exportable(const mrhiVulkan* vulkan, VkPhysicalDevice device,
                                      VkFormat format)
{
    const VkPhysicalDeviceExternalImageFormatInfo external = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO,
        .handleType = MEMORY_HANDLE,
    };
    const VkPhysicalDeviceImageFormatInfo2 info = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,
        .pNext = &external,
        .format = format,
        .type = VK_IMAGE_TYPE_2D,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = UsagesOf(vulkan, device, format),
    };
    VkExternalImageFormatProperties shared = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
    VkImageFormatProperties2 properties = {.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,
                                           .pNext = &shared};
    if (vulkan->vkGetPhysicalDeviceImageFormatProperties2(device, &info, &properties) != VK_SUCCESS)
    {
        return false;
    }
    VkExternalMemoryFeatureFlags wanted =
        VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT | VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT;
    return (shared.externalMemoryProperties.externalMemoryFeatures & wanted) == wanted;
}

bool mrhiVulkanCanShare(const mrhiVulkan* vulkan, const mrhiAllocator* allocator,
                        VkPhysicalDevice device)
{
    uint32_t all = (1u << MRHI_VULKAN_SHARING_EXTENSIONS) - 1;
    if (mrhiVulkanExtensions(vulkan, allocator, device, mrhiVulkanSharingExtensions,
                             MRHI_VULKAN_SHARING_EXTENSIONS) != all)
    {
        return false;
    }
    for (size_t i = 0; i < MRHI_VULKAN_SHAREABLE; ++i)
    {
        if (!Exportable(vulkan, device, mrhiVulkanFormat(s_shareable[i], VK_FORMAT_UNDEFINED)))
        {
            return false;
        }
    }
    const VkSemaphoreTypeCreateInfo timeline = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
        .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
    };
    const VkPhysicalDeviceExternalSemaphoreInfo info = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO,
        .pNext = &timeline,
        .handleType = SEMAPHORE_HANDLE,
    };
    VkExternalSemaphoreProperties properties = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES};
    vulkan->vkGetPhysicalDeviceExternalSemaphoreProperties(device, &info, &properties);
    VkExternalSemaphoreFeatureFlags wanted =
        VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT | VK_EXTERNAL_SEMAPHORE_FEATURE_IMPORTABLE_BIT;
    return (properties.externalSemaphoreFeatures & wanted) == wanted;
}

bool mrhiVulkanLoadSharing(const mrhiVulkan* vulkan, VkPhysicalDevice physical, VkDevice device,
                           mrhiVulkanShares* sharesOut)
{
#if defined(_WIN32)
    static const char* const names[] = {"vkGetMemoryWin32HandleKHR", "vkGetSemaphoreWin32HandleKHR",
                                        "vkImportSemaphoreWin32HandleKHR"};
#else
    static const char* const names[] = {"vkGetMemoryFdKHR", "vkGetSemaphoreFdKHR",
                                        "vkImportSemaphoreFdKHR"};
#endif
    *sharesOut = (mrhiVulkanShares){
        .getMemory = vulkan->vkGetDeviceProcAddr(device, names[0]),
        .getSemaphore = vulkan->vkGetDeviceProcAddr(device, names[1]),
        .importSemaphore = vulkan->vkGetDeviceProcAddr(device, names[2]),
    };
    VkPhysicalDeviceVulkan11Properties ids = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES};
    VkPhysicalDeviceProperties2 properties = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &ids};
    vulkan->vkGetPhysicalDeviceProperties2(physical, &properties);
    static_assert(2 * VK_UUID_SIZE <= MRHI_SHARED_ADAPTER_BYTES, "both ids fit");
    memcpy(sharesOut->adapter, ids.deviceUUID, VK_UUID_SIZE);
    memcpy(sharesOut->adapter + VK_UUID_SIZE, ids.driverUUID, VK_UUID_SIZE);
    for (size_t i = 0; i < MRHI_VULKAN_SHAREABLE; ++i)
    {
        sharesOut->usages[i] =
            UsagesOf(vulkan, physical, mrhiVulkanFormat(s_shareable[i], VK_FORMAT_UNDEFINED));
    }
    return sharesOut->getMemory != nullptr && sharesOut->getSemaphore != nullptr &&
           sharesOut->importSemaphore != nullptr;
}

// A function of the extensions as its own type: every Vulkan function
// pointer has the one representation.
#define AS(type, function, out)                                                                    \
    do                                                                                             \
    {                                                                                              \
        static_assert(sizeof(type) == sizeof(PFN_vkVoidFunction), "one size");                     \
        memcpy((void*)&(out), (const void*)&(function), sizeof(out));                              \
    } while (0)

#if defined(_WIN32)
// BCryptGenRandom, read from bcrypt.dll for each export, which is rare.
typedef LONG(WINAPI* GenRandom)(void* algorithm, PUCHAR bytes, ULONG count, ULONG flags);
#define SYSTEM_PREFERRED_RNG 0x00000002u

// An export's id from the system's random source: 0 when there is none.
static uint64_t DrawId(void)
{
    HMODULE library = LoadLibraryExW(L"bcrypt.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (library == nullptr)
    {
        return 0;
    }
    FARPROC address = GetProcAddress(library, "BCryptGenRandom");
    GenRandom generate = nullptr;
    static_assert(sizeof(generate) == sizeof(address), "a function pointer");
    memcpy(&generate, &address, sizeof(generate));
    uint64_t id = 0;
    if (generate == nullptr || generate(nullptr, (PUCHAR)&id, sizeof(id), SYSTEM_PREFERRED_RNG) < 0)
    {
        id = 0;
    }
    FreeLibrary(library);
    return id;
}

static void CloseShared(uint64_t handle)
{
    CloseHandle((HANDLE)(uintptr_t)handle);
}
#else
// An export's id from the system's random source: 0 when there is none.
static uint64_t DrawId(void)
{
    int random = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (random < 0)
    {
        return 0;
    }
    uint64_t id = 0;
    ssize_t got = 0;
    do
    {
        got = read(random, &id, sizeof(id));
    } while (got < 0 && errno == EINTR);
    (void)close(random);
    return got == (ssize_t)sizeof(id) ? id : 0;
}

static void CloseShared(uint64_t handle)
{
    (void)close((int)handle);
}

// A descriptor moved off 0, which a description cannot carry: -1 when
// it cannot be.
static int OffZero(int fd)
{
    if (fd != 0)
    {
        return fd;
    }
    int moved = fcntl(fd, F_DUPFD_CLOEXEC, 1);
    (void)close(fd);
    return moved;
}
#endif

// A new handle to a shared texture's memory: false when Vulkan makes
// none.
MRHI_NODISCARD static bool HandleOfMemory(const mrhiVulkanObjects* objects,
                                          const mrhiVulkanShares* shares, VkDeviceMemory memory,
                                          uint64_t* handleOut)
{
#if defined(_WIN32)
    PFN_vkGetMemoryWin32HandleKHR get = nullptr;
    AS(PFN_vkGetMemoryWin32HandleKHR, shares->getMemory, get);
    const VkMemoryGetWin32HandleInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR,
        .memory = memory,
        .handleType = MEMORY_HANDLE,
    };
    HANDLE handle = nullptr;
    bool made = get(objects->device, &info, &handle) == VK_SUCCESS && handle != nullptr;
    *handleOut = (uint64_t)(uintptr_t)handle;
#else
    PFN_vkGetMemoryFdKHR get = nullptr;
    AS(PFN_vkGetMemoryFdKHR, shares->getMemory, get);
    const VkMemoryGetFdInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR,
        .memory = memory,
        .handleType = MEMORY_HANDLE,
    };
    int fd = -1;
    VkResult result = get(objects->device, &info, &fd);
    fd = result == VK_SUCCESS ? OffZero(fd) : -1;
    bool made = fd > 0;
    *handleOut = made ? (uint64_t)fd : 0;
#endif
    return made;
}

// A new handle to a shared texture's timeline: false when Vulkan makes
// none.
MRHI_NODISCARD static bool HandleOfTimeline(const mrhiVulkanObjects* objects,
                                            const mrhiVulkanShares* shares, VkSemaphore semaphore,
                                            uint64_t* handleOut)
{
#if defined(_WIN32)
    PFN_vkGetSemaphoreWin32HandleKHR get = nullptr;
    AS(PFN_vkGetSemaphoreWin32HandleKHR, shares->getSemaphore, get);
    const VkSemaphoreGetWin32HandleInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_WIN32_HANDLE_INFO_KHR,
        .semaphore = semaphore,
        .handleType = SEMAPHORE_HANDLE,
    };
    HANDLE handle = nullptr;
    bool made = get(objects->device, &info, &handle) == VK_SUCCESS && handle != nullptr;
    *handleOut = (uint64_t)(uintptr_t)handle;
#else
    PFN_vkGetSemaphoreFdKHR get = nullptr;
    AS(PFN_vkGetSemaphoreFdKHR, shares->getSemaphore, get);
    const VkSemaphoreGetFdInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,
        .semaphore = semaphore,
        .handleType = SEMAPHORE_HANDLE,
    };
    int fd = -1;
    VkResult result = get(objects->device, &info, &fd);
    fd = result == VK_SUCCESS ? OffZero(fd) : -1;
    bool made = fd > 0;
    *handleOut = made ? (uint64_t)fd : 0;
#endif
    return made;
}

// Opens the program's handle to a timeline in a timeline semaphore made
// for it.
static mrhiResult ImportTimeline(const mrhiVulkanObjects* objects, const mrhiVulkanShares* shares,
                                 uint64_t handle, VkSemaphore semaphore)
{
#if defined(_WIN32)
    PFN_vkImportSemaphoreWin32HandleKHR import = nullptr;
    AS(PFN_vkImportSemaphoreWin32HandleKHR, shares->importSemaphore, import);
    const VkImportSemaphoreWin32HandleInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_WIN32_HANDLE_INFO_KHR,
        .semaphore = semaphore,
        .handleType = SEMAPHORE_HANDLE,
        .handle = (HANDLE)(uintptr_t)handle,
    };
    return StatusOf(import(objects->device, &info));
#else
    PFN_vkImportSemaphoreFdKHR import = nullptr;
    AS(PFN_vkImportSemaphoreFdKHR, shares->importSemaphore, import);
    int fd = handle <= INT_MAX ? fcntl((int)handle, F_DUPFD_CLOEXEC, 0) : -1;
    if (fd < 0)
    {
        return errno == EMFILE || errno == ENFILE ? mrhi_errorCapacity : mrhi_errorInvalid;
    }
    const VkImportSemaphoreFdInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR,
        .semaphore = semaphore,
        .handleType = SEMAPHORE_HANDLE,
        .fd = fd,
    };
    VkResult result = import(objects->device, &info);
    if (result != VK_SUCCESS)
    {
        (void)close(fd);
    }
    return StatusOf(result);
#endif
}

// What a shared image's memory is allocated with beside its size and
// type: export or import of the platform's handle, and dedication to
// the image.
typedef struct Allocating
{
    VkMemoryDedicatedAllocateInfo dedicated;
    VkExportMemoryAllocateInfo exported;
#if defined(_WIN32)
    VkImportMemoryWin32HandleInfoKHR imported;
#else
    VkImportMemoryFdInfoKHR imported;
#endif
} Allocating;

// Allocates a shared image's memory: exportable, or opening the program's
// handle (0 for none).
static mrhiResult Allocate(const mrhiVulkanObjects* objects, VkImage image, uint32_t type,
                           VkDeviceSize bytes, uint64_t handle, VkDeviceMemory* memoryOut)
{
    Allocating chain = {
        .dedicated = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, .image = image},
        .exported = {.sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO,
                     .pNext = &chain.dedicated,
                     .handleTypes = MEMORY_HANDLE},
    };
    const void* next = &chain.exported;
    if (handle != 0)
    {
#if defined(_WIN32)
        chain.imported = (VkImportMemoryWin32HandleInfoKHR){
            .sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR,
            .pNext = &chain.dedicated,
            .handleType = MEMORY_HANDLE,
            .handle = (HANDLE)(uintptr_t)handle,
        };
#else
        int fd = handle <= INT_MAX ? fcntl((int)handle, F_DUPFD_CLOEXEC, 0) : -1;
        if (fd < 0)
        {
            return errno == EMFILE || errno == ENFILE ? mrhi_errorCapacity : mrhi_errorInvalid;
        }
        chain.imported = (VkImportMemoryFdInfoKHR){
            .sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR,
            .pNext = &chain.dedicated,
            .handleType = MEMORY_HANDLE,
            .fd = fd,
        };
#endif
        next = &chain.imported;
    }
    const VkMemoryAllocateInfo info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext = next,
        .allocationSize = bytes,
        .memoryTypeIndex = type,
    };
    VkResult result = objects->api->vkAllocateMemory(objects->device, &info, nullptr, memoryOut);
#if !defined(_WIN32)
    if (result != VK_SUCCESS && handle != 0)
    {
        (void)close(chain.imported.fd);
    }
#endif
    return StatusOf(result);
}

// The usages a shared image of a format is made with.
static VkImageUsageFlags SharedUsages(const mrhiVulkanShares* shares, mrhiFormat format)
{
    for (size_t i = 0; i < MRHI_VULKAN_SHAREABLE; ++i)
    {
        if (s_shareable[i] == format)
        {
            return shares->usages[i];
        }
    }
    MRHI_ASSERT(false);
    return 0;
}

// Makes a shared texture's image on dedicated memory, exportable or
// opening the program's handle (0 for none) of memory of the bytes
// given, and its timeline semaphore, exportable or to open a handle in.
// mrhi_errorPlatform also for memory of other bytes than given.
static mrhiResult MakeImage(const mrhiVulkanObjects* objects, const mrhiVulkanShares* shares,
                            const mrhiTextureDef* def, uint64_t memory, uint64_t bytes,
                            mrhiVulkanTexture* madeOut)
{
    *madeOut = (mrhiVulkanTexture){0};
    const mrhiVulkanDevice* api = objects->api;
    mrhiVulkanImage image;
    mrhiVulkanImageOf(def, objects->depthStencil, objects->sharing, &image);
    image.info.usage = SharedUsages(shares, def->format);
    madeOut->usage = image.info.usage;
    // Exclusive to the graphics family on every device, adopted ones with
    // a single family among them, so that both sides' create infos match.
    image.info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    image.info.queueFamilyIndexCount = 0;
    image.info.pQueueFamilyIndices = nullptr;
    const VkExternalMemoryImageCreateInfo external = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
        .handleTypes = MEMORY_HANDLE,
    };
    // A shared texture has no view formats, so no format list.
    MRHI_ASSERT(image.info.pNext == nullptr);
    image.info.pNext = &external;
    VkResult result = api->vkCreateImage(objects->device, &image.info, nullptr, &madeOut->image);
    if (result != VK_SUCCESS)
    {
        return StatusOf(result);
    }
    const VkImageMemoryRequirementsInfo2 asked = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2, .image = madeOut->image};
    VkMemoryRequirements2 needs = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
    api->vkGetImageMemoryRequirements2(objects->device, &asked, &needs);
    uint32_t type = mrhiVulkanMemoryType(
        &objects->memory->properties, needs.memoryRequirements.memoryTypeBits,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
    VkDeviceSize size = needs.memoryRequirements.size;
    mrhiResult status =
        type == UINT32_MAX || size == 0 || (memory != 0 && size != bytes)
            ? mrhi_errorPlatform
            : Allocate(objects, madeOut->image, type, size, memory, &madeOut->allocation.memory);
    if (status == mrhi_success)
    {
        status = StatusOf(
            api->vkBindImageMemory(objects->device, madeOut->image, madeOut->allocation.memory, 0));
    }
    const VkExportSemaphoreCreateInfo exported = {
        .sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
        .handleTypes = SEMAPHORE_HANDLE,
    };
    const VkSemaphoreTypeCreateInfo timeline = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
        .pNext = memory == 0 ? &exported : nullptr,
        .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
    };
    const VkSemaphoreCreateInfo semaphore = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
                                             .pNext = &timeline};
    if (status == mrhi_success)
    {
        status = StatusOf(
            api->vkCreateSemaphore(objects->device, &semaphore, nullptr, &madeOut->timeline));
    }
    return status;
}

// Destroys what MakeImage made of a texture, which is not in the table.
static void Unmake(const mrhiVulkanObjects* objects, const mrhiVulkanTexture* made)
{
    objects->api->vkDestroySemaphore(objects->device, made->timeline, nullptr);
    objects->api->vkDestroyImage(objects->device, made->image, nullptr);
    objects->api->vkFreeMemory(objects->device, made->allocation.memory, nullptr);
}

// Takes a slot for a made texture and names it: its handle, or 0 when
// the table is full.
static uint32_t Hold(mrhiVulkanObjects* objects, const mrhiVulkanTexture* made,
                     const mrhiTextureDef* def)
{
    uint32_t handle = mrhiVulkanTakeSlot(&objects->textureSlots);
    if (handle != 0)
    {
        objects->textures[handle - 1] = *made;
        objects->textures[handle - 1].number = mrhiVulkanNumberImages(objects->frameViews, 1);
        mrhiVulkanName(objects->api, objects->device, VK_OBJECT_TYPE_IMAGE,
                       MRHI_VULKAN_HANDLE(made->image), def->label, def->labelLength);
    }
    return handle;
}

mrhiResult mrhiVulkanMakeShared(mrhiVulkanObjects* objects, const mrhiVulkanShares* shares,
                                const mrhiTextureDef* def, uint64_t* handleOut)
{
    mrhiVulkanTexture made;
    mrhiResult status = MakeImage(objects, shares, def, 0, 0, &made);
    uint32_t handle = status == mrhi_success ? Hold(objects, &made, def) : 0;
    if (handle == 0)
    {
        Unmake(objects, &made);
        return status != mrhi_success ? status : mrhi_errorCapacity;
    }
    *handleOut = handle;
    return mrhi_success;
}

mrhiResult mrhiVulkanExportShared(const mrhiVulkanObjects* objects, const mrhiVulkanShares* shares,
                                  uint64_t texture, mrhiSharedTexture* sharedOut)
{
    const mrhiVulkanTexture* shared = &objects->textures[texture - 1];
    MRHI_ASSERT(shared->timeline != VK_NULL_HANDLE);
    const VkImageMemoryRequirementsInfo2 asked = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2, .image = shared->image};
    VkMemoryRequirements2 needs = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
    objects->api->vkGetImageMemoryRequirements2(objects->device, &asked, &needs);
    uint64_t id = DrawId();
    uint64_t memory = 0;
    uint64_t timeline = 0;
    if (id == 0 || !HandleOfMemory(objects, shares, shared->allocation.memory, &memory))
    {
        return mrhi_errorPlatform;
    }
    if (!HandleOfTimeline(objects, shares, shared->timeline, &timeline))
    {
        CloseShared(memory);
        return mrhi_errorPlatform;
    }
    memcpy(sharedOut->adapter, shares->adapter, MRHI_SHARED_ADAPTER_BYTES);
    sharedOut->bytes = needs.memoryRequirements.size;
    sharedOut->memory = memory;
    sharedOut->timeline = timeline;
    sharedOut->id = id;
    return mrhi_success;
}

mrhiResult mrhiVulkanImportShared(mrhiVulkanObjects* objects, const mrhiVulkanShares* shares,
                                  const mrhiSharedTexture* shared, const mrhiTextureDef* def,
                                  uint64_t* handleOut)
{
    *handleOut = 0;
    if (memcmp(shares->adapter, shared->adapter, MRHI_SHARED_ADAPTER_BYTES) != 0)
    {
        return mrhi_errorUnsupported;
    }
    mrhiVulkanTexture made;
    mrhiResult status = MakeImage(objects, shares, def, shared->memory, shared->bytes, &made);
    if (status == mrhi_success)
    {
        status = ImportTimeline(objects, shares, shared->timeline, made.timeline);
    }
    uint32_t handle = status == mrhi_success ? Hold(objects, &made, def) : 0;
    if (handle == 0)
    {
        Unmake(objects, &made);
        return status != mrhi_success ? status : mrhi_errorCapacity;
    }
    *handleOut = handle;
    return mrhi_success;
}

bool mrhiVulkanSharedReady(const mrhiVulkanObjects* objects, uint64_t texture, uint64_t value)
{
    VkSemaphore timeline = objects->textures[texture - 1].timeline;
    MRHI_ASSERT(timeline != VK_NULL_HANDLE);
    uint64_t reached = 0;
    return objects->api->vkGetSemaphoreCounterValue(objects->device, timeline, &reached) ==
               VK_SUCCESS &&
           reached == value;
}
