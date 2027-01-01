// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The VkDeviceCreateInfo a device def makes: a queue with graphics and
// compute, and one of each family other passes run on (a compute family
// and a transfer family, mrhiVulkanQueueFamilies), the floor's features
// and the granted ones, the swapchain extensions offered, mutable
// descriptors for heterogeneous heaps, and the def's own extensions
// (mrhiDeviceVulkanExtensions). The driver opens devices from it, and
// mrhiInstance_DescribeVulkanDevice gives it, with the graphics queue
// alone, to a program whose OpenXR runtime makes the device.

#ifndef MAUL_RHI_SRC_VULKAN_RECIPE_H
#define MAUL_RHI_SRC_VULKAN_RECIPE_H

#include "vulkan_adapter.h"
#include "vulkan_api.h"

#include "maul-rhi/vulkan.h"

// The features a device enables, chained.
typedef struct mrhiVulkanEnabled
{
    VkPhysicalDeviceFeatures2 features;
    VkPhysicalDeviceVulkan11Features features11;
    VkPhysicalDeviceVulkan12Features features12;
    VkPhysicalDeviceVulkan13Features features13;
    VkPhysicalDeviceMutableDescriptorTypeFeaturesEXT mutableType;
    VkPhysicalDevicePresentTimingFeaturesEXT presentTiming;
    VkPhysicalDevicePresentId2FeaturesKHR presentId2;
} mrhiVulkanEnabled;

// A device's create info and what it holds. It points into itself, so it
// stays where it was composed; its extension names are allocated.
typedef struct mrhiVulkanRecipe
{
    VkDeviceCreateInfo info;
    // A queue of each family, the graphics family's first, and the family
    // of each pass class's queue: UINT32_MAX where the class has none of
    // its own.
    VkDeviceQueueCreateInfo queues[MRHI_PASS_CLASSES];
    uint32_t families[MRHI_PASS_CLASSES];
    float priority;
    mrhiVulkanEnabled enabled;
    // The extensions' names and their count, and the copy of the def's
    // own names they point into.
    const char** names;
    uint32_t nameCount;
    char* ownNames;
    size_t ownBytes;
    // Whether the device presents, and takes the twin views of its
    // swapchains' images.
    bool swapchain;
    bool mutableFormat;
} mrhiVulkanRecipe;

// The def's extra extensions, each ended by a NUL, from its
// mrhiDeviceVulkanExtensions: false for a malformed list (a name empty
// or not ended within the bytes); none when the chain has no such
// struct.
MRHI_NODISCARD bool mrhiVulkanDefExtensions(const mrhiDeviceDef* def, const char** namesOut,
                                            size_t* bytesOut);

// Whether the def's features chain holds the core feature structs only.
MRHI_NODISCARD bool mrhiVulkanDefFeaturesKnown(const mrhiDeviceDef* def);

// Composes the recipe for a def on a physical device: mrhi_success,
// mrhi_errorCapacity when the allocator fails, mrhi_errorInvalid for a
// malformed extension list, or mrhi_errorUnsupported for a features
// chain with a struct other than the core feature structs.
mrhiResult mrhiVulkanComposeDevice(const mrhiVulkan* vulkan, const mrhiAllocator* allocator,
                                   VkPhysicalDevice physical, const mrhiDeviceDef* def,
                                   mrhiVulkanRecipe* recipeOut);

// Lets go of a recipe's allocations; it may be ended twice.
void mrhiVulkanEndRecipe(const mrhiAllocator* allocator, mrhiVulkanRecipe* recipe);

#endif // MAUL_RHI_SRC_VULKAN_RECIPE_H
