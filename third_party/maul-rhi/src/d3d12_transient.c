// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A D3D12 frame slot's transients (d3d12_transient.h). A program's
// frames are much alike, and making a placed texture costs the CPU a few
// microseconds and the GPU more, as its first use sets up its
// compression. So a slot keeps the transients of its frames, and a frame
// that places one made the same at the same offset takes it. They lie in
// the slot's heap, so keeping them holds no more video memory. A slot's
// frame has finished before the next one takes from it.
//
// A new resource starts in the common state, and a kept one in the state
// its last frame left it in: a texture left in more than one state is
// not kept, and a buffer decays to the common state when its lists
// finish. Direct3D 12 also asks for an aliasing barrier before a resource
// whose memory another resource used since, and for a render target or
// depth texture to be cleared, discarded or copied to whole before
// anything else, which the barriers do for every placed one at its first
// use (d3d12_barrier.c).

#include "d3d12_transient.h"

#include "d3d12_barrier.h"
#include "invariant.h"

static void Release(mrhiD3d12Transient* transient)
{
    if (transient->resource != nullptr)
    {
        ID3D12Resource_Release(transient->resource);
        transient->resource = nullptr;
    }
}

static void ReleaseKept(mrhiD3d12Transients* set)
{
    for (uint32_t i = 0; i < set->keptCount; ++i)
    {
        Release(&set->kept[i]);
    }
    set->keptCount = 0;
    set->next = 0;
}

// The set's heap, made anew for a frame whose placed transients need
// more bytes or take multisampled textures, without those kept in the
// old one: nullptr when there is none.
static ID3D12Heap* Reserve(mrhiD3d12Transients* set, ID3D12Device* device,
                           const mrhiDriverFrame* frame)
{
    bool samples = false;
    for (uint32_t i = 0; i < frame->resourceCount; ++i)
    {
        const mrhiDriverResource* resource = &frame->resources[i];
        samples = samples || (resource->kind == mrhiDriverTransientTexture && resource->needed &&
                              resource->memoryBytes > 0 && resource->texture->sampleCount > 1);
    }
    if (set->heap != nullptr && set->heapBytes >= frame->memoryBytes &&
        (set->heapSamples || !samples))
    {
        return set->heap;
    }
    mrhiD3d12CloseTransients(set);
    uint64_t alignment = samples ? D3D12_DEFAULT_MSAA_RESOURCE_PLACEMENT_ALIGNMENT
                                 : D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
    const D3D12_HEAP_DESC desc = {
        .SizeInBytes = (frame->memoryBytes + alignment - 1) & ~(alignment - 1),
        .Properties = {.Type = D3D12_HEAP_TYPE_DEFAULT},
        .Alignment = alignment,
    };
    if (SUCCEEDED(ID3D12Device_CreateHeap(device, &desc, &IID_ID3D12Heap, (void**)&set->heap)))
    {
        set->heapBytes = desc.SizeInBytes;
        set->heapSamples = samples;
    }
    return set->heap;
}

// Marks the objects of which a pass that may run off the direct queue is
// the first to use a part, as a barrier from the undefined state before
// it tells. Barriers and passes both go by the passes' order.
static void MarkAsyncStarts(const mrhiDriverFrame* frame, mrhiD3d12Object* table)
{
    uint32_t p = 0;
    for (size_t i = 0; i < frame->barrierCount; ++i)
    {
        const mrhiBarrier* barrier = &frame->barriers[i];
        while (p < frame->passCount && frame->passes[p].id.index1 < barrier->pass.index1)
        {
            ++p;
        }
        if (p < frame->passCount && frame->passes[p].id.index1 == barrier->pass.index1 &&
            barrier->before == mrhi_stateUndefined &&
            frame->passes[p].passClass != mrhi_passGraphics)
        {
            table[barrier->resource.index1 - 1].startsAsync = true;
        }
    }
}

MRHI_NODISCARD static bool IsSame(const D3D12_RESOURCE_DESC* a, const D3D12_RESOURCE_DESC* b)
{
    return a->Dimension == b->Dimension && a->Alignment == b->Alignment && a->Width == b->Width &&
           a->Height == b->Height && a->DepthOrArraySize == b->DepthOrArraySize &&
           a->MipLevels == b->MipLevels && a->Format == b->Format &&
           a->SampleDesc.Count == b->SampleDesc.Count &&
           a->SampleDesc.Quality == b->SampleDesc.Quality && a->Layout == b->Layout &&
           a->Flags == b->Flags;
}

