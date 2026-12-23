// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The fills of a device made with fillTransients on WebGPU, which clears a
// buffer to zeros alone and a texture in a render pass alone: set bits are
// copied from a buffer of them, made at the first fill, and colors and
// depths are the clears of render passes that draw nothing.

#include "webgpu_fill.h"

#include "capabilities_core.h"
#include "invariant.h"
#include "web_js.h"

#include <math.h>
#include <string.h>

// The set bytes fills copy: a row of the widest texture WebGPU has, 16384
// texels of 16 bytes.
#define ONES_BYTES 262144u

// clang-format off
// Makes the device's set bytes, if it has none yet.
EM_JS(void, mrhiJsMakeOnes, (int state, uint32_t size), {
    const self = Module.mrhiGpu.states[state];
    if (!self.ones) {
        self.ones = self.device.createBuffer({
            size,
            usage: GPUBufferUsage.COPY_SRC,
            mappedAtCreation: true,
        });
        new Uint8Array(self.ones.getMappedRange()).fill(255);
        self.ones.unmap();
    }
});

EM_JS(void, mrhiJsCopyOnes, (int state, uint32_t object, double offset, double size), {
    const self = Module.mrhiGpu.states[state];
    const target = self.frame.objects[object];
    for (let done = 0; done < size; done += self.ones.size) {
        self.frame.outside().copyBufferToBuffer(
            self.ones, 0, target, offset + done, Math.min(size - done, self.ones.size));
    }
});

// Copies them over a band of rows of a mip's layer or depth slice.
EM_JS(void, mrhiJsCopyOnesToTexture, (int state, uint32_t object, uint32_t mip, uint32_t y,
                                  uint32_t z, uint32_t width, uint32_t height,
                                  uint32_t bytesPerRow), {
    const self = Module.mrhiGpu.states[state];
    self.frame.outside().copyBufferToTexture(
        {buffer: self.ones, bytesPerRow},
        {texture: self.frame.objects[object], mipLevel: mip, origin: [0, y, z]},
        [width, height, 1]);
});

// Clears one mip and layer, or depth slice, of a frame texture in a render
// pass of its own: a color, or for a depth format its depth and stencil.
EM_JS(void, mrhiJsClearTarget, (int state, uint32_t object, uint32_t mip, uint32_t layer,
                            bool volume, bool depth, bool stencil, float red, float green,
                            float blue, float alpha), {
    const frame = Module.mrhiGpu.states[state].frame;
    const view = frame.view(object, mip, layer, volume);
    const target = {view};
    const pass = {colorAttachments: []};
    if (depth) {
        target.depthLoadOp = 'clear';
        target.depthStoreOp = 'store';
        target.depthClearValue = red;
        if (stencil) {
            target.stencilLoadOp = 'clear';
            target.stencilStoreOp = 'store';
            target.stencilClearValue = green;
        }
        pass.depthStencilAttachment = target;
    } else {
        target.loadOp = 'clear';
        target.storeOp = 'store';
        target.clearValue = [red, green, blue, alpha];
        if (volume) {
            target.depthSlice = layer;
        }
        pass.colorAttachments.push(target);
    }
    frame.outside().beginRenderPass(pass).end();
});

// clang-format on

void mrhiWebGpuFillBuffer(int state, const mrhiCommand* command)
{
    mrhiJsMakeOnes(state, ONES_BYTES);
    mrhiJsCopyOnes(state, command->a, (double)command->c, (double)command->d);
}

// Copies set bytes over a mip's layer or depth slice, in bands of as many
// rows of blocks as they hold.
static void CopyOnes(int state, uint32_t object, const mrhiTextureDef* def, uint32_t mip,
                     uint32_t z)
{
    mrhiFormatBlock block = mrhiGetFormatBlock(def->format);
    uint32_t across =
        ((def->width >> mip > 0 ? def->width >> mip : 1) + block.width - 1) / block.width;
    uint32_t down =
        ((def->height >> mip > 0 ? def->height >> mip : 1) + block.height - 1) / block.height;
    uint32_t pitch = (across * mrhiGetFormatCopy(def->format, mrhi_aspectAll).bytes + 255) & ~255u;
    MRHI_ASSERT(pitch > 0 && pitch <= ONES_BYTES);
    uint32_t rows = ONES_BYTES / pitch;
    for (uint32_t y = 0; y < down; y += rows)
    {
        uint32_t band = down - y < rows ? down - y : rows;
        mrhiJsCopyOnesToTexture(state, object, mip, y * block.height, z, across * block.width,
                                band * block.height, pitch);
    }
}

// WebGPU takes no NaN as a clear's color, so a texture of several samples,
// which nothing copies into, holds the greatest half float instead.
static float FiniteOf(float value)
{
    return isnan(value) ? 65504.0F : value;
}

void mrhiWebGpuFillTexture(int state, const mrhiTextureDef* def, const mrhiCommand* command)
{
    bool volume = def->kind == mrhi_texture3d;
    bool ones = command->b == mrhiClearOnes;
    mrhiColor color = {0};
    memcpy(&color, &command->c, sizeof(color));
    if (ones)
    {
        mrhiJsMakeOnes(state, ONES_BYTES);
    }
    for (uint32_t mip = 0; mip < def->mipLevels; ++mip)
    {
        uint32_t slices = volume ? def->depthOrLayers >> mip : def->depthOrLayers;
        for (uint32_t z = 0; z < (slices > 0 ? slices : 1); ++z)
        {
            if (ones)
            {
                CopyOnes(state, command->a, def, mip, z);
                continue;
            }
            mrhiJsClearTarget(state, command->a, mip, z, volume, mrhiFormatHasDepth(def->format),
                              mrhiFormatHasStencil(def->format), FiniteOf(color.red),
                              FiniteOf(color.green), FiniteOf(color.blue), FiniteOf(color.alpha));
        }
    }
}
