// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Present times: a request on a surface image of the open frame, given
// its frame's token when the frame is submitted, answered by the driver
// once the frame has finished, often a few frames later, and taken out
// once by the program. Records are found by scanning, the presentTimings
// budget being small, and each owed answer holds its room in the queue.

#include "capabilities_core.h"
#include "device_core.h"
#include "host_clock.h"
#include "invariant.h"
#include "outputs.h"

#include "generated/out_copies.h"

// Driver answers moved at a time.
#define TIMES_BATCH 8

// How far past the host's clock a target may lie, in nanoseconds: the
// bound an answer keeps, so that a target from the wrong clock, or far
// ahead by mistake, never holds a swapchain or a present time's room.
#define TARGET_HORIZON_NS UINT64_C(1000000000)

mrhiResult mrhiResource_RequestPresentTime(mrhiDevice* device, mrhiResourceId resource,
                                           mrhiRequestId* requestOut)
{
    if (requestOut != nullptr)
    {
        *requestOut = (mrhiRequestId){0};
    }
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (device->allocatorGuard.busy)
    {
        return mrhiDeviceBusy(device);
    }
    if (requestOut == nullptr)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticNullArgument);
    }
    if (!MRHI_PRESENT_TIMES || !device->features.presentTiming)
    {
        return mrhi_errorUnsupported;
    }
    if (!device->frameOpen || device->frameCompiled)
    {
        return mrhi_errorState;
    }
    uint32_t index1 = mrhiFindFrameResource(device, resource);
    if (index1 == 0)
    {
        return mrhi_errorStale;
    }
    mrhiFrameResource* found = &device->frameResources[index1 - 1];
    if (found->kind != mrhiSurfaceImage || found->timed)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticPresentTimeRequest);
    }
    mrhiPresentTimeRecord* record = device->presentTimes;
    mrhiPresentTimeRecord* end = record + device->budgets.presentTimings;
    while (record != end && record->state != mrhiPresentTimeFree)
    {
        ++record;
    }
    if (record == end)
    {
        return mrhiDeviceFull(device, mrhi_diagnosticPresentTimings);
    }
    // Room for its answer and its frame's.
    if (mrhiAnswerRoom(device) < 2)
    {
        return mrhiDeviceFull(device, mrhi_diagnosticNotifications);
    }
    *record = (mrhiPresentTimeRecord){
        .request = mrhiTakeDeviceRequest(device),
        .state = mrhiPresentTimeRequested,
        .resource = index1,
    };
    ++device->presentTimesOwed;
    found->timed = true;
    *requestOut = (mrhiRequestId){record->request, 1};
    return mrhi_success;
}

mrhiResult mrhiResource_SetTargetTime(mrhiDevice* device, mrhiResourceId resource,
                                      uint64_t targetNs)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (device->allocatorGuard.busy)
    {
        return mrhiDeviceBusy(device);
    }
    if (!MRHI_PRESENT_TIMES || !device->features.presentTimingTarget)
    {
        return mrhi_errorUnsupported;
    }
    if (!device->frameOpen || device->frameCompiled)
    {
        return mrhi_errorState;
    }
    uint32_t index1 = mrhiFindFrameResource(device, resource);
    if (index1 == 0)
    {
        return mrhi_errorStale;
    }
    mrhiFrameResource* found = &device->frameResources[index1 - 1];
    if (found->kind != mrhiSurfaceImage)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticPresentTarget);
    }
    uint64_t now = mrhiHostNs();
    if (targetNs > now && targetNs - now > TARGET_HORIZON_NS)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticPresentTargetHorizon);
    }
    found->targetNs = targetNs;
    return mrhi_success;
}

// Answers a record with an outcome and a time, and queues the answer,
// whose room it held.
static void Answer(mrhiDevice* device, mrhiPresentTimeRecord* record, mrhiResult outcome,
                   mrhiPresentTime time)
{
    MRHI_ASSERT(device->presentTimesOwed > 0);
    record->state = mrhiPresentTimeAnswered;
    record->outcome = outcome;
    record->time = time;
    --device->presentTimesOwed;
    mrhiQueueAnswer(device, mrhi_devicePresentTimed, record->request, outcome);
}

