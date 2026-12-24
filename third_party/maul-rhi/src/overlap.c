// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Which dispatches of a pass need not wait for one another. Each is a
// usage scope of its own, as in WebGPU, whose order shows only through
// what one writes and another reads or writes. So the core compares what
// a dispatch's tables bind with what the pass's dispatches since the last
// that waits bind, a group. Of each resource the pass declares it keeps
// the span of bytes the group reads and the one it writes. Such a span may
// hold bytes between two ranges that no dispatch binds, so where a buffer's
// part meets one, the tables the group has set are gone through, as far as
// is quick. A texture is taken whole. A dispatch may wait without need,
// never the other way round.

#include "encoder_core.h"
#include "invariant.h"

#include <string.h>

// What a dispatch does to a part of a resource: the resource's span, the
// part in words of four bytes, and whether it may write there.
typedef struct Touch
{
    mrhiUseSpan* span;
    uint32_t object;
    bool buffer;
    uint32_t from;
    uint32_t to;
    bool writes;
} Touch;

// The most a dispatch touches: every binding of every table.
#define MOST_TOUCHES (MRHI_TABLES * MRHI_MAX_TABLE_BINDINGS)

// The most records of the group gone through for one dispatch: past them it
// waits.
#define MOST_RECORDS 512

// The span of a resource the pass declares, by its slot plus one: that of
// its first place among the pass's uses.
static mrhiUseSpan* SpanOf(const mrhiDevice* device, const mrhiFramePass* pass, uint32_t object)
{
    uint32_t first = mrhiFirstUsePlace(device, pass, object);
    MRHI_ASSERT(first < pass->useCount);
    return &device->frameUseSpans[pass->firstUse + first];
}

// A number of four-byte words, or the most given: all words past 32 bits
// are one last word.
static uint32_t Capped(uint64_t words, uint32_t most)
{
    return words < most ? (uint32_t)words : most;
}

// Finds what the pass's tables let a pipeline of a reflection touch: how
// much.
static uint32_t FindTouches(const mrhiDevice* device, const mrhiFramePass* pass,
                            const mrhiReflection* reflection, Touch touches[MOST_TOUCHES])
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
            MRHI_ASSERT(at < reflection->bindingCount && count < MOST_TOUCHES);
            const mrhiShaderBinding* slot = &reflection->bindings[at++];
            if (slot->kind == mrhi_bindingSampler)
            {
                continue;
            }
            bool buffer = slot->kind <= mrhi_bindingReadOnlyStorageBuffer;
            touches[count++] = (Touch){
                .span = SpanOf(device, pass, binding.object),
                .object = binding.object,
                .buffer = buffer,
                .from = buffer ? Capped(binding.offset / 4, UINT32_MAX - 1) : 0,
                .to = buffer ? Capped((binding.offset + binding.size + 3) / 4, UINT32_MAX) : 1,
                .writes = mrhiSlotWrites(slot),
            };
        }
    }
    return count;
}

// Whether a touch meets a span of words, which is empty when it ends where
// it begins.
MRHI_NODISCARD static bool Meets(const Touch* touch, const uint32_t span[2])
{
    return touch->from < span[1] && span[0] < touch->to;
}

// Whether a buffer's part meets one that a table binds, which either of
// the two may write.
MRHI_NODISCARD static bool MeetsTable(const Touch* touch, const mrhiCommand* set)
{
    for (uint32_t i = 0; set != nullptr && i < set->b; ++i)
    {
        mrhiCommandBinding binding;
        memcpy(&binding, &set[1 + i], sizeof(binding));
        bool writes = binding.kind == mrhi_bindingStorageBuffer;
        if (binding.kind <= mrhi_bindingReadOnlyStorageBuffer && binding.object == touch->object &&
            (writes || touch->writes))
        {
            const uint32_t part[2] = {
                Capped(binding.offset / 4, UINT32_MAX - 1),
                Capped((binding.offset + binding.size + 3) / 4, UINT32_MAX),
            };
            if (Meets(touch, part))
            {
                return true;
            }
        }
    }
    return false;
}

