// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The fills of a device made with fillTransients on WebGPU
// (webgpu_fill.c), recorded on the open frame of a device's state.

#ifndef MAUL_RHI_SRC_WEBGPU_FILL_H
#define MAUL_RHI_SRC_WEBGPU_FILL_H

#include "command.h"
#include "driver.h"

// Sets every bit of a clear's range of a buffer.
void mrhiWebGpuFillBuffer(int state, const mrhiCommand* command);

// Fills a texture, whose def is given, with a clear's set bits or color.
void mrhiWebGpuFillTexture(int state, const mrhiTextureDef* def, const mrhiCommand* command);

#endif // MAUL_RHI_SRC_WEBGPU_FILL_H
