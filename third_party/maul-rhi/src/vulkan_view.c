// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A Vulkan device's kept image views (vulkan_view.h). A frame like the
// engine's takes two thousand views of a hundred images, most of them the
// same again and again, and making one costs the CPU about 0.4 us. A view
// never changes, so one serves every frame in flight.
//
// A view is found by its image's number, never by the handle, which may
// come back for another image. What ends an image lets its views go with
// it, so that none waits to be unused for long.

#include "vulkan_view.h"

#include "invariant.h"
#include "vulkan_adapter.h"

#include <string.h>

uint32_t mrhiVulkanViewBuckets(uint32_t capacity)
{
    uint32_t count = 1;
    while (count < capacity && count < 1u << 31)
    {
        count *= 2;
    }
    return count;
}

static uint64_t Mix(uint64_t hash, uint64_t value)
{
    hash = (hash ^ value) * UINT64_C(0x9E3779B97F4A7C15);
    return hash ^ (hash >> 32);
}

static uint32_t* ImageBucket(const mrhiVulkanViews* views, uint64_t number)
{
    return &views->byImage[Mix(0, number) & (views->bucketCount - 1)];
}

static uint32_t* ShapeBucket(const mrhiVulkanViews* views, uint64_t number,
                             const mrhiVulkanViewShape* shape)
{
    uint64_t hash = Mix(0, number);
    hash = Mix(hash, (uint64_t)shape->type << 32 | (uint64_t)shape->format);
    hash = Mix(hash, (uint64_t)shape->aspects << 32 | shape->usage);
    hash = Mix(hash, (uint64_t)shape->mip << 32 | shape->mips);
    hash = Mix(hash, (uint64_t)shape->layer << 32 | shape->layers);
    return &views->byShape[hash & (views->bucketCount - 1)];
}

MRHI_NODISCARD static bool IsSame(const mrhiVulkanViewShape* a, const mrhiVulkanViewShape* b)
{
    return a->type == b->type && a->format == b->format && a->aspects == b->aspects &&
           a->mip == b->mip && a->mips == b->mips && a->layer == b->layer &&
           a->layers == b->layers && a->usage == b->usage;
}

// Takes an entry out of the order of use.
static void Unorder(mrhiVulkanViews* views, uint32_t index1)
{
    const mrhiVulkanView* entry = &views->entries[index1 - 1];
    *(entry->older != 0 ? &views->entries[entry->older - 1].newer : &views->oldest) = entry->newer;
    *(entry->newer != 0 ? &views->entries[entry->newer - 1].older : &views->newest) = entry->older;
}

// Puts an entry last in the order of use, for the frame of a serial.
static void Order(mrhiVulkanViews* views, uint32_t index1, uint64_t serial)
{
    mrhiVulkanView* entry = &views->entries[index1 - 1];
    entry->serial = serial;
    entry->older = views->newest;
    entry->newer = 0;
    *(views->newest != 0 ? &views->entries[views->newest - 1].newer : &views->oldest) = index1;
    views->newest = index1;
}

// Takes an entry out of the order and of both tables, so that no frame
// finds it.
static void Unlink(mrhiVulkanViews* views, uint32_t index1)
{
    const mrhiVulkanView* entry = &views->entries[index1 - 1];
    Unorder(views, index1);
    uint32_t* link = ShapeBucket(views, entry->number, &entry->shape);
    while (*link != index1)
    {
        MRHI_ASSERT(*link != 0);
        link = &views->entries[*link - 1].next;
    }
    *link = entry->next;
    *(entry->imageBefore != 0 ? &views->entries[entry->imageBefore - 1].imageAfter
                              : ImageBucket(views, entry->number)) = entry->imageAfter;
    if (entry->imageAfter != 0)
    {
        views->entries[entry->imageAfter - 1].imageBefore = entry->imageBefore;
    }
}

// Destroys an unlinked entry's view and gives the entry back.
static void Destroy(mrhiVulkanViews* views, uint32_t index1)
{
    mrhiVulkanView* entry = &views->entries[index1 - 1];
    views->api->vkDestroyImageView(views->device, entry->view, nullptr);
    *entry = (mrhiVulkanView){.next = views->free};
    views->free = index1;
}

// An entry for a new view: a free one, or the one used longest ago when
// no frame uses it; 0 for none.
static uint32_t TakeEntry(mrhiVulkanViews* views)
{
    if (views->free == 0 && views->taken < views->capacity)
    {
        return ++views->taken;
    }
    uint32_t oldest = views->oldest;
    if (views->free == 0 && oldest != 0 && views->entries[oldest - 1].serial <= views->finished)
    {
        Unlink(views, oldest);
        Destroy(views, oldest);
    }
    uint32_t index1 = views->free;
    views->free = index1 != 0 ? views->entries[index1 - 1].next : 0;
    return index1;
}