// Whether a buffer's part meets one of the group's, going through the
// tables set at its first dispatch and those set from there to its last,
// used or not. Counts the records it goes through, and says yes past the
// most.
MRHI_NODISCARD static bool MeetsGroup(const mrhiDevice* device, const mrhiFramePass* pass,
                                      const Touch* touch, uint32_t* records)
{
    for (uint32_t table = 0; table < MRHI_TABLES; ++table)
    {
        const mrhiCommand* set = pass->groupTables[table];
        *records += set != nullptr ? 1u + set->payload : 0;
        if (MeetsTable(touch, set))
        {
            return true;
        }
    }
    uint32_t chunk = pass->groupChunk;
    uint32_t at = pass->groupAt;
    while (chunk != pass->dispatchChunk || at != pass->dispatchAt)
    {
        const mrhiCommandChunk* commands = &device->frameChunks[chunk - 1];
        if (at >= commands->count)
        {
            chunk = commands->next;
            at = 0;
            continue;
        }
        const mrhiCommand* command = &commands->commands[at];
        at += 1u + command->payload;
        *records += 1u + command->payload;
        if (*records > MOST_RECORDS ||
            (command->type == mrhiCommandBindings && MeetsTable(touch, command)))
        {
            return true;
        }
    }
    return false;
}

// Whether a dispatch that touches a part has to wait for the group.
MRHI_NODISCARD static bool Waits(const mrhiDevice* device, const mrhiFramePass* pass,
                                 const Touch* touch, uint32_t* records)
{
    const mrhiUseSpan* span = touch->span;
    bool meets = span->group == pass->group &&
                 (Meets(touch, span->written) || (touch->writes && Meets(touch, span->read)));
    return meets && (!touch->buffer || MeetsGroup(device, pass, touch, records));
}

// Adds a touch to its resource's spans of the group.
static void Add(const Touch* touch, uint32_t group)
{
    mrhiUseSpan* span = touch->span;
    if (span->group != group)
    {
        *span = (mrhiUseSpan){.group = group};
    }
    uint32_t* part = touch->writes ? span->written : span->read;
    bool empty = part[0] == part[1];
    part[0] = empty || touch->from < part[0] ? touch->from : part[0];
    part[1] = empty || touch->to > part[1] ? touch->to : part[1];
}

bool mrhiMayOverlap(const mrhiDevice* device, mrhiFramePass* pass, const mrhiPipelineSlot* slot)
{
    bool first = pass->group == 0;
    if (first)
    {
        // The spans of an earlier frame, whose groups had the same numbers,
        // or the barriers this one's compile sorted.
        for (uint32_t i = 0; i < pass->useCount; ++i)
        {
            device->frameUseSpans[pass->firstUse + i].group = 0;
        }
    }
    // What a shader reads or writes through a heap's storage entries is not
    // known. Its sampled textures are only read, and the pass declares them
    // so.
    bool hidden =
        (slot->heapUses & (mrhi_heapUseStorageTextures | mrhi_heapUseStorageBuffers)) != 0;
    bool waits = first || hidden || pass->groupHidden;
    Touch touches[MOST_TOUCHES];
    uint32_t count = FindTouches(device, pass, slot->reflection, touches);
    uint32_t records = 0;
    for (uint32_t i = 0; !waits && i < count; ++i)
    {
        waits = Waits(device, pass, &touches[i], &records);
    }
    // The dispatch's record is the last the pass took.
    pass->dispatchChunk = pass->lastChunk;
    pass->dispatchAt = device->frameChunks[pass->lastChunk - 1].count - 1u;
    pass->groupHidden = hidden;
    if (waits)
    {
        ++pass->group;
        pass->groupChunk = pass->dispatchChunk;
        pass->groupAt = pass->dispatchAt;
        for (uint32_t table = 0; table < MRHI_TABLES; ++table)
        {
            pass->groupTables[table] = pass->tables[table];
        }
    }
    for (uint32_t i = 0; i < count; ++i)
    {
        Add(&touches[i], pass->group);
    }
    return !waits;
}
