// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The library's clears of whole textures on Vulkan: zeros in a new one, or
// what a device that fills transients puts in them.

#include "vulkan_clear.h"

#include "capabilities_core.h"
#include "invariant.h"
#include "vulkan_adapter.h"

#include <math.h>
#include <string.h>

// The regions one copy of zeros takes at most.
#define ZERO_REGIONS 32

// The copies of zeros that cover a mip's layer or depth slice from the
// band of rows of blocks at *nextBand on, at most `room` of them: bands
// of as many rows as the device's zeros hold, each laid out tightly from
// their start, `from` bytes into the buffer. The zeros hold a row of the
// widest texture the device takes. Returns the regions it added.
static uint32_t ZeroRegions(VkBufferImageCopy* regions, uint32_t room, const mrhiTextureDef* def,
                            uint64_t from, uint64_t zeroBytes, uint32_t mip, uint32_t z,
                            uint32_t* nextBand)
{
    mrhiFormatBlock block = mrhiGetFormatBlock(def->format);
    bool volume = def->kind == mrhi_texture3d;
    uint32_t width = def->width >> mip > 0 ? def->width >> mip : 1;
    uint32_t height = def->height >> mip > 0 ? def->height >> mip : 1;
    uint64_t rowBytes = (uint64_t)((width + block.width - 1) / block.width) *
                        mrhiGetFormatCopy(def->format, mrhi_aspectAll).bytes;
    MRHI_ASSERT(rowBytes > 0 && rowBytes <= zeroBytes);
    uint32_t down = (height + block.height - 1) / block.height;
    uint32_t rows = (uint32_t)(zeroBytes / rowBytes);
    uint32_t added = 0;
    for (; *nextBand < down && added < room; *nextBand += rows)
    {
        uint32_t y = *nextBand * block.height;
        regions[added++] = (VkBufferImageCopy){
            .bufferOffset = from,
            .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, volume ? 0 : z, 1},
            .imageOffset = {0, (int32_t)y, volume ? (int32_t)z : 0},
            .imageExtent = {width,
                            height - y < rows * block.height ? height - y : rows * block.height, 1},
        };
    }
    return added;
}

// Clears a compressed texture, which no clear takes, by copies from the
// device's zeros, or the set bytes after them, ZERO_REGIONS at a time.
static void CopyZeros(const mrhiVulkanRecording* recording, mrhiVulkanFrameTexture image, bool ones)
{
    const mrhiTextureDef* def = image.def;
    const mrhiVulkanFrames* frames = recording->frames;
    bool volume = def->kind == mrhi_texture3d;
    VkBufferImageCopy regions[ZERO_REGIONS];
    uint32_t count = 0;
    for (uint32_t mip = 0; mip < def->mipLevels; ++mip)
    {
        uint32_t depth = def->depthOrLayers >> mip > 0 ? def->depthOrLayers >> mip : 1;
        for (uint32_t z = 0; z < (volume ? depth : def->depthOrLayers); ++z)
        {
            uint32_t band = 0;
            uint32_t added = 0;
            do
            {
                added = ZeroRegions(&regions[count], ZERO_REGIONS - count, def,
                                    ones ? frames->zeroBytes : 0, frames->zeroBytes, mip, z, &band);
                count += added;
                if (count == ZERO_REGIONS)
                {
                    frames->api->vkCmdCopyBufferToImage(
                        recording->slot->commands, frames->zeros, image.image,
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, count, regions);
                    count = 0;
                }
            } while (added > 0);
        }
    }
    if (count > 0)
    {
        frames->api->vkCmdCopyBufferToImage(recording->slot->commands, frames->zeros, image.image,
                                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, count, regions);
    }
}

// The value a clear writes to a color format that a clear takes: set bits
// are NaN in a float, the greatest unsigned integer, or -1.
static VkClearColorValue ColorOf(const mrhiCommand* command, mrhiFormat format)
{
    VkClearColorValue value = {0};
    if (command->b == mrhiClearColor)
    {
        memcpy(value.float32, &command->c, sizeof(value.float32));
    }
    else if (command->b == mrhiClearOnes)
    {
        bool integer = format == mrhi_formatR32Uint || format == mrhi_formatR32Sint;
        for (int i = 0; i < 4; ++i)
        {
            // Written by the member the format's type reads.
            if (integer)
            {
                value.uint32[i] = UINT32_MAX;
            }
            else
            {
                value.float32[i] = NAN;
            }
        }
    }
    return value;
}

void mrhiVulkanClearTexture(const mrhiVulkanRecording* recording, const mrhiCommand* command)
{
    mrhiVulkanFrameTexture image = mrhiVulkanFrameImage(recording, command->a);
    const mrhiTextureDef* def = image.def;
    const mrhiVulkanDevice* api = recording->frames->api;
    const VkImageSubresourceRange range = {
        .aspectMask = mrhiVulkanAspect(mrhi_aspectAll, def->format),
        .levelCount = VK_REMAINING_MIP_LEVELS,
        .layerCount = VK_REMAINING_ARRAY_LAYERS,
    };
    if (mrhiFormatHasDepth(def->format) || mrhiFormatHasStencil(def->format))
    {
        mrhiColor color = {0};
        memcpy(&color, &command->c, command->b == mrhiClearColor ? sizeof(color) : 0);
        const VkClearDepthStencilValue value = {color.red, (uint32_t)color.green};
        api->vkCmdClearDepthStencilImage(recording->slot->commands, image.image,
                                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &value, 1, &range);
        return;
    }
    mrhiFormatBlock block = mrhiGetFormatBlock(def->format);
    if (block.width == 1 && block.height == 1)
    {
        const VkClearColorValue value = ColorOf(command, def->format);
        api->vkCmdClearColorImage(recording->slot->commands, image.image,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &value, 1, &range);
        return;
    }
    CopyZeros(recording, image, command->b == mrhiClearOnes);
}
