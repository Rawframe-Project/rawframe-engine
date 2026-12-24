// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The Vulkan driver's guard of a pass's indirect dispatches, whose
// counts are copied and checked before the pass begins. Included by the
// driver's files only.

#ifndef MAUL_RHI_SRC_VULKAN_GUARD_H
#define MAUL_RHI_SRC_VULKAN_GUARD_H

#include "vulkan_pass.h"

// Copies the counts of every indirect dispatch in the pass into the
// slot's guard buffer, where the library's kernel zeroes those that pass
// workgroupsPerDimension, since Vulkan leaves such a dispatch undefined,
// or 2^32 - 1 workgroups, or invocations, for a pipeline reading a
// flattened index. After the pass's barriers and before it sets a
// pipeline. A pass never writes a buffer it reads arguments from, so the
// counts are final here.
void mrhiVulkanGuardPass(mrhiVulkanRecording* recording);

// Where in the guard buffer the counts of the pass's next indirect
// dispatch lie: asked once for each, in the pass's order.
VkDeviceSize mrhiVulkanTakeGuarded(mrhiVulkanRecording* recording);

#endif // MAUL_RHI_SRC_VULKAN_GUARD_H