// Whether a kept transient can stand for a new one of the def and place:
// a texture first used, whole or in part, on what may be the compute
// queue has to be in a state its lists take, unless it is discarded,
// which a direct list does.
MRHI_NODISCARD static bool Matches(const mrhiD3d12Transient* kept, const mrhiD3d12Transient* wanted,
                                   const mrhiD3d12Object* object)
{
    return kept->resource != nullptr && kept->offset == wanted->offset &&
           IsSame(&kept->desc, &wanted->desc) &&
           (!object->startsAsync || object->discard || mrhiD3d12ComputeTakes(kept->state));
}

// Takes a kept transient that matches, looking from where the last one
// was found on: whether there was one.
MRHI_NODISCARD static bool TakeKept(mrhiD3d12Transients* set, mrhiD3d12Transient* wanted,
                                    const mrhiD3d12Object* object)
{
    for (uint32_t step = 0; step < set->keptCount; ++step)
    {
        uint32_t at = set->next + step;
        at = at < set->keptCount ? at : at - set->keptCount;
        mrhiD3d12Transient* kept = &set->kept[at];
        if (Matches(kept, wanted, object))
        {
            wanted->resource = kept->resource;
            wanted->number = kept->number;
            wanted->state = kept->state;
            wanted->idle = kept->idle;
            wanted->shared = kept->shared;
            kept->resource = nullptr;
            set->next = at + 1 < set->keptCount ? at + 1 : 0;
            return true;
        }
    }
    return false;
}

static D3D12_RESOURCE_DESC Describe(const mrhiD3d12Objects* objects,
                                    const mrhiDriverResource* resource)
{
    if (resource->kind == mrhiDriverTransientBuffer)
    {
        const mrhiBufferDef def = {.size = resource->size, .usage = resource->usage};
        return mrhiD3d12DescribeBuffer(objects, &def);
    }
    mrhiTextureDef def = *resource->texture;
    def.usage = resource->usage;
    return mrhiD3d12DescribeTexture(&def);
}

// Marks the frame's placed transients that another lies over. Each names
// the one placed before it, so that a frame of many imports looks at its
// transients only.
static void MarkShared(mrhiD3d12Transients* set)
{
    uint32_t last = 0;
    for (uint32_t i = 0; i < set->usedCount; ++i)
    {
        mrhiD3d12Transient* one = &set->used[i];
        one->shared = false;
        if (one->bytes == 0)
        {
            continue;
        }
        one->before = last;
        last = i + 1;
        for (uint32_t at = one->before; at != 0; at = set->used[at - 1].before)
        {
            mrhiD3d12Transient* other = &set->used[at - 1];
            if (one->offset < other->offset + other->bytes &&
                other->offset < one->offset + one->bytes)
            {
                one->shared = true;
                other->shared = true;
            }
        }
    }
}

// Gives a needed transient its resource, a kept one or a new one: placed
// when its bytes are not 0, else committed. One the slot's last frame
// used, with its memory to itself, is still the last its memory held, and
// needs no barrier but the plan's. Any other may lie where another was
// since, unless no frame was placed in the heap before.
MRHI_NODISCARD static bool Take(mrhiD3d12Transients* set, mrhiD3d12Objects* objects,
                                const mrhiDriverResource* resource, mrhiD3d12Transient* transient,
                                mrhiD3d12Object* object)
{
    bool texture = resource->kind == mrhiDriverTransientTexture;
    bool placed = transient->bytes > 0;
    transient->desc = Describe(objects, resource);
    transient->keep = placed;
    object->texture = texture ? resource->texture : nullptr;
    object->counted = texture && placed;
    object->discard = texture && placed && (resource->usage & mrhi_textureRenderTarget) != 0;
    if (placed && TakeKept(set, transient, object))
    {
        object->activate = transient->idle != 0 || transient->shared;
    }
    else
    {
        object->activate = placed && set->heapUsed;
        transient->resource = placed ? mrhiD3d12PlaceTransient(objects, set->heap, &transient->desc,
                                                               transient->offset)
                                     : mrhiD3d12CommitTransient(objects, &transient->desc);
        transient->number = ++objects->numbers;
    }
    object->resource = transient->resource;
    object->number = transient->number;
    object->initial = transient->state;
    return object->resource != nullptr;
}

