// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The objects a device owns, as generation-checked ids over its tables:
// each def checked, the driver asked to make the object, and a
// destruction that ends the id at once.

#include "capabilities_core.h"
#include "device_core.h"
#include "heap_core.h"
#include "label.h"

#include <math.h>

#define SAMPLER_DEF_COOKIE 0x6D727361u
#define BUFFER_DEF_COOKIE  0x6D726275u

mrhiSamplerDef mrhiDefaultSamplerDef(void)
{
    mrhiSamplerDef def = {0};
    def.cookie = SAMPLER_DEF_COOKIE;
    def.magFilter = mrhi_filterNearest;
    def.minFilter = mrhi_filterNearest;
    def.mipFilter = mrhi_filterNearest;
    def.addressU = mrhi_addressClampToEdge;
    def.addressV = mrhi_addressClampToEdge;
    def.addressW = mrhi_addressClampToEdge;
    def.lodMin = 0.0f;
    def.lodMax = 32.0f;
    def.maxAnisotropy = 1;
    def.compare = mrhi_compareNone;
    return def;
}

// Whether a sampler def's values are in range: known enums, finite
// levels of detail in order (NaN refused), and anisotropy only with
// linear filtering.
MRHI_NODISCARD static bool IsSamplerDefValid(const mrhiSamplerDef* def)
{
    bool filters = (uint32_t)def->magFilter <= mrhi_filterLinear &&
                   (uint32_t)def->minFilter <= mrhi_filterLinear &&
                   (uint32_t)def->mipFilter <= mrhi_filterLinear;
    bool address = (uint32_t)def->addressU <= mrhi_addressMirrorRepeat &&
                   (uint32_t)def->addressV <= mrhi_addressMirrorRepeat &&
                   (uint32_t)def->addressW <= mrhi_addressMirrorRepeat;
    // WebGPU's clamps are WebIDL floats, which refuse an infinity, so a
    // finite lodMax keeps lodMin finite too.
    bool lod = def->lodMin >= 0.0f && def->lodMax >= def->lodMin && isfinite(def->lodMax);
    bool linear = def->magFilter == mrhi_filterLinear && def->minFilter == mrhi_filterLinear &&
                  def->mipFilter == mrhi_filterLinear;
    // Any anisotropy of 1 or more, as WebGPU's, which the drivers clamp to
    // what the device takes.
    bool anisotropy = def->maxAnisotropy >= 1 && (def->maxAnisotropy == 1 || linear);
    return filters && address && lod && anisotropy && (uint32_t)def->compare <= mrhi_compareAlways;
}

mrhiResult mrhiCreateSampler(mrhiDevice* device, const mrhiSamplerDef* def,
                             mrhiSamplerId* samplerOut)
{
    if (samplerOut != nullptr)
    {
        *samplerOut = (mrhiSamplerId){0};
    }
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (device->allocatorGuard.busy)
    {
        return mrhiDeviceBusy(device);
    }
    if (def == nullptr || samplerOut == nullptr)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticNullArgument);
    }
    mrhiResult status = mrhiCheckObjectDef(device, MRHI_DEF_HEAD(def), SAMPLER_DEF_COOKIE);
    if (status != mrhi_success)
    {
        return status;
    }
    if (!IsSamplerDefValid(def))
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticSamplerDef);
    }
    status = mrhiDeviceUsable(device);
    if (status != mrhi_success)
    {
        return status;
    }
    uint32_t index1 = 0;
    uint32_t generation = 0;
    if (!mrhiPoolAcquire(&device->samplers, &index1, &generation))
    {
        return mrhi_errorCapacity;
    }
    uint64_t handle = 0;
    mrhiSamplerDef driverDef = *def;
    mrhiDropLabel(&driverDef.label, &driverDef.labelLength);
    status = mrhiDriverStatus(
        device, device->driver.vtable->createSampler(device->driver.self, &driverDef, &handle));
    if (status != mrhi_success)
    {
        mrhiPoolUnacquire(&device->samplers, index1);
        return status;
    }
    device->samplerSlots[index1 - 1] = (mrhiSamplerSlot){
        .handle = handle,
        .comparison = def->compare != mrhi_compareNone,
        .filtering = def->magFilter == mrhi_filterLinear || def->minFilter == mrhi_filterLinear ||
                     def->mipFilter == mrhi_filterLinear,
    };
    *samplerOut = (mrhiSamplerId){index1, generation};
    return mrhi_success;
}

