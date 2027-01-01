// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Binding tables: a whole table set while recording, each binding
// checked against its slot in the pass's pipeline's reflection as
// WebGPU checks a bind group, and against an access the pass declares,
// then recorded after the table's command.

#include "capabilities_core.h"
#include "encoder_core.h"

#include <string.h>

static_assert(1 + MRHI_MAX_TABLE_BINDINGS <= MRHI_CHUNK_COMMANDS, "a whole table fits a chunk");

// The reflection of the pass's pipeline: or NULL with the refusal.
static const mrhiReflection* ReflectionOf(const mrhiDevice* device, const mrhiFramePass* pass,
                                          mrhiResult* statusOut)
{
    if (pass->pipeline == 0)
    {
        *statusOut = mrhi_errorState;
        return nullptr;
    }
    if (!mrhiPoolIsLive(&device->pipelines, pass->pipeline, pass->pipelineGeneration))
    {
        *statusOut = mrhi_errorStale;
        return nullptr;
    }
    return device->pipelineSlots[pass->pipeline - 1].reflection;
}

// The bindings of a table in a reflection.
static uint32_t TableSize(const mrhiReflection* reflection, uint32_t table)
{
    uint32_t count = 0;
    for (uint32_t i = 0; i < reflection->bindingCount; ++i)
    {
        count += reflection->bindings[i].table == table ? 1 : 0;
    }
    return count;
}

// Whether a reflection's binding is a table's slot.
MRHI_NODISCARD static bool IsSlot(const mrhiShaderBinding* binding, uint32_t table, uint32_t slot)
{
    return binding->table == table && binding->slot == slot;
}

uint32_t mrhiFindSlot(const mrhiReflection* reflection, uint32_t table, uint32_t slot,
                      uint32_t expected)
{
    uint32_t count = reflection->bindingCount;
    if (expected < count && IsSlot(&reflection->bindings[expected], table, slot))
    {
        return expected;
    }
    uint32_t at = 0;
    while (at < count && !IsSlot(&reflection->bindings[at], table, slot))
    {
        ++at;
    }
    return at;
}

// The access kinds that declare what a binding does: reading, writing,
// or both. WGSL has no write-only storage buffer, so a read-write one
// also takes a write access.
static uint32_t KindsOf(const mrhiShaderBinding* binding)
{
    uint32_t readWrite = MRHI_KIND(mrhi_accessStorageReadWrite);
    switch (binding->kind)
    {
    case mrhi_bindingUniformBuffer:
        return MRHI_KIND(mrhi_accessUniform);
    case mrhi_bindingStorageBuffer:
        return MRHI_KIND(mrhi_accessStorageWrite) | readWrite;
    case mrhi_bindingReadOnlyStorageBuffer:
        return MRHI_KIND(mrhi_accessStorageRead) | readWrite;
    case mrhi_bindingSampledTexture:
        return MRHI_KIND(mrhi_accessSampled);
    default:
        break;
    }
    switch (binding->access)
    {
    case mrhi_storageReadOnly:
        return MRHI_KIND(mrhi_accessStorageRead) | readWrite;
    case mrhi_storageWriteOnly:
        return MRHI_KIND(mrhi_accessStorageWrite) | readWrite;
    case mrhi_storageReadWrite:
        return readWrite;
    default:
        return 0;
    }
}

// Whether a view of a format and aspect samples as a sample type: a
// stencil aspect as uint, depth as depth or unfilterable float, and a
// color format as its scalar class, float being filterable only where
// the device filters the format. Every stencil format has depth, and a
// view of both aspects is refused before.
MRHI_NODISCARD static bool IsSampledAs(const mrhiDevice* device, mrhiFormat format,
                                       mrhiTextureAspect aspect, mrhiSampleType type)
{
    if (aspect == mrhi_aspectStencilOnly)
    {
        return type == mrhi_sampleUint;
    }
    if (mrhiFormatHasDepth(format))
    {
        return type == mrhi_sampleDepth || type == mrhi_sampleUnfilterableFloat;
    }
    switch (mrhiGetFormatTarget(format).scalar)
    {
    case mrhi_scalarSint32:
        return type == mrhi_sampleSint;
    case mrhi_scalarUint32:
        return type == mrhi_sampleUint;
    default:
        break;
    }
    uint32_t index = mrhiFormatIndex(format);
    bool filtering = index < MRHI_KNOWN_FORMATS && device->formatCaps[index].filtering;
    return type == mrhi_sampleUnfilterableFloat || (type == mrhi_sampleFloat && filtering);
}

