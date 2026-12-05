// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The offline backend's scripted devices. Each call checks what the
// host passes and then changes the device table exactly as a platform
// report would. A device made to refuse streams holds every stream on
// it as a platform that cannot reopen it does, and lets them go when it
// takes them again; a stream that moves onto or off it, as a default
// moves, is held or let go the same way.

#include "maul-audio/offline.h"

#include "clock.h"
#include "context.h"
#include "device.h"
#include "follow.h"

#define OFFLINE_DEVICE_DEF_COOKIE 0x6D616F64u
#define OFFLINE_MIN_RATE          8000u
#define OFFLINE_MAX_RATE          384000u

maudOfflineDeviceDef maudDefaultOfflineDeviceDef(void)
{
    return (maudOfflineDeviceDef){
        .cookie = OFFLINE_DEVICE_DEF_COOKIE,
        .direction = maud_directionOutput,
        .layout = maud_layoutStereo,
        .sampleRate = 48000,
        .form = maud_formUnknown,
        .name = nullptr,
        .nameLength = 0,
        .key = nullptr,
        .keyLength = 0,
    };
}

// Checks that a scripted change may be made on context now.
static maudResult CheckOffline(maudContext* context)
{
    if (context == nullptr)
    {
        return maud_errorInvalid;
    }
    if (context->def.backend != maud_backendOffline)
    {
        return maud_errorUnsupported;
    }
    if (maudRefuseControl(context))
    {
        return maud_errorBusy;
    }
    return maud_success;
}

// Holds each stream on a refusing device as a failed reopen does, and
// lets go one held so whose device takes it again: on another device, a
// move has already resumed it.
static void ApplyRefusals(maudContext* context)
{
    int64_t now = maudNowNanoseconds();
    for (uint32_t i = 0; i < context->streams.capacity; ++i)
    {
        maudStreamSlot* slot = &context->streams.slots[i];
        const maudStreamBinding* binding = &slot->core.binding;
        if (!slot->live || binding->current.index1 == 0)
        {
            continue;
        }
        const maudDeviceSlot* device = maudFindDevice(context, binding->current);
        bool refused = device != nullptr && device->refusal != maud_success;
        if (refused && binding->suspension == maud_suspendNone)
        {
            maudReportReopen(context, slot, false, now);
        }
        else if (!refused && binding->suspension == maud_suspendPlatform)
        {
            maudReportReopen(context, slot, true, now);
        }
    }
}

MAUD_NODISCARD static bool DefValid(const maudOfflineDeviceDef* def)
{
    return def->cookie == OFFLINE_DEVICE_DEF_COOKIE &&
           (uint32_t)def->direction <= maud_directionInput &&
           (uint32_t)def->form <= maud_formDigital && maudGetLayoutChannelCount(def->layout) != 0 &&
           def->sampleRate >= OFFLINE_MIN_RATE && def->sampleRate <= OFFLINE_MAX_RATE &&
           (def->name != nullptr || def->nameLength == 0) &&
           (def->key != nullptr || def->keyLength == 0);
}

maudResult maudCreateOfflineDevice(maudContext* context, const maudOfflineDeviceDef* def,
                                   maudDeviceId* deviceOut)
{
    if (deviceOut != nullptr)
    {
        *deviceOut = (maudDeviceId){0, 0};
    }
    maudResult result = CheckOffline(context);
    if (result != maud_success)
    {
        return result;
    }
    if (def == nullptr || deviceOut == nullptr || !DefValid(def))
    {
        maudCountMisuse(context);
        return maud_errorInvalid;
    }
    maudDeviceSpec spec = {
        .info = {.direction = def->direction,
                 .nativeLayout = def->layout,
                 .nativeSampleRate = def->sampleRate,
                 .minSampleRate = OFFLINE_MIN_RATE,
                 .maxSampleRate = OFFLINE_MAX_RATE,
                 .form = def->form,
                 .spatializer = def->direction == maud_directionOutput ? maud_spatializerNone
                                                                       : maud_spatializerUnknown},
        .name = def->name,
        .nameLength = def->nameLength,
        .key = def->key,
        .keyLength = def->keyLength,
    };
    result = maudAddDevice(context, &spec, deviceOut);
    ApplyRefusals(context);
    return result;
}

