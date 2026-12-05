// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Readbacks: a copy into the device's readback ring, recorded with a
// request that the frame's finish answers, and taken out once by the
// program. Records and ring bytes are used in order, taken under a lock
// since passes record in parallel, and freed as the oldest are taken.

#include "copy_core.h"
#include "invariant.h"
#include "outputs.h"

#include <stdatomic.h>
#include <stdckdint.h>
#include <string.h>

// The alignments every API's copy into a buffer accepts: D3D12's
// placement of a texture's data, and its row pitch.
#define PLACEMENT 512
#define PITCH     256

// The record a count of records taken names.
static mrhiReadback* RecordAt(mrhiDevice* device, uint32_t count)
{
    return &device->readbacks[count % device->budgets.readbacks];
}

void mrhiMarkReadbacks(mrhiDevice* device)
{
    device->frameReadbackFirst = device->readbackHead;
    device->frameRingFirst = device->ringHead;
}

// Records past the head are never read: taking a record overwrites it.
void mrhiDropReadbacks(mrhiDevice* device)
{
    device->readbackPending -= device->readbackHead - device->frameReadbackFirst;
    device->readbackHead = device->frameReadbackFirst;
    device->ringHead = device->frameRingFirst;
    // A wrap of the empty ring in the dropped frame moved the tail too.
    if (device->ringTail > device->ringHead)
    {
        device->ringTail = device->ringHead;
    }
}

void mrhiAnswerReadbacks(mrhiDevice* device, uint32_t first, uint32_t count, mrhiResult outcome)
{
    for (uint32_t i = 0; i < count; ++i)
    {
        mrhiReadback* readback = RecordAt(device, first + i);
        readback->state = mrhiReadbackAnswered;
        readback->outcome = outcome;
        mrhiQueueAnswer(device, mrhi_deviceReadbackReady, readback->request, outcome);
    }
    device->readbackPending -= count;
}

// Takes bytes of the ring after its head, wrapping to its start rather
// than splitting them: their position, or false when the ring lacks
// room. No bytes take no room, and the bytes an empty ring skips to wrap
// are free at once, so an empty ring holds a readback of its whole size.
MRHI_NODISCARD static bool TakeRing(mrhiDevice* device, uint64_t bytes, uint64_t* positionOut)
{
    uint64_t ring = device->budgets.readbackBytes;
    uint64_t at = device->ringHead;
    if (bytes == 0)
    {
        *positionOut = at;
        return true;
    }
    if (bytes > ring)
    {
        return false;
    }
    uint64_t physical = at % ring;
    if (physical + bytes > ring)
    {
        bool empty = device->ringTail == at;
        at += ring - physical;
        if (empty)
        {
            device->ringTail = at;
        }
    }
    if (at + bytes - device->ringTail > ring)
    {
        return false;
    }
    device->ringHead = at + bytes;
    // The bytes lie in one piece of the ring, and the ring never holds more
    // than its size.
    MRHI_ASSERT(at % ring + bytes <= ring && device->ringHead - device->ringTail <= ring);
    *positionOut = at;
    return true;
}

// The ring holds fewer than 2^32 bytes, so a texture read's pitch or row
// past 32 bits never fits it: Reserve refuses those before it keeps them
// cut to 32 bits.
static_assert(sizeof((mrhiDeviceBudgets){0}.readbackBytes) == sizeof(uint32_t),
              "a ring smaller than 2^32 bytes");

// Records a readback of ring bytes that the program takes as size bytes
// of rows: its record, or NULL when the device lacks a record, the
// bytes, or answer room for it and its frame, recorded as a refusal by
// that limit.
static mrhiReadback* Reserve(mrhiDevice* device, uint64_t ringBytes, uint64_t size, uint32_t pitch,
                             uint32_t rowBytes, uint32_t rows)
{
    while (atomic_flag_test_and_set_explicit(&device->readbackLock, memory_order_acquire))
    {
    }
    uint64_t rounded = (ringBytes + PLACEMENT - 1) / PLACEMENT * PLACEMENT;
    uint64_t position = 0;
    mrhiReadback* readback = nullptr;
    mrhiDiagnosticCode full = 0;
    if (device->readbackHead - device->readbackTail >= device->budgets.readbacks)
    {
        full = mrhi_diagnosticReadbacks;
    }
    else if (mrhiAnswerRoom(device) < 2)
    {
        full = mrhi_diagnosticNotifications;
    }
    else if (ringBytes > UINT64_MAX - PLACEMENT || !TakeRing(device, rounded, &position))
    {
        full = mrhi_diagnosticReadbackBytes;
    }
    else
    {
        readback = RecordAt(device, device->readbackHead++);
        *readback = (mrhiReadback){
            .request = mrhiTakeDeviceRequest(device),
            .state = mrhiReadbackRecorded,
            .pitch = pitch,
            .rowBytes = rowBytes,
            .rows = rows,
            .position = position,
            .bytes = rounded,
            .size = size,
        };
        ++device->readbackPending;
    }
    atomic_flag_clear_explicit(&device->readbackLock, memory_order_release);
    if (full != 0)
    {
        mrhiRecordDiagnostic(&device->diagnostics, full);
    }
    return readback;
}

