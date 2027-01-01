// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The Vulkan driver's shared textures (vulkan_shared.c): an image bound to
// dedicated exportable memory, and an exportable timeline semaphore, its
// timeline, each shared through the platform's handle: an NT handle on
// Windows, a file descriptor elsewhere. Both sides make the image alike,
// of every usage a shared texture of its format may take, whatever
// usages the def gives, so that the memory fits it and the importer may
// use it as the maker could. The image is exclusive to the graphics
// family, whatever families the device shares its other images by: a
// device adopted from the program has that one family alone. So its
// passes run on the graphics lane, as an adopted texture's do. Between
// frames the image rests sampled and belongs to VK_QUEUE_FAMILY_EXTERNAL:
// a frame acquires it at its start and releases it at its end.

#ifndef MAUL_RHI_SRC_VULKAN_SHARED_H
#define MAUL_RHI_SRC_VULKAN_SHARED_H

#include "allocator.h"
#include "driver.h"
#include "vulkan_api.h"
#include "vulkan_object.h"

// The device extensions sharing needs, which a device granted
// shared_textures enables.
#define MRHI_VULKAN_SHARING_EXTENSIONS 2
extern const char* const mrhiVulkanSharingExtensions[MRHI_VULKAN_SHARING_EXTENSIONS];

// Whether a physical device shares textures: it offers the extensions,
// each shareable format is exportable and importable as dedicated memory
// of an optimal 2D image of the usages a shared texture takes, and
// timeline semaphores are exportable and importable.
MRHI_NODISCARD bool mrhiVulkanCanShare(const mrhiVulkan* vulkan, const mrhiAllocator* allocator,
                                       VkPhysicalDevice device);

// The formats a shared texture takes (shared_texture.c).
#define MRHI_VULKAN_SHAREABLE 5

// A device's sharing: the functions of the extensions, its adapter's
// identity, its deviceUUID and then its driverUUID, and the usages a
// shared image is made with, by shareable format.
typedef struct mrhiVulkanShares
{
    PFN_vkVoidFunction getMemory;
    PFN_vkVoidFunction getSemaphore;
    PFN_vkVoidFunction importSemaphore;
    uint8_t adapter[MRHI_SHARED_ADAPTER_BYTES];
    VkImageUsageFlags usages[MRHI_VULKAN_SHAREABLE];
} mrhiVulkanShares;

// Reads a device's sharing, which has the extensions enabled: false when
// a function is missing.
MRHI_NODISCARD bool mrhiVulkanLoadSharing(const mrhiVulkan* vulkan, VkPhysicalDevice physical,
                                          VkDevice device, mrhiVulkanShares* sharesOut);

// Makes a texture with mrhi_textureShared: its image on dedicated
// exportable memory, and its timeline at 0. Its handle, never zero;
// mrhi_errorCapacity when the table is full, or what Vulkan says when it
// makes none.
mrhiResult mrhiVulkanMakeShared(mrhiVulkanObjects* objects, const mrhiVulkanShares* shares,
                                const mrhiTextureDef* def, uint64_t* handleOut);

// Describes a shared texture: the adapter's identity, the memory's
// bytes, new handles to its memory and its timeline, and an id from the
// platform's random source. mrhi_errorPlatform when Vulkan makes no
// handle or the platform no id.
mrhiResult mrhiVulkanExportShared(const mrhiVulkanObjects* objects, const mrhiVulkanShares* shares,
                                  uint64_t texture, mrhiSharedTexture* sharedOut);

// Opens a texture another device shares, its image made as the maker's
// was: its handle, never zero. The handles stay
// the program's. mrhi_errorUnsupported for another adapter's,
// mrhi_errorInvalid for a handle Vulkan refuses as naming nothing,
// mrhi_errorPlatform for another failure or memory other than described,
// mrhi_errorMemory when Vulkan has none for it, and mrhi_errorCapacity when
// the table is full.
mrhiResult mrhiVulkanImportShared(mrhiVulkanObjects* objects, const mrhiVulkanShares* shares,
                                  const mrhiSharedTexture* shared, const mrhiTextureDef* def,
                                  uint64_t* handleOut);

// Whether a shared texture's timeline holds exactly a value.
MRHI_NODISCARD bool mrhiVulkanSharedReady(const mrhiVulkanObjects* objects, uint64_t texture,
                                          uint64_t value);

#endif // MAUL_RHI_SRC_VULKAN_SHARED_H