maudResult maudDestroyOfflineDevice(maudContext* context, maudDeviceId device)
{
    maudResult result = CheckOffline(context);
    if (result != maud_success)
    {
        return result;
    }
    maudDeviceSlot* slot = maudFindDevice(context, device);
    if (slot == nullptr)
    {
        return maud_errorStale;
    }
    maudRemoveDevice(context, slot);
    ApplyRefusals(context);
    return maud_success;
}

maudResult maudOfflineDevice_SetDefault(maudContext* context, maudDeviceId device,
                                        maudDeviceRole role)
{
    maudResult result = CheckOffline(context);
    if (result != maud_success)
    {
        return result;
    }
    if ((uint32_t)role > maud_roleCommunications)
    {
        maudCountMisuse(context);
        return maud_errorInvalid;
    }
    if (maudFindDevice(context, device) == nullptr)
    {
        return maud_errorStale;
    }
    maudSetDefaultDevice(context, role, device);
    ApplyRefusals(context);
    return maud_success;
}

maudResult maudOfflineDevice_SetRefusal(maudContext* context, maudDeviceId device,
                                        maudResult refusal)
{
    maudResult result = CheckOffline(context);
    if (result != maud_success)
    {
        return result;
    }
    if (refusal != maud_success && refusal != maud_errorPlatform &&
        refusal != maud_errorUnsupported)
    {
        maudCountMisuse(context);
        return maud_errorInvalid;
    }
    maudDeviceSlot* slot = maudFindDevice(context, device);
    if (slot == nullptr)
    {
        return maud_errorStale;
    }
    slot->refusal = refusal;
    ApplyRefusals(context);
    return maud_success;
}

maudResult maudOfflineDevice_SetForm(maudContext* context, maudDeviceId device, maudDeviceForm form)
{
    maudResult result = CheckOffline(context);
    if (result != maud_success)
    {
        return result;
    }
    if ((uint32_t)form > maud_formDigital)
    {
        maudCountMisuse(context);
        return maud_errorInvalid;
    }
    maudDeviceSlot* slot = maudFindDevice(context, device);
    if (slot == nullptr)
    {
        return maud_errorStale;
    }
    maudSetDeviceForm(context, slot, form);
    return maud_success;
}

maudResult maudOfflineDevice_SetFormat(maudContext* context, maudDeviceId device,
                                       maudChannelLayout layout, uint32_t sampleRate)
{
    maudResult result = CheckOffline(context);
    if (result != maud_success)
    {
        return result;
    }
    if (maudGetLayoutChannelCount(layout) == 0 || sampleRate < OFFLINE_MIN_RATE ||
        sampleRate > OFFLINE_MAX_RATE)
    {
        maudCountMisuse(context);
        return maud_errorInvalid;
    }
    maudDeviceSlot* slot = maudFindDevice(context, device);
    if (slot == nullptr)
    {
        return maud_errorStale;
    }
    maudDeviceInfo info = slot->info;
    info.nativeLayout = layout;
    info.nativeSampleRate = sampleRate;
    if (maudSetDeviceFormat(context, slot, &info))
    {
        maudRefreshNativeRates(context);
    }
    return maud_success;
}

maudResult maudOfflineDevice_SetSpatializer(maudContext* context, maudDeviceId device,
                                            maudPlatformSpatializer spatializer, bool headTracking,
                                            uint32_t objectCount)
{
    maudResult result = CheckOffline(context);
    if (result != maud_success)
    {
        return result;
    }
    if ((uint32_t)spatializer > maud_spatializerOn ||
        (objectCount > 0 && spatializer != maud_spatializerOn))
    {
        maudCountMisuse(context);
        return maud_errorInvalid;
    }
    maudDeviceSlot* slot = maudFindDevice(context, device);
    if (slot == nullptr)
    {
        return maud_errorStale;
    }
    if (slot->info.direction != maud_directionOutput)
    {
        maudCountMisuse(context);
        return maud_errorInvalid;
    }
    maudDeviceInfo info = slot->info;
    info.spatializer = spatializer;
    info.headTracking = headTracking;
    info.spatialObjectCount = objectCount;
    maudSetDeviceSpatializer(context, slot, &info);
    return maud_success;
}
