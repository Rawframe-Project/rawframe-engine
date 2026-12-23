// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Queries on Vulkan: each query set a frame may write reset once at its
// start, occlusion and statistics queries around work, a pass's
// timestamps at its start and end, and resolves that copy the queries
// the frame wrote and write 0 for the others.

#ifndef MAUL_RHI_SRC_VULKAN_QUERY_H
#define MAUL_RHI_SRC_VULKAN_QUERY_H

#include "vulkan_pass.h"

// Resets the query sets the frame's passes name and those it counts
// statistics in, before its first pass. One it only resolves is not reset.
void mrhiVulkanResetQueries(const mrhiVulkanRecording* recording);

// Writes the pass's timestamp at its start or its end, if it has one.
void mrhiVulkanPassTimestamp(const mrhiVulkanRecording* recording, bool end);

// Records an occlusion or statistics query's start or end, or a resolve.
void mrhiVulkanQuery(mrhiVulkanRecording* recording, const mrhiCommand* command);

#endif // MAUL_RHI_SRC_VULKAN_QUERY_H