bool mrhiD3d12TakeTransients(mrhiD3d12Transients* set, mrhiD3d12Objects* objects,
                             const mrhiDriverFrame* frame, bool placing, mrhiD3d12Object* table)
{
    MRHI_ASSERT(set->usedCount == 0 && frame->resourceCount <= set->limit);
    ID3D12Heap* heap =
        placing && frame->memoryBytes > 0 ? Reserve(set, objects->device, frame) : nullptr;
    // Whether each lies where the slot's last frame had one.
    bool same = set->placedCount == frame->resourceCount;
    bool made = true;
    MarkAsyncStarts(frame, table);
    set->usedCount = frame->resourceCount;
    for (uint32_t i = 0; i < frame->resourceCount; ++i)
    {
        const mrhiDriverResource* resource = &frame->resources[i];
        mrhiD3d12Transient* transient = &set->used[i];
        bool needed = resource->needed && (resource->kind == mrhiDriverTransientTexture ||
                                           resource->kind == mrhiDriverTransientBuffer);
        uint64_t bytes = needed && heap != nullptr ? resource->memoryBytes : 0;
        uint64_t offset = bytes > 0 ? resource->memoryOffset : 0;
        same = same && transient->bytes == bytes && transient->offset == offset;
        bool shared = same && transient->shared;
        *transient = (mrhiD3d12Transient){.offset = offset, .bytes = bytes};
        made = made && (!needed || Take(set, objects, resource, transient, &table[i]));
        transient->shared = shared;
    }
    set->heapUsed = true;
    if (!same)
    {
        MarkShared(set);
    }
    set->placedCount = frame->resourceCount;
    return made;
}

// The state all of a texture's subresources ended the frame in: whether
// it is one.
MRHI_NODISCARD static bool EndsWhole(const mrhiD3d12Object* object, D3D12_RESOURCE_STATES* stateOut)
{
    bool found = false;
    *stateOut = object->initial;
    for (uint32_t s = 0; s < MRHI_D3D12_STATES; ++s)
    {
        if (object->moved[s] == 0)
        {
            continue;
        }
        D3D12_RESOURCE_STATES state = s == mrhi_stateUndefined
                                          ? object->initial
                                          : mrhiD3d12TextureState((mrhiResourceState)s);
        if (found && state != *stateOut)
        {
            return false;
        }
        *stateOut = state;
        found = true;
    }
    return true;
}

void mrhiD3d12NoteTransients(mrhiD3d12Transients* set, const mrhiD3d12Object* table)
{
    for (uint32_t i = 0; i < set->usedCount; ++i)
    {
        mrhiD3d12Transient* transient = &set->used[i];
        transient->state = D3D12_RESOURCE_STATE_COMMON;
        if (transient->keep && table[i].texture != nullptr)
        {
            transient->keep = EndsWhole(&table[i], &transient->state);
        }
    }
}

void mrhiD3d12KeepTransients(mrhiD3d12Transients* set)
{
    uint32_t keeping = 0;
    for (uint32_t i = 0; i < set->usedCount; ++i)
    {
        keeping += set->used[i].resource != nullptr && set->used[i].keep ? 1 : 0;
    }
    // Those the frame left, as far as it leaves room for them, and then
    // its own.
    uint32_t count = 0;
    for (uint32_t i = 0; i < set->keptCount; ++i)
    {
        mrhiD3d12Transient* kept = &set->kept[i];
        if (kept->resource == nullptr)
        {
            continue;
        }
        if (++kept->idle >= MRHI_D3D12_IDLE_FRAMES || count + keeping >= set->limit)
        {
            Release(kept);
            continue;
        }
        set->kept[count++] = *kept;
    }
    set->next = keeping > 0 ? count : 0;
    for (uint32_t i = 0; i < set->usedCount; ++i)
    {
        mrhiD3d12Transient* used = &set->used[i];
        if (!used->keep)
        {
            Release(used);
        }
        else if (used->resource != nullptr)
        {
            used->idle = 0;
            set->kept[count++] = *used;
            used->resource = nullptr;
        }
    }
    MRHI_ASSERT(count <= set->limit);
    set->keptCount = count;
    set->usedCount = 0;
}

void mrhiD3d12DropTransients(mrhiD3d12Transients* set)
{
    for (uint32_t i = 0; i < set->usedCount; ++i)
    {
        Release(&set->used[i]);
    }
    set->usedCount = 0;
}

void mrhiD3d12CloseTransients(mrhiD3d12Transients* set)
{
    mrhiD3d12DropTransients(set);
    ReleaseKept(set);
    if (set->heap != nullptr)
    {
        ID3D12Heap_Release(set->heap);
    }
    set->heap = nullptr;
    set->heapBytes = 0;
    set->heapUsed = false;
}