uint64_t mrhiVulkanNumberImages(mrhiVulkanViews* views, uint32_t count)
{
    uint64_t first = views->numbers + 1;
    views->numbers += count;
    return first;
}

VkResult mrhiVulkanTakeView(mrhiVulkanViews* views, const mrhiVulkanViewed* image,
                            const mrhiVulkanViewShape* shape, uint64_t serial, VkImageView* viewOut,
                            bool* keep)
{
    MRHI_ASSERT(image->number != 0);
    uint32_t* bucket = ShapeBucket(views, image->number, shape);
    for (uint32_t at = *keep ? *bucket : 0; at != 0; at = views->entries[at - 1].next)
    {
        const mrhiVulkanView* entry = &views->entries[at - 1];
        if (entry->number == image->number && IsSame(&entry->shape, shape))
        {
            Unorder(views, at);
            Order(views, at, serial);
            *viewOut = entry->view;
            return VK_SUCCESS;
        }
    }
    const VkImageViewUsageCreateInfo usage = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO,
        .usage = shape->usage,
    };
    const VkImageViewCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .pNext = &usage,
        .image = image->image,
        .viewType = shape->type,
        .format = mrhiVulkanFormat(shape->format, views->depthStencil),
        .subresourceRange = {shape->aspects, shape->mip, shape->mips, shape->layer, shape->layers},
    };
    VkResult result = views->api->vkCreateImageView(views->device, &info, nullptr, viewOut);
    if (result != VK_SUCCESS)
    {
        return result;
    }
    uint32_t index1 = *keep ? TakeEntry(views) : 0;
    *keep = index1 != 0;
    if (index1 == 0)
    {
        return VK_SUCCESS;
    }
    // Giving an entry up may have changed the bucket's first.
    uint32_t* siblings = ImageBucket(views, image->number);
    views->entries[index1 - 1] = (mrhiVulkanView){
        .view = *viewOut,
        .number = image->number,
        .shape = *shape,
        .next = *bucket,
        .imageAfter = *siblings,
    };
    if (*siblings != 0)
    {
        views->entries[*siblings - 1].imageBefore = index1;
    }
    *bucket = index1;
    *siblings = index1;
    Order(views, index1, serial);
    return VK_SUCCESS;
}

void mrhiVulkanDropViews(mrhiVulkanViews* views, uint64_t number, bool idle)
{
    if (views->taken == 0)
    {
        return;
    }
    uint32_t at = *ImageBucket(views, number);
    while (at != 0)
    {
        mrhiVulkanView* entry = &views->entries[at - 1];
        uint32_t after = entry->imageAfter;
        if (entry->number == number)
        {
            Unlink(views, at);
            if (idle || entry->serial <= views->finished)
            {
                Destroy(views, at);
            }
            else
            {
                entry->next = views->dropped;
                views->dropped = at;
            }
        }
        at = after;
    }
}

void mrhiVulkanFinishViews(mrhiVulkanViews* views, uint64_t serial)
{
    views->finished = serial;
    uint32_t* link = &views->dropped;
    while (*link != 0)
    {
        uint32_t at = *link;
        mrhiVulkanView* entry = &views->entries[at - 1];
        if (entry->serial > serial)
        {
            link = &entry->next;
            continue;
        }
        *link = entry->next;
        Destroy(views, at);
    }
    while (views->oldest != 0 &&
           views->entries[views->oldest - 1].serial + MRHI_VULKAN_IDLE_VIEWS <= serial)
    {
        uint32_t oldest = views->oldest;
        Unlink(views, oldest);
        Destroy(views, oldest);
    }
}

void mrhiVulkanFailViews(mrhiVulkanViews* views, uint64_t serial)
{
    // The failed frame's are the last in the order. One of them may be in
    // use by the frame before it.
    for (uint32_t at = views->newest; at != 0 && views->entries[at - 1].serial == serial;
         at = views->entries[at - 1].older)
    {
        views->entries[at - 1].serial = serial - 1;
    }
}

void mrhiVulkanCloseViews(mrhiVulkanViews* views)
{
    for (uint32_t i = 0; i < views->taken; ++i)
    {
        views->api->vkDestroyImageView(views->device, views->entries[i].view, nullptr);
    }
    if (views->taken != 0)
    {
        memset(views->byShape, 0, views->bucketCount * sizeof(uint32_t));
        memset(views->byImage, 0, views->bucketCount * sizeof(uint32_t));
    }
    views->taken = 0;
    views->free = 0;
    views->oldest = 0;
    views->newest = 0;
    views->dropped = 0;
}
