// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Vulkan physical devices as adapters, read through the Vulkan 1.1, 1.2
// and 1.3 feature and property structs, with each feature, limit and
// format capability as the contract's Vulkan row maps it.

#include "vulkan_adapter.h"

#include "capabilities_core.h"
#include "invariant.h"
#include "version_text.h"
#include "vulkan_facts.h"

#include <string.h>

// NVIDIA and Intel by their PCI vendor ids.
#define NVIDIA_VENDOR_ID 0x10DE
#define INTEL_VENDOR_ID  0x8086

// Each contract format's Vulkan format, as its mapping row names it;
// the depth and stencil format's first choice. The formats run from 1
// to MRHI_KNOWN_FORMATS.
static_assert(mrhi_formatAstc12x12UnormSrgb == MRHI_KNOWN_FORMATS, "formats are dense");
static const VkFormat s_formats[MRHI_KNOWN_FORMATS + 1] = {
    [mrhi_formatRgba8Unorm] = VK_FORMAT_R8G8B8A8_UNORM,
    [mrhi_formatRgba8UnormSrgb] = VK_FORMAT_R8G8B8A8_SRGB,
    [mrhi_formatBgra8Unorm] = VK_FORMAT_B8G8R8A8_UNORM,
    [mrhi_formatBgra8UnormSrgb] = VK_FORMAT_B8G8R8A8_SRGB,
    [mrhi_formatR8Unorm] = VK_FORMAT_R8_UNORM,
    [mrhi_formatRg8Unorm] = VK_FORMAT_R8G8_UNORM,
    [mrhi_formatR16Float] = VK_FORMAT_R16_SFLOAT,
    [mrhi_formatRg16Float] = VK_FORMAT_R16G16_SFLOAT,
    [mrhi_formatRgba16Float] = VK_FORMAT_R16G16B16A16_SFLOAT,
    [mrhi_formatR32Float] = VK_FORMAT_R32_SFLOAT,
    [mrhi_formatRg32Float] = VK_FORMAT_R32G32_SFLOAT,
    [mrhi_formatRgba32Float] = VK_FORMAT_R32G32B32A32_SFLOAT,
    [mrhi_formatR32Uint] = VK_FORMAT_R32_UINT,
    [mrhi_formatR32Sint] = VK_FORMAT_R32_SINT,
    [mrhi_formatRgb10a2Unorm] = VK_FORMAT_A2B10G10R10_UNORM_PACK32,
    [mrhi_formatRg11b10Ufloat] = VK_FORMAT_B10G11R11_UFLOAT_PACK32,
    [mrhi_formatDepth32Float] = VK_FORMAT_D32_SFLOAT,
    [mrhi_formatDepthStencil] = VK_FORMAT_D24_UNORM_S8_UINT,
    [mrhi_formatBc1RgbaUnorm] = VK_FORMAT_BC1_RGBA_UNORM_BLOCK,
    [mrhi_formatBc1RgbaUnormSrgb] = VK_FORMAT_BC1_RGBA_SRGB_BLOCK,
    [mrhi_formatBc2RgbaUnorm] = VK_FORMAT_BC2_UNORM_BLOCK,
    [mrhi_formatBc2RgbaUnormSrgb] = VK_FORMAT_BC2_SRGB_BLOCK,
    [mrhi_formatBc3RgbaUnorm] = VK_FORMAT_BC3_UNORM_BLOCK,
    [mrhi_formatBc3RgbaUnormSrgb] = VK_FORMAT_BC3_SRGB_BLOCK,
    [mrhi_formatBc4RUnorm] = VK_FORMAT_BC4_UNORM_BLOCK,
    [mrhi_formatBc4RSnorm] = VK_FORMAT_BC4_SNORM_BLOCK,
    [mrhi_formatBc5RgUnorm] = VK_FORMAT_BC5_UNORM_BLOCK,
    [mrhi_formatBc5RgSnorm] = VK_FORMAT_BC5_SNORM_BLOCK,
    [mrhi_formatBc6hRgbUfloat] = VK_FORMAT_BC6H_UFLOAT_BLOCK,
    [mrhi_formatBc6hRgbFloat] = VK_FORMAT_BC6H_SFLOAT_BLOCK,
    [mrhi_formatBc7RgbaUnorm] = VK_FORMAT_BC7_UNORM_BLOCK,
    [mrhi_formatBc7RgbaUnormSrgb] = VK_FORMAT_BC7_SRGB_BLOCK,
    [mrhi_formatEtc2Rgb8Unorm] = VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK,
    [mrhi_formatEtc2Rgb8UnormSrgb] = VK_FORMAT_ETC2_R8G8B8_SRGB_BLOCK,
    [mrhi_formatEtc2Rgb8a1Unorm] = VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK,
    [mrhi_formatEtc2Rgb8a1UnormSrgb] = VK_FORMAT_ETC2_R8G8B8A1_SRGB_BLOCK,
    [mrhi_formatEtc2Rgba8Unorm] = VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK,
    [mrhi_formatEtc2Rgba8UnormSrgb] = VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK,
    [mrhi_formatEacR11Unorm] = VK_FORMAT_EAC_R11_UNORM_BLOCK,
    [mrhi_formatEacR11Snorm] = VK_FORMAT_EAC_R11_SNORM_BLOCK,
    [mrhi_formatEacRg11Unorm] = VK_FORMAT_EAC_R11G11_UNORM_BLOCK,
    [mrhi_formatEacRg11Snorm] = VK_FORMAT_EAC_R11G11_SNORM_BLOCK,
    [mrhi_formatAstc4x4Unorm] = VK_FORMAT_ASTC_4x4_UNORM_BLOCK,
    [mrhi_formatAstc4x4UnormSrgb] = VK_FORMAT_ASTC_4x4_SRGB_BLOCK,
    [mrhi_formatAstc5x4Unorm] = VK_FORMAT_ASTC_5x4_UNORM_BLOCK,
    [mrhi_formatAstc5x4UnormSrgb] = VK_FORMAT_ASTC_5x4_SRGB_BLOCK,
    [mrhi_formatAstc5x5Unorm] = VK_FORMAT_ASTC_5x5_UNORM_BLOCK,
    [mrhi_formatAstc5x5UnormSrgb] = VK_FORMAT_ASTC_5x5_SRGB_BLOCK,
    [mrhi_formatAstc6x5Unorm] = VK_FORMAT_ASTC_6x5_UNORM_BLOCK,
    [mrhi_formatAstc6x5UnormSrgb] = VK_FORMAT_ASTC_6x5_SRGB_BLOCK,
    [mrhi_formatAstc6x6Unorm] = VK_FORMAT_ASTC_6x6_UNORM_BLOCK,
    [mrhi_formatAstc6x6UnormSrgb] = VK_FORMAT_ASTC_6x6_SRGB_BLOCK,
    [mrhi_formatAstc8x5Unorm] = VK_FORMAT_ASTC_8x5_UNORM_BLOCK,
    [mrhi_formatAstc8x5UnormSrgb] = VK_FORMAT_ASTC_8x5_SRGB_BLOCK,
    [mrhi_formatAstc8x6Unorm] = VK_FORMAT_ASTC_8x6_UNORM_BLOCK,
    [mrhi_formatAstc8x6UnormSrgb] = VK_FORMAT_ASTC_8x6_SRGB_BLOCK,
    [mrhi_formatAstc8x8Unorm] = VK_FORMAT_ASTC_8x8_UNORM_BLOCK,
    [mrhi_formatAstc8x8UnormSrgb] = VK_FORMAT_ASTC_8x8_SRGB_BLOCK,
    [mrhi_formatAstc10x5Unorm] = VK_FORMAT_ASTC_10x5_UNORM_BLOCK,
    [mrhi_formatAstc10x5UnormSrgb] = VK_FORMAT_ASTC_10x5_SRGB_BLOCK,
    [mrhi_formatAstc10x6Unorm] = VK_FORMAT_ASTC_10x6_UNORM_BLOCK,
    [mrhi_formatAstc10x6UnormSrgb] = VK_FORMAT_ASTC_10x6_SRGB_BLOCK,
    [mrhi_formatAstc10x8Unorm] = VK_FORMAT_ASTC_10x8_UNORM_BLOCK,
    [mrhi_formatAstc10x8UnormSrgb] = VK_FORMAT_ASTC_10x8_SRGB_BLOCK,
    [mrhi_formatAstc10x10Unorm] = VK_FORMAT_ASTC_10x10_UNORM_BLOCK,
    [mrhi_formatAstc10x10UnormSrgb] = VK_FORMAT_ASTC_10x10_SRGB_BLOCK,
    [mrhi_formatAstc12x10Unorm] = VK_FORMAT_ASTC_12x10_UNORM_BLOCK,
    [mrhi_formatAstc12x10UnormSrgb] = VK_FORMAT_ASTC_12x10_SRGB_BLOCK,
    [mrhi_formatAstc12x12Unorm] = VK_FORMAT_ASTC_12x12_UNORM_BLOCK,
    [mrhi_formatAstc12x12UnormSrgb] = VK_FORMAT_ASTC_12x12_SRGB_BLOCK,
};