// The offset in the ring of a readback's bytes.
static uint64_t RingOffset(const mrhiDevice* device, const mrhiReadback* readback)
{
    uint64_t ring = device->budgets.readbackBytes;
    return ring == 0 ? 0 : readback->position % ring;
}

mrhiResult mrhiPass_ReadBuffer(mrhiDevice* device, mrhiPassId id, mrhiResourceId resource,
                               uint64_t offset, uint64_t size, mrhiRequestId* requestOut)
{
    if (requestOut != nullptr)
    {
        *requestOut = (mrhiRequestId){0};
    }
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (requestOut == nullptr)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticNullArgument);
    }
    mrhiResult status = mrhi_success;
    mrhiFramePass* pass = mrhiCopyPass(device, id, &status);
    if (pass == nullptr)
    {
        return status;
    }
    uint32_t object = mrhiFindKind(device, resource, true, &status);
    if (object == 0)
    {
        return mrhiRefuse(device, status, mrhi_diagnosticResourceKind);
    }
    uint64_t total = mrhiBufferBytesOf(&device->frameResources[object - 1]);
    mrhiDiagnosticCode fault = mrhiRangeFault(
        offset % 4 == 0 && size % 4 == 0, offset <= total && size <= total - offset,
        mrhiPassDeclares(device, pass, object, MRHI_KIND(mrhi_accessCopySource), nullptr));
    if (fault != 0)
    {
        return mrhiDeviceMisuse(device, fault);
    }
    mrhiReadback* readback = Reserve(device, size, size, 0, 0, 0);
    // An empty read is answered with no bytes, and copies nothing:
    // drivers never see it (Vulkan refuses empty regions).
    if (readback != nullptr && size == 0)
    {
        *requestOut = (mrhiRequestId){readback->request, 1};
        return mrhi_success;
    }
    mrhiCommand* records = readback == nullptr
                               ? nullptr
                               : mrhiTakeCopy(device, pass, mrhiCommandReadBuffer, size, 1, 1);
    if (records == nullptr)
    {
        return mrhi_errorCapacity;
    }
    mrhiCommandBufferSide sides[2] = {
        {.object = object, .offset = offset},
        {.offset = RingOffset(device, readback)},
    };
    mrhiPutBufferSide(&records[1], &sides[0]);
    mrhiPutBufferSide(&records[2], &sides[1]);
    *requestOut = (mrhiRequestId){readback->request, 1};
    return mrhi_success;
}

mrhiResult mrhiPass_ReadTexture(mrhiDevice* device, mrhiPassId id, const mrhiTextureCopy* source,
                                const mrhiExtent3d* size, mrhiRequestId* requestOut)
{
    if (requestOut != nullptr)
    {
        *requestOut = (mrhiRequestId){0};
    }
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (source == nullptr || size == nullptr || requestOut == nullptr)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticNullArgument);
    }
    mrhiResult status = mrhi_success;
    mrhiFramePass* pass = mrhiCopyPass(device, id, &status);
    if (pass == nullptr)
    {
        return status;
    }
    mrhiTextureSide side;
    mrhiFormatCopy facts;
    status = mrhiCheckTextureTransfer(device, source, size, true, &side, &facts);
    if (status != mrhi_success)
    {
        return mrhiRefuse(device, status, mrhi_diagnosticTextureRegion);
    }
    if (!mrhiPassDeclares(device, pass, side.object, MRHI_KIND(mrhi_accessCopySource), &side.part))
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticUndeclaredAccess);
    }
    mrhiFormatBlock block = mrhiGetFormatBlock(side.def->format);
    uint64_t rows = size->height / block.height;
    uint64_t rowBytes = (uint64_t)(size->width / block.width) * facts.bytes;
    uint64_t pitch = (rowBytes + PITCH - 1) / PITCH * PITCH;
    // Bytes past 64 bits are past any ring. A row's bytes can pass 32
    // bits (2^32 texels of 16 bytes), so its pitch times the rows can
    // pass 64 bits too. The tight bytes are no more than the ring's.
    uint64_t ringBytes = 0;
    if (ckd_mul(&ringBytes, pitch, rows) ||
        ckd_mul(&ringBytes, ringBytes, (uint64_t)size->depthOrLayers))
    {
        ringBytes = UINT64_MAX;
    }
    uint64_t tight = rowBytes * rows * size->depthOrLayers;
    mrhiReadback* readback =
        Reserve(device, ringBytes, tight, (uint32_t)pitch, (uint32_t)rowBytes, (uint32_t)rows);
    // An empty read is answered with no bytes, and copies nothing.
    if (readback != nullptr && mrhiIsEmptyExtent(size))
    {
        *requestOut = (mrhiRequestId){readback->request, 1};
        return mrhi_success;
    }
    mrhiCommand* records = readback == nullptr
                               ? nullptr
                               : mrhiTakeCopy(device, pass, mrhiCommandReadTexture, size->width,
                                              size->height, size->depthOrLayers);
    if (records == nullptr)
    {
        return mrhi_errorCapacity;
    }
    mrhiCommandTextureSide from = {
        .object = side.object,
        .mip = source->mip,
        .x = source->x,
        .y = source->y,
        .z = source->z,
        .aspect = source->aspect,
    };
    mrhiCommandBufferSide to = {
        .bytesPerRow = (uint32_t)pitch,
        .offset = RingOffset(device, readback),
        .rowsPerImage = (uint32_t)rows,
    };
    mrhiPutTextureSide(&records[1], &from);
    mrhiPutBufferSide(&records[2], &to);
    *requestOut = (mrhiRequestId){readback->request, 1};
    return mrhi_success;
}