bool mrhiMovePresentTimes(mrhiDevice* device, mrhiPresentTimeState from, mrhiPresentTimeState to,
                          uint32_t token, mrhiResult outcome)
{
    bool found = false;
    for (uint32_t i = 0; MRHI_PRESENT_TIMES && i < device->budgets.presentTimings; ++i)
    {
        mrhiPresentTimeRecord* record = &device->presentTimes[i];
        if (record->state != from ||
            (from == mrhiPresentTimeSubmitted && token != 0 && record->token != token))
        {
            continue;
        }
        found = true;
        if (to == mrhiPresentTimeSubmitted && from != to)
        {
            record->state = to;
            record->token = token;
        }
        else if (to == mrhiPresentTimeFree)
        {
            record->state = to;
            --device->presentTimesOwed;
        }
        else if (to == mrhiPresentTimeAnswered)
        {
            Answer(device, record, outcome, (mrhiPresentTime){0});
        }
    }
    return found;
}

// The submitted record a driver's answer names, of a frame the core has
// seen finish: or NULL, for an answer it was never owed.
static mrhiPresentTimeRecord* Owed(mrhiDevice* device, const mrhiDriverPresentTime* answer)
{
    for (uint32_t i = 0; i < device->runningCount; ++i)
    {
        if (device->running[i] == answer->tag)
        {
            return nullptr;
        }
    }
    for (uint32_t i = 0; i < device->budgets.presentTimings; ++i)
    {
        mrhiPresentTimeRecord* record = &device->presentTimes[i];
        if (record->state == mrhiPresentTimeSubmitted && record->token == answer->tag &&
            record->resource == answer->resource)
        {
            return record;
        }
    }
    return nullptr;
}

void mrhiTakePresentTimes(mrhiDevice* device)
{
    if (!MRHI_PRESENT_TIMES || !device->features.presentTiming)
    {
        return;
    }
    mrhiDriverPresentTime answers[TIMES_BATCH];
    size_t moved;
    while (device->state != mrhi_deviceLost && (moved = device->driver.vtable->presentTimes(
                                                    device->driver.self, answers, TIMES_BATCH)) > 0)
    {
        // A driver may claim more than the room it was given; the rest is
        // not there to read.
        moved = moved <= TIMES_BATCH ? moved : TIMES_BATCH;
        for (size_t i = 0; i < moved; ++i)
        {
            // An answer never owed, or owed no more, is the driver's
            // mistake: the validation layer reports it, and the core drops
            // it. The program reads an outcome the contract names, and
            // times only for an image shown.
            mrhiPresentTimeRecord* record = Owed(device, &answers[i]);
            mrhiPresentTime time = answers[i].time;
            if (time.outcome != mrhi_presentShown)
            {
                time = (mrhiPresentTime){
                    .outcome = time.outcome == mrhi_presentSkipped ? mrhi_presentSkipped
                                                                   : mrhi_presentUnknown,
                };
            }
            if (record != nullptr)
            {
                Answer(device, record, mrhi_success, time);
            }
        }
    }
}

static mrhiResult Take(mrhiDevice* device, mrhiRequestId request, mrhiPresentTime* timeOut)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (timeOut == nullptr)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticNullArgument);
    }
    // Without present times, no request is one.
    mrhiPresentTimeRecord* record = nullptr;
    for (uint32_t i = 0;
         MRHI_PRESENT_TIMES && i < device->budgets.presentTimings && request.generation == 1; ++i)
    {
        mrhiPresentTimeRecord* candidate = &device->presentTimes[i];
        if (candidate->state != mrhiPresentTimeFree && candidate->request == request.index1)
        {
            record = candidate;
        }
    }
    if (record == nullptr)
    {
        return mrhi_errorStale;
    }
    if (record->state != mrhiPresentTimeAnswered)
    {
        return mrhi_errorState;
    }
    record->state = mrhiPresentTimeFree;
    if (record->outcome != mrhi_success)
    {
        return record->outcome;
    }
    mrhiOutPresentTime(timeOut, &record->time);
    return mrhi_success;
}

mrhiResult mrhiRequest_TakePresentTime(mrhiDevice* device, mrhiRequestId request,
                                       mrhiPresentTime* timeOut)
{
    // Refused as busy, it leaves the time: the call the allocator runs in
    // may be filling it.
    if (device != nullptr && device->allocatorGuard.busy)
    {
        return mrhiDeviceBusy(device);
    }
    mrhiResult status = Take(device, request, timeOut);
    if (status != mrhi_success)
    {
        mrhiClearOutput(timeOut, sizeof(*timeOut));
    }
    return status;
}