// Checks a buffer binding and records its range: success,
// mrhi_errorInvalid, or the refusal of an offset or size past the
// device's limits.
static mrhiResult CheckBuffer(mrhiDevice* device, const mrhiShaderBinding* slot,
                              const mrhiBinding* binding, uint64_t total,
                              mrhiCommandBinding* recordedOut)
{
    bool uniform = slot->kind == mrhi_bindingUniformBuffer;
    uint64_t offset = binding->offset;
    if (offset > total)
    {
        return mrhi_errorInvalid;
    }
    uint64_t size = binding->size == MRHI_WHOLE_SIZE ? total - offset : binding->size;
    if (size == 0 || size > total - offset || size < slot->minSize || (!uniform && size % 4 != 0))
    {
        return mrhi_errorInvalid;
    }
    mrhiResult aligned = uniform ? MRHI_DEVICE_ALIGNMENT(device, uniformOffsetAlignment, offset)
                                 : MRHI_DEVICE_ALIGNMENT(device, storageOffsetAlignment, offset);
    mrhiResult sized = uniform ? MRHI_DEVICE_LIMIT(device, uniformBindingBytes, size)
                               : MRHI_DEVICE_LIMIT(device, storageBindingBytes, size);
    // What the adapter cannot do outranks what a device could ask for.
    if (aligned == mrhi_errorUnsupported || sized == mrhi_errorUnsupported)
    {
        return mrhi_errorUnsupported;
    }
    if (aligned != mrhi_success || sized != mrhi_success)
    {
        return mrhi_errorCapacity;
    }
    recordedOut->offset = offset;
    recordedOut->size = size;
    return mrhi_success;
}

// Checks a texture binding and records its view: success, or
// mrhi_errorInvalid.
static mrhiResult CheckTexture(const mrhiDevice* device, const mrhiShaderBinding* slot,
                               const mrhiBinding* binding, const mrhiTextureDef* texture,
                               mrhiCommandBinding* recordedOut)
{
    mrhiViewDef def = {
        .kind = binding->viewKind,
        .format = binding->viewFormat,
        .aspect = binding->range.aspect,
        .baseMip = binding->range.baseMip,
        .mipCount = binding->range.mipCount,
        .baseLayer = binding->range.baseLayer,
        .layerCount = binding->range.layerCount,
    };
    mrhiViewDef view;
    bool both = mrhiFormatHasDepth(texture->format) && mrhiFormatHasStencil(texture->format);
    if (def.kind != slot->viewDimension || (uint32_t)def.aspect > mrhi_aspectStencilOnly ||
        (both && def.aspect == mrhi_aspectAll) || !mrhiResolveView(texture, &def, &view))
    {
        return mrhi_errorInvalid;
    }
    bool valid = slot->kind == mrhi_bindingSampledTexture
                     ? slot->multisampled == (texture->sampleCount > 1) &&
                           IsSampledAs(device, view.format, view.aspect, slot->sampleType)
                     : view.mipCount == 1 && view.format == slot->format;
    if (!valid)
    {
        return mrhi_errorInvalid;
    }
    recordedOut->offset = view.baseLayer;
    recordedOut->size = view.layerCount;
    recordedOut->viewFormat = view.format;
    recordedOut->viewKind = view.kind;
    recordedOut->aspect = view.aspect;
    recordedOut->baseMip = (uint8_t)view.baseMip;
    recordedOut->mipCount = (uint8_t)view.mipCount;
    return mrhi_success;
}

// Checks a sampler binding: success, or the refusal.
static mrhiResult CheckSampler(const mrhiDevice* device, const mrhiShaderBinding* slot,
                               const mrhiBinding* binding, mrhiCommandBinding* recordedOut)
{
    if (binding->resource.index1 != 0)
    {
        return mrhi_errorInvalid;
    }
    if (!mrhiPoolIsLive(&device->samplers, binding->sampler.index1, binding->sampler.generation))
    {
        return mrhi_errorStale;
    }
    const mrhiSamplerSlot* sampler = &device->samplerSlots[binding->sampler.index1 - 1];
    bool comparison = slot->sampler == mrhi_samplerComparison;
    if (sampler->comparison != comparison ||
        (slot->sampler == mrhi_samplerNonFiltering && sampler->filtering))
    {
        return mrhi_errorInvalid;
    }
    recordedOut->offset = sampler->handle;
    return mrhi_success;
}