// The first queue family with graphics and compute, and its timestamp
// bits.
static void FindFamily(const mrhiVulkan* vulkan, VkPhysicalDevice device, mrhiVulkanFacts* facts)
{
    VkQueueFamilyProperties families[16];
    uint32_t count = 16;
    vulkan->vkGetPhysicalDeviceQueueFamilyProperties(device, &count, families);
    facts->family = UINT32_MAX;
    for (uint32_t i = 0; i < count && facts->family == UINT32_MAX; ++i)
    {
        VkQueueFlags wanted = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
        if ((families[i].queueFlags & wanted) == wanted)
        {
            facts->family = i;
            facts->familyTimestampBits = families[i].timestampValidBits;
        }
    }
}

// Reads the device's properties, and its features when it is Vulkan
// 1.3, whose structs a 1.2 device may not fill: false below 1.3.
MRHI_NODISCARD static bool ReadFacts(const mrhiVulkan* vulkan, const mrhiAllocator* allocator,
                                     VkPhysicalDevice device, mrhiVulkanFacts* facts)
{
    *facts = (mrhiVulkanFacts){
        .properties = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2},
        .properties11 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES},
        .properties12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES},
        .properties13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES},
        .features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2},
        .features11 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES},
        .features12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES},
        .features13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES},
        .mutableType = {.sType =
                            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MUTABLE_DESCRIPTOR_TYPE_FEATURES_EXT},
    };
    VkPhysicalDeviceProperties2 core = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    vulkan->vkGetPhysicalDeviceProperties2(device, &core);
    if (core.properties.apiVersion < VK_API_VERSION_1_3)
    {
        return false;
    }
    facts->properties.pNext = &facts->properties11;
    facts->properties11.pNext = &facts->properties12;
    facts->properties12.pNext = &facts->properties13;
    vulkan->vkGetPhysicalDeviceProperties2(device, &facts->properties);
    facts->features.pNext = &facts->features11;
    facts->features11.pNext = &facts->features12;
    facts->features12.pNext = &facts->features13;
    const char* mutableName = VK_EXT_MUTABLE_DESCRIPTOR_TYPE_EXTENSION_NAME;
    if (mrhiVulkanExtensions(vulkan, allocator, device, &mutableName, 1) != 0)
    {
        facts->features13.pNext = &facts->mutableType;
    }
    vulkan->vkGetPhysicalDeviceFeatures2(device, &facts->features);
    FindFamily(vulkan, device, facts);
    return true;
}

