// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The image views a Vulkan device's frames take for their targets and
// bindings, kept for the frames after them. Included by the driver's
// files only.

#ifndef MAUL_RHI_SRC_VULKAN_VIEW_H
#define MAUL_RHI_SRC_VULKAN_VIEW_H

#include "driver.h"
#include "vulkan_api.h"

// The frames in a row that leave a view unused before it is destroyed.
#define MRHI_VULKAN_IDLE_VIEWS 16

// An image that views are taken of, with a number the device gives no
// other. Its handle alone would not do: Vulkan may give it again to an
// image made after this one is gone, and a program may destroy an image it
// lent while the texture made from it still exists.
typedef struct mrhiVulkanViewed
{
    VkImage image;
    uint64_t number;
} mrhiVulkanViewed;

// What a view is: its type, format, aspects and part, and the one use
// it has, so that a format the image's other usages refuse still views.
typedef struct mrhiVulkanViewShape
{
    VkImageViewType type;
    mrhiFormat format;
    VkImageAspectFlags aspects;
    uint32_t mip;
    uint32_t mips;
    uint32_t layer;
    uint32_t layers;
    VkImageUsageFlags usage;
} mrhiVulkanViewShape;

// A kept view, and the serial of the last frame that takes it. The links
// are indices plus one, 0 for none: the next with its hash, or the next
// free one; its image's others, or the next to be destroyed; and those
// used before and after it.
typedef struct mrhiVulkanView
{
    VkImageView view;
    uint64_t number;
    mrhiVulkanViewShape shape;
    uint64_t serial;
    uint32_t next;
    uint32_t imageBefore;
    uint32_t imageAfter;
    uint32_t older;
    uint32_t newer;
} mrhiVulkanView;

typedef struct mrhiVulkanViews
{
    const mrhiVulkanDevice* api;
    VkDevice device;
    VkFormat depthStencil;
    mrhiVulkanView* entries;
    uint32_t capacity;
    // The entries ever taken, and those given back.
    uint32_t taken;
    uint32_t free;
    // The first entry of each hash, of an image with its shape and of an
    // image alone; a power of two of each.
    uint32_t* byShape;
    uint32_t* byImage;
    uint32_t bucketCount;
    // The ends of the entries in the order of their last use, and the
    // first of those whose image is gone while a frame may use them.
    uint32_t oldest;
    uint32_t newest;
    uint32_t dropped;
    // The last frame the driver has seen finish.
    uint64_t finished;
    // The numbers given.
    uint64_t numbers;
} mrhiVulkanViews;

// The buckets a capacity takes.
uint32_t mrhiVulkanViewBuckets(uint32_t capacity);

// Gives the first of so many new numbers in a row, for as many images.
uint64_t mrhiVulkanNumberImages(mrhiVulkanViews* views, uint32_t count);

// A view of an image for the frame of a serial, a kept one or a new one.
// Given keep as false, always a new one, not kept, as the image may be gone
// when the frame has finished. A new one is not kept either where frames
// that have not finished use all there is room for. The caller destroys
// one not kept with the frame.
MRHI_NODISCARD VkResult mrhiVulkanTakeView(mrhiVulkanViews* views, const mrhiVulkanViewed* image,
                                           const mrhiVulkanViewShape* shape, uint64_t serial,
                                           VkImageView* viewOut, bool* keep);

// Lets the views of the image of a number go, as the image ends. Those a
// frame may still use are destroyed when it has finished; idle says that
// none does.
void mrhiVulkanDropViews(mrhiVulkanViews* views, uint64_t number, bool idle);

// Notes that the frame of a serial has finished, and destroys the views
// that may go with it.
void mrhiVulkanFinishViews(mrhiVulkanViews* views, uint64_t serial);

// Notes that the frame of a serial failed: nothing it took runs.
void mrhiVulkanFailViews(mrhiVulkanViews* views, uint64_t serial);

// Destroys every view, on an idle device.
void mrhiVulkanCloseViews(mrhiVulkanViews* views);

#endif // MAUL_RHI_SRC_VULKAN_VIEW_H