mrhiResult mrhiDestroySampler(mrhiDevice* device, mrhiSamplerId sampler)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (device->allocatorGuard.busy)
    {
        return mrhiDeviceBusy(device);
    }
    if (!mrhiPoolIsLive(&device->samplers, sampler.index1, sampler.generation))
    {
        return mrhi_errorStale;
    }
    if (device->samplerSlots[sampler.index1 - 1].heapRefs > 0)
    {
        mrhiForgetHeapObject(device, mrhiHeapObjectSampler, sampler.index1);
    }
    device->driver.vtable->destroySampler(device->driver.self,
                                          device->samplerSlots[sampler.index1 - 1].handle);
    mrhiPoolRelease(&device->samplers, sampler.index1);
    return mrhi_success;
}

mrhiBufferDef mrhiDefaultBufferDef(void)
{
    mrhiBufferDef def = {0};
    def.cookie = BUFFER_DEF_COOKIE;
    return def;
}

mrhiResult mrhiCheckBufferShape(mrhiDevice* device, const mrhiBufferDef* def)
{
    mrhiResult status = mrhiCheckObjectDef(device, MRHI_DEF_HEAD(def), BUFFER_DEF_COOKIE);
    if (status != mrhi_success)
    {
        return status;
    }
    // Any size, as WebGPU's: copies, clears and ranges keep to fours.
    return MRHI_DEVICE_LIMIT(device, bufferBytes, def->size);
}

mrhiResult mrhiCreateBuffer(mrhiDevice* device, const mrhiBufferDef* def, mrhiBufferId* bufferOut)
{
    if (bufferOut != nullptr)
    {
        *bufferOut = (mrhiBufferId){0};
    }
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (device->allocatorGuard.busy)
    {
        return mrhiDeviceBusy(device);
    }
    if (def == nullptr || bufferOut == nullptr)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticNullArgument);
    }
    mrhiResult status = mrhiCheckBufferShape(device, def);
    if (status != mrhi_success)
    {
        return status;
    }
    if (def->usage == 0 || (def->usage & ~mrhiBufferUsageKnown) != 0)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticBufferUsage);
    }
    status = mrhiDeviceUsable(device);
    if (status != mrhi_success)
    {
        return status;
    }
    uint32_t index1 = 0;
    uint32_t generation = 0;
    if (!mrhiPoolAcquire(&device->buffers, &index1, &generation))
    {
        return mrhi_errorCapacity;
    }
    uint64_t handle = 0;
    mrhiBufferDef driverDef = *def;
    mrhiDropLabel(&driverDef.label, &driverDef.labelLength);
    driverDef.size = mrhiBufferAllocation(def->size);
    // Its first frame zeroes it with a clear, a copy into it.
    driverDef.usage |= mrhi_bufferCopyDestination;
    status = mrhiDriverStatus(
        device, device->driver.vtable->createBuffer(device->driver.self, &driverDef, &handle));
    if (status != mrhi_success)
    {
        mrhiPoolUnacquire(&device->buffers, index1);
        return status;
    }
    device->bufferSlots[index1 - 1] =
        (mrhiBufferSlot){.handle = handle, .size = def->size, .usage = def->usage, .fresh = true};
    *bufferOut = (mrhiBufferId){index1, generation};
    return mrhi_success;
}

mrhiResult mrhiDestroyBuffer(mrhiDevice* device, mrhiBufferId buffer)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (device->allocatorGuard.busy)
    {
        return mrhiDeviceBusy(device);
    }
    if (!mrhiPoolIsLive(&device->buffers, buffer.index1, buffer.generation))
    {
        return mrhi_errorStale;
    }
    if (device->bufferSlots[buffer.index1 - 1].heapRefs > 0)
    {
        mrhiForgetHeapObject(device, mrhiHeapObjectBuffer, buffer.index1);
    }
    device->driver.vtable->destroyBuffer(device->driver.self,
                                         device->bufferSlots[buffer.index1 - 1].handle);
    mrhiPoolRelease(&device->buffers, buffer.index1);
    return mrhi_success;
}

void mrhiDestroyObjects(mrhiDevice* device)
{
    // The id of a free slot is stale, which its call answers and no more.
    for (uint32_t i = 1; i <= device->textures.capacity; ++i)
    {
        (void)mrhiDestroyTexture(device, (mrhiTextureId){i, device->textures.generations[i - 1]});
    }
    for (uint32_t i = 1; i <= device->buffers.capacity; ++i)
    {
        (void)mrhiDestroyBuffer(device, (mrhiBufferId){i, device->buffers.generations[i - 1]});
    }
    for (uint32_t i = 1; i <= device->samplers.capacity; ++i)
    {
        (void)mrhiDestroySampler(device, (mrhiSamplerId){i, device->samplers.generations[i - 1]});
    }
    for (uint32_t i = 1; i <= device->querySets.capacity; ++i)
    {
        (void)mrhiDestroyQuerySet(device,
                                  (mrhiQuerySetId){i, device->querySets.generations[i - 1]});
    }
}