static VkFormatFeatureFlags OptimalFeatures(const mrhiVulkan* vulkan, VkPhysicalDevice device,
                                            VkFormat format)
{
    VkFormatProperties properties = {0};
    vulkan->vkGetPhysicalDeviceFormatProperties(device, format, &properties);
    return properties.optimalTilingFeatures;
}

// Whether a shader may write a storage image of the format without naming
// it, which it must for a format SPIR-V has no name for.
MRHI_NODISCARD static bool WritesUnnamed(const mrhiVulkan* vulkan, VkPhysicalDevice device,
                                         VkFormat format)
{
    VkFormatProperties3 features = {.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3};
    VkFormatProperties2 properties = {.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2,
                                      .pNext = &features};
    vulkan->vkGetPhysicalDeviceFormatProperties2(device, format, &properties);
    return (features.optimalTilingFeatures &
            VK_FORMAT_FEATURE_2_STORAGE_WRITE_WITHOUT_FORMAT_BIT) != 0;
}

static mrhiAdapterKind KindOf(VkPhysicalDeviceType type)
{
    switch (type)
    {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
        return mrhi_adapterDiscrete;
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
        return mrhi_adapterIntegrated;
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
        return mrhi_adapterVirtual;
    case VK_PHYSICAL_DEVICE_TYPE_CPU:
        return mrhi_adapterSoftware;
    default:
        return mrhi_adapterUnknown;
    }
}

