// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// WebGPU's usage scopes among a pass's bindings. What a pass declares
// rules out most of what they forbid, but a storage access that reads and
// writes covers bindings that write and bindings that only read. In one
// scope a buffer, or a part of a texture, is bound to be written or to be
// only read, never both, also where the ranges lie apart. A dispatch is a
// scope of its own, a pass with targets is one as a whole, also for tables
// no draw used. And no two bindings of one draw or dispatch meet where one
// of them may be written.

#include "encoder_core.h"
#include "invariant.h"

#include <string.h>

// One storage binding of a pipeline's tables: the record that holds it, and
// what the check asks of it first. A check keeps one for every slot, so it
// leaves the rest where it is.
typedef struct Bound
{
    const mrhiCommand* record;
    uint32_t object;
    bool buffer;
    bool writes;
} Bound;

#define MOST_BOUND (MRHI_TABLES * MRHI_MAX_TABLE_BINDINGS)

bool mrhiSlotWrites(const mrhiShaderBinding* slot)
{
    return slot->kind == mrhi_bindingStorageBuffer ||
           (slot->kind == mrhi_bindingStorageTexture && slot->access != mrhi_storageReadOnly);
}

// Whether a slot takes storage. Of the others none can meet a binding
// that may be written, as the pass cannot declare both.
MRHI_NODISCARD static bool IsStorage(const mrhiShaderBinding* slot)
{
    return slot->kind == mrhi_bindingStorageBuffer ||
           slot->kind == mrhi_bindingReadOnlyStorageBuffer ||
           slot->kind == mrhi_bindingStorageTexture;
}

// Whether two spans, given by their starts and lengths, meet.
MRHI_NODISCARD static bool Meet(uint64_t a, uint64_t aLength, uint64_t b, uint64_t bLength)
{
    return a < b ? b - a < aLength : a - b < bLength;
}

// Whether two bindings of one resource meet: in its bytes, or in a mip and
// a layer. A texture stored to has one aspect.
MRHI_NODISCARD static bool BindingsMeet(const Bound* a, const Bound* b)
{
    mrhiCommandBinding x;
    mrhiCommandBinding y;
    memcpy(&x, a->record, sizeof(x));
    memcpy(&y, b->record, sizeof(y));
    return Meet(x.offset, x.size, y.offset, y.size) &&
           (a->buffer || Meet(x.baseMip, x.mipCount, y.baseMip, y.mipCount));
}

// The storage bindings the pass's tables give a pipeline of a reflection:
// how many.
static uint32_t FindBound(const mrhiFramePass* pass, const mrhiReflection* reflection,
                          Bound bound[MOST_BOUND])
{
    uint32_t count = 0;
    uint32_t tables = 0;
    for (uint32_t i = 0; i < reflection->bindingCount; ++i)
    {
        tables |= 1u << reflection->bindings[i].table;
    }
    for (uint32_t table = 0; table < MRHI_TABLES; ++table)
    {
        const mrhiCommand* set = (tables >> table & 1u) != 0 ? pass->tables[table] : nullptr;
        uint32_t at = 0;
        for (uint32_t i = 0; set != nullptr && i < set->b; ++i)
        {
            mrhiCommandBinding binding;
            memcpy(&binding, &set[1 + i], sizeof(binding));
            at = mrhiFindSlot(reflection, table, binding.slot, at);
            MRHI_ASSERT(at < reflection->bindingCount && count < MOST_BOUND);
            const mrhiShaderBinding* slot = &reflection->bindings[at++];
            if (IsStorage(slot))
            {
                bound[count++] = (Bound){.record = &set[1 + i],
                                         .object = binding.object,
                                         .buffer = slot->kind != mrhi_bindingStorageTexture,
                                         .writes = mrhiSlotWrites(slot)};
            }
        }
    }
    return count;
}

// Whether two bindings may stand in one draw or dispatch. Two that may
// both be written lie in one stage, a dispatch's or the fragment stage, so
// WebGPU's rule for a stage is one for all.
MRHI_NODISCARD static bool Agree(const Bound* a, const Bound* b)
{
    if (a->object != b->object || (!a->writes && !b->writes))
    {
        return true;
    }
    bool mixed = a->writes != b->writes;
    return !(mixed && a->buffer) && !BindingsMeet(a, b);
}

// Whether the pass's tables give a pipeline of a reflection, one of whose
// slots may be written, bindings that may stand together.
MRHI_NODISCARD static bool AllAgree(const mrhiFramePass* pass, const mrhiReflection* reflection)
{
    Bound bound[MOST_BOUND];
    uint32_t count = FindBound(pass, reflection, bound);
    for (uint32_t i = 1; i < count; ++i)
    {
        for (uint32_t j = 0; j < i; ++j)
        {
            if (!Agree(&bound[j], &bound[i]))
            {
                return false;
            }
        }
    }
    return true;
}

bool mrhiBindingsAgree(mrhiFramePass* pass, const mrhiReflection* reflection)
{
    bool writes = false;
    for (uint32_t i = 0; !writes && i < reflection->bindingCount; ++i)
    {
        writes = mrhiSlotWrites(&reflection->bindings[i]);
    }
    pass->tablesAgree = !writes || AllAgree(pass, reflection);
    return pass->tablesAgree;
}

// What a pass with targets has bound of a use it declares, kept in the
// use's span, which only passes that dispatch use otherwise.
static mrhiUseSpan* SpanOf(const mrhiDevice* device, const mrhiFramePass* pass, uint32_t use)
{
    MRHI_ASSERT(use > 0 && use <= pass->useCount);
    return &device->frameUseSpans[pass->firstUse + use - 1];
}

bool mrhiPassTakes(const mrhiDevice* device, mrhiFramePass* pass, const mrhiPassBinding* bindings,
                   uint32_t count)
{
    if (mrhiWorkOf(pass) != mrhiWorkRender)
    {
        return true;
    }
    if (pass->group == 0)
    {
        for (uint32_t i = 0; i < pass->useCount; ++i)
        {
            device->frameUseSpans[pass->firstUse + i] = (mrhiUseSpan){0};
        }
        pass->group = 1;
    }
    // Marked in the second words first, which a refused table clears again.
    bool takes = true;
    for (uint32_t i = 0; i < count; ++i)
    {
        if (bindings[i].use != 0)
        {
            mrhiUseSpan* span = SpanOf(device, pass, bindings[i].use);
            span->read[1] |= bindings[i].writes ? 0u : 1u;
            span->written[1] |= bindings[i].writes ? 1u : 0u;
            takes = takes &&
                    (span->read[0] | span->read[1]) + (span->written[0] | span->written[1]) < 2;
        }
    }
    for (uint32_t i = 0; i < count; ++i)
    {
        if (bindings[i].use != 0)
        {
            mrhiUseSpan* span = SpanOf(device, pass, bindings[i].use);
            span->read[0] |= takes ? span->read[1] : 0;
            span->written[0] |= takes ? span->written[1] : 0;
            span->read[1] = 0;
            span->written[1] = 0;
        }
    }
    return takes;
}
