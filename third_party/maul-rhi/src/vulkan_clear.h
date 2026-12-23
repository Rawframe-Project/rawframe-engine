// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The library's clears of whole textures on Vulkan (vulkan_clear.c).

#ifndef MAUL_RHI_SRC_VULKAN_CLEAR_H
#define MAUL_RHI_SRC_VULKAN_CLEAR_H

#include "command.h"
#include "vulkan_pass.h"

// Clears a whole texture in the transfer destination layout: one clear
// of every mip and layer for a color or depth format, copies for a
// compressed one.
void mrhiVulkanClearTexture(const mrhiVulkanRecording* recording, const mrhiCommand* command);

#endif // MAUL_RHI_SRC_VULKAN_CLEAR_H