static mrhiAdapterInfo InfoOf(const VkPhysicalDeviceProperties* properties)
{
    mrhiAdapterInfo info = {
        .driver = mrhi_driverVulkan,
        .kind = KindOf(properties->deviceType),
        .vendorId = properties->vendorID,
        .deviceId = properties->deviceID,
    };
    const char* end = memchr(properties->deviceName, 0, VK_MAX_PHYSICAL_DEVICE_NAME_SIZE);
    size_t length =
        end != nullptr ? (size_t)(end - properties->deviceName) : VK_MAX_PHYSICAL_DEVICE_NAME_SIZE;
    length = length < MRHI_ADAPTER_NAME_BYTES ? length : MRHI_ADAPTER_NAME_BYTES;
    memcpy(info.name, properties->deviceName, length);
    info.nameLength = length;
    return info;
}

// Puts the version of the driver into an adapter's info: its own words where
// Vulkan has them, from 1.2 on, cut at a character's boundary, or the number
// it gives, in which NVIDIA, and Intel on Windows, pack their versions in ways
// of their own.
static void ReadVersion(const mrhiVulkan* vulkan, VkPhysicalDevice device,
                        const VkPhysicalDeviceProperties* properties, mrhiAdapterInfo* info)
{
    VkPhysicalDeviceDriverProperties driver = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES,
    };
    if (properties->apiVersion >= VK_API_VERSION_1_2)
    {
        VkPhysicalDeviceProperties2 chain = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
            .pNext = &driver,
        };
        vulkan->vkGetPhysicalDeviceProperties2(device, &chain);
    }
    const char* end = memchr(driver.driverInfo, 0, VK_MAX_DRIVER_INFO_SIZE);
    size_t length = end != nullptr ? (size_t)(end - driver.driverInfo) : VK_MAX_DRIVER_INFO_SIZE;
    if (length > 0)
    {
        if (length > MRHI_ADAPTER_DRIVER_VERSION_BYTES)
        {
            length = MRHI_ADAPTER_DRIVER_VERSION_BYTES;
            while (length > 0 && ((unsigned char)driver.driverInfo[length] & 0xC0) == 0x80)
            {
                --length;
            }
        }
        memcpy(info->driverVersion, driver.driverInfo, length);
        info->driverVersionLength = length;
        return;
    }
    const uint32_t number = properties->driverVersion;
    if (properties->vendorID == NVIDIA_VENDOR_ID)
    {
        const uint32_t numbers[2] = {number >> 22, number >> 14 & 0xFF};
        mrhiWriteDriverVersion(info, numbers, 2, 2);
        return;
    }
#ifdef _WIN32
    if (properties->vendorID == INTEL_VENDOR_ID)
    {
        const uint32_t numbers[2] = {number >> 14, number & 0x3FFF};
        mrhiWriteDriverVersion(info, numbers, 2, 1);
        return;
    }
#endif
    const uint32_t numbers[3] = {VK_API_VERSION_MAJOR(number), VK_API_VERSION_MINOR(number),
                                 VK_API_VERSION_PATCH(number)};
    mrhiWriteDriverVersion(info, numbers, 3, 1);
}

// Whether every format has all the wanted optimal tiling features.
MRHI_NODISCARD static bool AllHave(const mrhiVulkan* vulkan, VkPhysicalDevice device,
                                   const VkFormat* formats, size_t count,
                                   VkFormatFeatureFlags wanted)
{
    for (size_t i = 0; i < count; ++i)
    {
        if ((OptimalFeatures(vulkan, device, formats[i]) & wanted) != wanted)
        {
            return false;
        }
    }
    return true;
}

// Whether every float32 format filters, and B10G11R11 renders and
// blends: the format features the facts do not hold.
MRHI_NODISCARD static bool Float32Filterable(const mrhiVulkan* vulkan, VkPhysicalDevice device)
{
    static const VkFormat float32[] = {VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32G32_SFLOAT,
                                       VK_FORMAT_R32G32B32A32_SFLOAT};
    return AllHave(vulkan, device, float32, 3, VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT);
}

MRHI_NODISCARD static bool Rg11b10Renderable(const mrhiVulkan* vulkan, VkPhysicalDevice device)
{
    static const VkFormat rg11b10[] = {VK_FORMAT_B10G11R11_UFLOAT_PACK32};
    return AllHave(vulkan, device, rg11b10, 1,
                   VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
                       VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT);
}