// Whether a binding to a buffer or texture asks for what is recorded of it,
// whose object and slot are the same: its range or view, given or left to
// be resolved.
MRHI_NODISCARD static bool AsksFor(const mrhiFrameResource* resource, bool buffer,
                                   const mrhiBinding* binding, const mrhiCommandBinding* recorded)
{
    if (buffer)
    {
        return binding->offset == recorded->offset &&
               (binding->size == recorded->size ||
                (binding->size == MRHI_WHOLE_SIZE &&
                 recorded->offset + recorded->size == mrhiBufferBytesOf(resource)));
    }
    const mrhiTextureDef* texture = mrhiFrameTextureOf(resource);
    const mrhiTextureRange* range = &binding->range;
    uint32_t mips = mrhiResolveCount(range->mipCount, range->baseMip, texture->mipLevels);
    uint32_t layers =
        mrhiResolveCount(range->layerCount, range->baseLayer,
                         texture->kind == mrhi_texture3d ? 1 : texture->depthOrLayers);
    mrhiFormat format =
        binding->viewFormat == mrhi_formatNone ? texture->format : binding->viewFormat;
    return (uint32_t)format == recorded->viewFormat &&
           (uint32_t)binding->viewKind == recorded->viewKind &&
           (uint32_t)range->aspect == recorded->aspect && range->baseMip == recorded->baseMip &&
           mips == recorded->mipCount && range->baseLayer == recorded->offset &&
           layers == recorded->size;
}

// Whether a binding asks for what the pass's table of the same container
// has in its place already, in a record. Then it is known to be right as
// long as its resource lives, which is asked first: a frame's resources and
// a pass's accesses stand once the frame is compiled, and what a scope holds
// against it was noted when that table was set. A sampler is never known,
// as another may have come back under its handle.
MRHI_NODISCARD static bool IsThere(mrhiDevice* device, const mrhiBinding* binding,
                                   const mrhiCommand* record)
{
    mrhiCommandBinding recorded;
    memcpy(&recorded, record, sizeof(recorded));
    if (recorded.kind == mrhi_bindingSampler || recorded.slot != binding->slot ||
        recorded.object != binding->resource.index1 ||
        mrhiFindFrameResource(device, binding->resource) == 0)
    {
        return false;
    }
    return AsksFor(&device->frameResources[recorded.object - 1],
                   recorded.kind <= mrhi_bindingReadOnlyStorageBuffer, binding, &recorded);
}

// Checks one binding against its slot and the pass, recording it:
// success, or the refusal.
static mrhiResult CheckBinding(mrhiDevice* device, const mrhiFramePass* pass,
                               const mrhiShaderBinding* slot, const mrhiBinding* binding,
                               mrhiCommandBinding* recordedOut, mrhiPassBinding* usedOut)
{
    *recordedOut = (mrhiCommandBinding){.slot = binding->slot, .kind = slot->kind};
    *usedOut = (mrhiPassBinding){.writes = mrhiSlotWrites(slot)};
    if (slot->kind == mrhi_bindingSampler)
    {
        return CheckSampler(device, slot, binding, recordedOut);
    }
    uint32_t object = mrhiFindFrameResource(device, binding->resource);
    if (object == 0)
    {
        return mrhi_errorStale;
    }
    recordedOut->object = object;
    const mrhiFrameResource* resource = &device->frameResources[object - 1];
    bool buffer = resource->kind == mrhiFrameBuffer || resource->kind == mrhiImportedBuffer;
    bool bufferSlot = slot->kind <= mrhi_bindingReadOnlyStorageBuffer;
    if (buffer != bufferSlot)
    {
        return mrhi_errorInvalid;
    }
    mrhiResult status = mrhi_success;
    uint8_t planes = 1;
    if (buffer)
    {
        status = CheckBuffer(device, slot, binding, mrhiBufferBytesOf(resource), recordedOut);
    }
    else
    {
        const mrhiTextureDef* texture = mrhiFrameTextureOf(resource);
        status = CheckTexture(device, slot, binding, texture, recordedOut);
        planes = recordedOut->aspect == mrhi_aspectStencilOnly ? 2
                 : recordedOut->aspect == mrhi_aspectDepthOnly ? 1
                                                               : mrhiFormatPlanes(texture->format);
    }
    mrhiFrameUse part = {
        .planes = planes,
        .baseMip = recordedOut->baseMip,
        .mipCount = recordedOut->mipCount,
        .baseLayer = (uint32_t)recordedOut->offset,
        .layerCount = (uint32_t)recordedOut->size,
    };
    if (status != mrhi_success)
    {
        return status;
    }
    uint32_t use = mrhiDeclaredUse(device, pass, object, KindsOf(slot), buffer ? nullptr : &part);
    // Only an access declared for both covers bindings that write and ones
    // that do not.
    bool both =
        use != 0 && device->frameUses[pass->firstUse + use - 1].use == mrhi_accessStorageReadWrite;
    usedOut->use = both ? use : 0;
    return use != 0 ? mrhi_success : mrhi_errorInvalid;
}