// The readback a request names that is waiting to be taken: or NULL.
static mrhiReadback* Find(mrhiDevice* device, mrhiRequestId request)
{
    for (uint32_t i = device->readbackTail; i != device->readbackHead; ++i)
    {
        mrhiReadback* readback = RecordAt(device, i);
        if (readback->request == request.index1 && request.generation == 1 &&
            (readback->state == mrhiReadbackRecorded || readback->state == mrhiReadbackAnswered))
        {
            return readback;
        }
    }
    return nullptr;
}

// Frees a taken readback, and the ring's room from the oldest readback to
// the first not yet taken.
static void Free(mrhiDevice* device, mrhiReadback* readback)
{
    readback->state = mrhiReadbackTaken;
    while (device->readbackTail != device->readbackHead &&
           RecordAt(device, device->readbackTail)->state == mrhiReadbackTaken)
    {
        const mrhiReadback* oldest = RecordAt(device, device->readbackTail++);
        uint64_t end = oldest->position + oldest->bytes;
        // A record of no bytes may lie behind a tail an empty ring's wrap
        // moved.
        device->ringTail = end > device->ringTail ? end : device->ringTail;
        MRHI_ASSERT(device->ringTail <= device->ringHead);
    }
}

static mrhiResult Take(mrhiDevice* device, mrhiRequestId request, void* bytes, size_t capacity,
                       size_t* sizeOut)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (sizeOut == nullptr || (bytes == nullptr && capacity > 0))
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticNullArgument);
    }
    mrhiReadback* readback = Find(device, request);
    if (readback == nullptr)
    {
        return mrhi_errorStale;
    }
    if (readback->state != mrhiReadbackAnswered)
    {
        return mrhi_errorState;
    }
    if (readback->outcome != mrhi_success)
    {
        mrhiResult outcome = readback->outcome;
        Free(device, readback);
        return outcome;
    }
    *sizeOut = readback->size;
    if (bytes == nullptr)
    {
        return mrhi_success;
    }
    if (capacity < readback->size)
    {
        return mrhi_errorCapacity;
    }
    MRHI_ASSERT(readback->size <= readback->bytes &&
                RingOffset(device, readback) + readback->bytes <= device->budgets.readbackBytes);
    const uint8_t* ring = device->readbackRing + RingOffset(device, readback);
    // A buffer's bytes, or rows of none, which have no pitch either.
    if (readback->pitch == 0)
    {
        memcpy(bytes, ring, readback->size);
    }
    else
    {
        uint64_t lines = readback->size / readback->rowBytes;
        for (uint64_t line = 0; line < lines; ++line)
        {
            memcpy((uint8_t*)bytes + line * readback->rowBytes, ring + line * readback->pitch,
                   readback->rowBytes);
        }
    }
    Free(device, readback);
    return mrhi_success;
}

mrhiResult mrhiRequest_TakeReadback(mrhiDevice* device, mrhiRequestId request, void* bytesOut,
                                    size_t capacity, size_t* sizeOut)
{
    // Refused as busy, it leaves the bytes: the call the allocator runs in
    // may be filling them. The error a driver ended the frame with, even
    // mrhi_errorBusy, clears them as any other failure does.
    if (device != nullptr && device->allocatorGuard.busy)
    {
        return mrhiDeviceBusy(device);
    }
    return mrhiClearFailed(Take(device, request, bytesOut, capacity, sizeOut), bytesOut, capacity,
                           sizeOut);
}