mrhiLeftOutReason mrhiDescribeVulkanAdapter(const mrhiVulkan* vulkan,
                                            const mrhiAllocator* allocator, VkPhysicalDevice device,
                                            mrhiDriverAdapter* adapterOut)
{
    VkPhysicalDeviceProperties2 core = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    vulkan->vkGetPhysicalDeviceProperties2(device, &core);
    *adapterOut = (mrhiDriverAdapter){
        .handle = (uint64_t)(uintptr_t)device,
        .info = InfoOf(&core.properties),
    };
    ReadVersion(vulkan, device, &core.properties, &adapterOut->info);
    mrhiVulkanFacts facts;
    if (!ReadFacts(vulkan, allocator, device, &facts))
    {
        return mrhi_leftOutVersion;
    }
    if (!mrhiVulkanMeetsFloor(&facts))
    {
        return mrhi_leftOutFeature;
    }
    adapterOut->features = mrhiVulkanFeaturesOf(&facts, Float32Filterable(vulkan, device),
                                                Rg11b10Renderable(vulkan, device));
    adapterOut->limits = mrhiVulkanLimitsOf(&facts);
    adapterOut->mapsUploads = true;
    return 0;
}

VkFormat mrhiVulkanDepthStencil(const mrhiVulkan* vulkan, VkPhysicalDevice device)
{
    bool d24 = (OptimalFeatures(vulkan, device, VK_FORMAT_D24_UNORM_S8_UINT) &
                VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0;
    return d24 ? VK_FORMAT_D24_UNORM_S8_UINT : VK_FORMAT_D32_SFLOAT_S8_UINT;
}

VkFormat mrhiVulkanFormat(mrhiFormat format, VkFormat depthStencil)
{
    if (!mrhiIsFormatKnown(format))
    {
        return VK_FORMAT_UNDEFINED;
    }
    return format == mrhi_formatDepthStencil ? depthStencil : s_formats[format];
}

uint32_t mrhiVulkanQueueFamily(const mrhiVulkan* vulkan, VkPhysicalDevice device)
{
    mrhiVulkanFacts facts;
    FindFamily(vulkan, device, &facts);
    return facts.family;
}

void mrhiVulkanQueueFamilies(const mrhiVulkan* vulkan, VkPhysicalDevice device,
                             uint32_t familiesOut[MRHI_PASS_CLASSES])
{
    mrhiVulkanFacts facts;
    FindFamily(vulkan, device, &facts);
    familiesOut[mrhi_passGraphics] = facts.family;
    familiesOut[mrhi_passAsyncCompute] = UINT32_MAX;
    familiesOut[mrhi_passTransfer] = UINT32_MAX;
    VkQueueFamilyProperties families[16];
    uint32_t count = 16;
    vulkan->vkGetPhysicalDeviceQueueFamilyProperties(device, &count, families);
    const VkQueueFlags work = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;
    for (uint32_t i = 0; i < count && facts.family != UINT32_MAX; ++i)
    {
        const VkQueueFamilyProperties* family = &families[i];
        // A pass's times keep the bits of the graphics family's, and a
        // transfer pass copies any part of an image.
        const VkExtent3D* granule = &family->minImageTransferGranularity;
        bool timed = family->timestampValidBits >= facts.familyTimestampBits;
        bool texels = granule->width == 1 && granule->height == 1 && granule->depth == 1;
        VkQueueFlags flags = family->queueFlags & work;
        if (flags == (VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT) && timed &&
            familiesOut[mrhi_passAsyncCompute] == UINT32_MAX)
        {
            familiesOut[mrhi_passAsyncCompute] = i;
        }
        // A transfer family that also decodes or encodes video, or does
        // other work, is the engine of that work: one that only
        // transfers is the copy engine.
        bool only = (family->queueFlags &
                     ~(VkQueueFlags)(VK_QUEUE_TRANSFER_BIT | VK_QUEUE_SPARSE_BINDING_BIT |
                                     VK_QUEUE_PROTECTED_BIT)) == 0;
        if (flags == VK_QUEUE_TRANSFER_BIT && only && timed && texels &&
            familiesOut[mrhi_passTransfer] == UINT32_MAX)
        {
            familiesOut[mrhi_passTransfer] = i;
        }
    }
}

// The sample counts an optimal 2D image of the format has for a usage,
// as the contract's mask: 1, 2 and 4.
static mrhiSampleCounts SampleCounts(const mrhiVulkan* vulkan, VkPhysicalDevice device,
                                     VkFormat format, VkImageUsageFlags usage)
{
    VkImageFormatProperties properties = {0};
    if (vulkan->vkGetPhysicalDeviceImageFormatProperties(device, format, VK_IMAGE_TYPE_2D,
                                                         VK_IMAGE_TILING_OPTIMAL, usage, 0,
                                                         &properties) != VK_SUCCESS)
    {
        return 0;
    }
    VkSampleCountFlags named =
        VK_SAMPLE_COUNT_1_BIT | VK_SAMPLE_COUNT_2_BIT | VK_SAMPLE_COUNT_4_BIT;
    return (mrhiSampleCounts)(properties.sampleCounts & named);
}

void mrhiGetVulkanFormatCaps(const mrhiVulkan* vulkan, VkPhysicalDevice device, mrhiFormat format,
                             mrhiFormatCaps* capsOut)
{
    *capsOut = (mrhiFormatCaps){0};
    VkFormat vulkanFormat = mrhiVulkanFormat(format, mrhiVulkanDepthStencil(vulkan, device));
    if (vulkanFormat == VK_FORMAT_UNDEFINED)
    {
        return;
    }
    VkFormatFeatureFlags features = OptimalFeatures(vulkan, device, vulkanFormat);
    bool color = (features & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) != 0;
    bool depth = (features & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0;
    capsOut->sampling = (features & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) != 0;
    capsOut->filtering = (features & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0;
    capsOut->rendering = color || depth;
    capsOut->blending = (features & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT) != 0;
    capsOut->storage =
        (features & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) != 0 &&
        (format != mrhi_formatBgra8Unorm || WritesUnnamed(vulkan, device, vulkanFormat));
    VkImageUsageFlags usage = capsOut->sampling ? VK_IMAGE_USAGE_SAMPLED_BIT : 0;
    usage |= color ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0;
    usage |= depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : 0;
    capsOut->sampleCounts = usage != 0 ? SampleCounts(vulkan, device, vulkanFormat, usage) : 0;
}

// Reads the instance's or a device's extensions into a list of the
// exact count: its length, or 0 with nothing allocated.
static uint32_t ReadExtensions(const mrhiVulkan* vulkan, const mrhiAllocator* allocator,
                               VkPhysicalDevice device, VkExtensionProperties** listOut)
{
    uint32_t count = 0;
    VkResult result =
        device == VK_NULL_HANDLE
            ? vulkan->vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr)
            : vulkan->vkEnumerateDeviceExtensionProperties(device, nullptr, &count, nullptr);
    VkExtensionProperties* list =
        result == VK_SUCCESS && count > 0
            ? mrhiAllocate(allocator, count * sizeof(VkExtensionProperties),
                           alignof(VkExtensionProperties))
            : nullptr;
    if (list == nullptr)
    {
        return 0;
    }
    uint32_t read = count;
    result = device == VK_NULL_HANDLE
                 ? vulkan->vkEnumerateInstanceExtensionProperties(nullptr, &read, list)
                 : vulkan->vkEnumerateDeviceExtensionProperties(device, nullptr, &read, list);
    if (result != VK_SUCCESS && result != VK_INCOMPLETE)
    {
        mrhiRelease(allocator, list, count * sizeof(VkExtensionProperties),
                    alignof(VkExtensionProperties));
        return 0;
    }
    *listOut = list;
    return count;
}

VkTimeDomainKHR mrhiVulkanHostDomain(void)
{
#if defined(_WIN32)
    return VK_TIME_DOMAIN_QUERY_PERFORMANCE_COUNTER_KHR;
#elif defined(__APPLE__)
    return VK_TIME_DOMAIN_MAX_ENUM_KHR;
#else
    return VK_TIME_DOMAIN_CLOCK_MONOTONIC_KHR;
#endif
}

uint32_t mrhiVulkanExtensions(const mrhiVulkan* vulkan, const mrhiAllocator* allocator,
                              VkPhysicalDevice device, const char* const* names, uint32_t count)
{
    MRHI_ASSERT(count <= 32);
    VkExtensionProperties* list = nullptr;
    uint32_t listed = ReadExtensions(vulkan, allocator, device, &list);
    uint32_t found = 0;
    for (uint32_t i = 0; i < listed; ++i)
    {
        for (uint32_t n = 0; n < count; ++n)
        {
            found |= strcmp(list[i].extensionName, names[n]) == 0 ? 1u << n : 0u;
        }
    }
    if (list != nullptr)
    {
        mrhiRelease(allocator, list, listed * sizeof(VkExtensionProperties),
                    alignof(VkExtensionProperties));
    }
    return found;
}