// Checks the bindings of a table, as many as it has slots, and makes what
// is recorded of each: success or the refusal.
static mrhiResult CheckTable(mrhiDevice* device, mrhiFramePass* pass,
                             const mrhiReflection* reflection, uint32_t table,
                             const mrhiBinding* bindings, uint32_t count,
                             mrhiCommand records[MRHI_MAX_TABLE_BINDINGS])
{
    mrhiPassBinding used[MRHI_MAX_TABLE_BINDINGS];
    uint64_t seen[(MRHI_TABLES * MRHI_MAX_TABLE_BINDINGS + 63) / 64] = {0};
    // The table the pass has set there of the same container, whose slots
    // are the same.
    const mrhiCommand* before =
        memcmp(pass->tableDigests[table], reflection->digest, MRHI_DIGEST_BYTES) == 0
            ? pass->tables[table]
            : nullptr;
    uint32_t at = 0;
    bool both = false;
    for (uint32_t i = 0; i < count; ++i)
    {
        at = mrhiFindSlot(reflection, table, bindings[i].slot, at);
        if (at == reflection->bindingCount || (seen[at / 64] >> (at % 64) & 1) != 0)
        {
            return mrhiDeviceMisuse(device, mrhi_diagnosticBindingsSlot);
        }
        seen[at / 64] |= UINT64_C(1) << (at % 64);
        used[i].use = 0;
        if (before != nullptr && IsThere(device, &bindings[i], &before[1 + i]))
        {
            records[i] = before[1 + i];
            ++at;
            continue;
        }
        mrhiCommandBinding recorded;
        mrhiResult status = CheckBinding(device, pass, &reflection->bindings[at], &bindings[i],
                                         &recorded, &used[i]);
        records[i] = (mrhiCommand){0};
        mrhiPutBinding(&records[i], &recorded);
        ++at;
        both = both || used[i].use != 0;
        if (status != mrhi_success)
        {
            return status == mrhi_errorInvalid
                       ? mrhiDeviceMisuse(device, mrhi_diagnosticBindingResource)
                       : status;
        }
    }
    return !both || mrhiPassTakes(device, pass, used, count)
               ? mrhi_success
               : mrhiDeviceMisuse(device, mrhi_diagnosticBindingScope);
}

mrhiResult mrhiPass_SetBindings(mrhiDevice* device, mrhiPassId id, uint32_t table,
                                const mrhiBinding* bindings, uint32_t count)
{
    if (device == nullptr)
    {
        return mrhi_errorInvalid;
    }
    if (bindings == nullptr && count > 0)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticNullArgument);
    }
    mrhiResult status = mrhi_success;
    mrhiFramePass* pass = mrhiRecordingPass(device, id, &status);
    if (pass == nullptr)
    {
        return status;
    }
    if (mrhiWorkOf(pass) == mrhiWorkTransfer)
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticBindingsTable);
    }
    status = MRHI_DEVICE_LIMIT(device, bindingTables, (uint64_t)table + 1);
    if (status != mrhi_success)
    {
        return status;
    }
    const mrhiReflection* reflection = ReflectionOf(device, pass, &status);
    if (reflection == nullptr)
    {
        return status;
    }
    if (count != TableSize(reflection, table))
    {
        return mrhiDeviceMisuse(device, mrhi_diagnosticBindingsCount);
    }
    // Checked first, so that a refused table takes no room.
    mrhiCommand checked[MRHI_MAX_TABLE_BINDINGS];
    status = CheckTable(device, pass, reflection, table, bindings, count, checked);
    if (status != mrhi_success)
    {
        return status;
    }
    // A table the shader lacks counts as set, for the limit it shares with
    // the vertex buffers, but no driver hears of it: its pipeline may have
    // no place for one.
    if (count > 0)
    {
        mrhiCommand* records = mrhiTakeCommands(device, pass, mrhiCommandBindings, 1 + count);
        if (records == nullptr)
        {
            return mrhi_errorCapacity;
        }
        records[0] = (mrhiCommand){
            .type = mrhiCommandBindings, .payload = (uint16_t)count, .a = table, .b = count};
        memcpy(&records[1], checked, count * sizeof(checked[0]));
        pass->tables[table] = records;
        pass->tablesReady = false;
    }
    pass->tablesSet |= (uint8_t)(1u << table);
    memcpy(pass->tableDigests[table], reflection->digest, MRHI_DIGEST_BYTES);
    return mrhi_success;
}
