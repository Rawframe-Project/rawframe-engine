// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// What the copies, clears and query resolves of a pass have written on
// Vulkan, which lets transfer commands overlap: the ones that write
// apart may, and one that writes where an earlier one did comes after
// it. A resource's writes are kept as the box around them, so that
// writes beside each other in order, as a program uploads, stay apart.

#ifndef MAUL_RHI_SRC_VULKAN_WRITES_H
#define MAUL_RHI_SRC_VULKAN_WRITES_H

#include "maul-rhi/base.h"

#include <stdbool.h>
#include <stdint.h>

// The resources whose writes are kept: one more, and the next writes
// follow all before them.
#define MRHI_VULKAN_WRITES 16

// The dimensions of a box: a texture's mips, its layers or depth, its
// rows and its columns, or a buffer's bytes in the first.
#define MRHI_VULKAN_BOX 4

// A box of a frame resource (its slot plus one), from and up to a place
// in each dimension.
typedef struct mrhiVulkanWrite
{
    uint32_t object;
    uint64_t from[MRHI_VULKAN_BOX];
    uint64_t to[MRHI_VULKAN_BOX];
} mrhiVulkanWrite;

typedef struct mrhiVulkanWrites
{
    mrhiVulkanWrite kept[MRHI_VULKAN_WRITES];
    uint32_t count;
} mrhiVulkanWrites;

// Adds a write of a pass: whether it must follow those before it, which
// are forgotten then, as everything after it follows them too.
MRHI_NODISCARD static inline bool mrhiVulkanAddWrite(mrhiVulkanWrites* writes,
                                                     const mrhiVulkanWrite* write)
{
    for (uint32_t i = 0; i < writes->count; ++i)
    {
        mrhiVulkanWrite* kept = &writes->kept[i];
        if (kept->object != write->object)
        {
            continue;
        }
        bool meets = true;
        for (uint32_t d = 0; d < MRHI_VULKAN_BOX; ++d)
        {
            meets = meets && write->from[d] < kept->to[d] && kept->from[d] < write->to[d];
        }
        if (meets)
        {
            writes->kept[0] = *write;
            writes->count = 1;
            return true;
        }
        for (uint32_t d = 0; d < MRHI_VULKAN_BOX; ++d)
        {
            kept->from[d] = write->from[d] < kept->from[d] ? write->from[d] : kept->from[d];
            kept->to[d] = write->to[d] > kept->to[d] ? write->to[d] : kept->to[d];
        }
        return false;
    }
    bool full = writes->count == MRHI_VULKAN_WRITES;
    writes->count = full ? 0 : writes->count;
    writes->kept[writes->count++] = *write;
    return full;
}

#endif // MAUL_RHI_SRC_VULKAN_WRITES_H
