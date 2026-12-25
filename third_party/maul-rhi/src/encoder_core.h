// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// What the encoder's commands share: a recording pass found by id, what
// it records, and records taken from the frame's arena.

#ifndef MAUL_RHI_SRC_ENCODER_CORE_H
#define MAUL_RHI_SRC_ENCODER_CORE_H

#include "device_core.h"

#include "maul-rhi/encoder.h"

// What a pass records: a render pass draws, a pass without targets
// dispatches, a transfer pass copies.
typedef enum mrhiPassWork
{
    mrhiWorkRender,
    mrhiWorkCompute,
    mrhiWorkTransfer,
} mrhiPassWork;

mrhiPassWork mrhiWorkOf(const mrhiFramePass* pass);

// The pass an id names in the open, compiled frame, recording, and not
// native (a native pass refuses every encoder call): or NULL with the
// refusal.
mrhiFramePass* mrhiRecordingPass(mrhiDevice* device, mrhiPassId id, mrhiResult* statusOut);

// Hands a native pass the program's command buffer, once, while it is
// recorded: success, mrhi_errorState, or a counted misuse for a NULL
// buffer or a pass that is not native.
mrhiResult mrhiSetNativeCommands(mrhiDevice* device, mrhiPassId id, void* commands);

// The pass the id names, begun and not ended, native or not: NULL with
// the refusal in statusOut otherwise.
mrhiFramePass* mrhiOpenPass(mrhiDevice* device, mrhiPassId id, mrhiResult* statusOut);

// Takes count records, at most a chunk's, for a command of a type and its
// payload, in the pass's last chunk or a new one: the records, or NULL when the arena or the
// staging was full, recorded as a refusal by that limit. A full arena marks the pass so that its
// frame is never submitted without the command.
mrhiCommand* mrhiTakeCommands(mrhiDevice* device, mrhiFramePass* pass, mrhiCommandType type,
                              uint32_t count);

// Write a payload struct into a record the pass took, field by field,
// so the struct's padding keeps the record's zeros.
void mrhiPutBufferSide(mrhiCommand* record, const mrhiCommandBufferSide* side);
void mrhiPutTextureSide(mrhiCommand* record, const mrhiCommandTextureSide* side);
void mrhiPutBinding(mrhiCommand* record, const mrhiCommandBinding* binding);

// The access kinds as bits, for the kinds a command accepts.
#define MRHI_KIND(kind) (1u << (kind))

// The use the pass declares, its place in the pass plus one or 0, or
// whether it declares one, of a frame resource (its slot plus one) of one
// of the kinds, covering a part of it: the part's planes,
// mips and layers, or any use for a buffer (part NULL). Target uses are
// of no access kind.
MRHI_NODISCARD uint32_t mrhiDeclaredUse(const mrhiDevice* device, const mrhiFramePass* pass,
                                        uint32_t object, uint32_t kinds, const mrhiFrameUse* part);
MRHI_NODISCARD bool mrhiPassDeclares(const mrhiDevice* device, const mrhiFramePass* pass,
                                     uint32_t object, uint32_t kinds, const mrhiFrameUse* part);

// Where a pass's uses of a frame resource (its slot plus one) begin among
// its places: its useCount, or a place of another, when it has none.
MRHI_NODISCARD uint32_t mrhiFirstUsePlace(const mrhiDevice* device, const mrhiFramePass* pass,
                                          uint32_t object);

// The index of a table's slot in a reflection: or its bindingCount for a
// slot the table lacks. The one expected is tried first, since a program
// most often gives a table's bindings in their order.
MRHI_NODISCARD uint32_t mrhiFindSlot(const mrhiReflection* reflection, uint32_t table,
                                     uint32_t slot, uint32_t expected);

// Whether a shader may write through a slot.
MRHI_NODISCARD bool mrhiSlotWrites(const mrhiShaderBinding* slot);

// A binding of a table: the use of the pass that covers it, its place plus
// one, where the pass declares that for reading and writing, or 0; and
// whether a shader may write through it.
typedef struct mrhiPassBinding
{
    uint32_t use;
    bool writes;
} mrhiPassBinding;

// Whether a pass may set a table of these bindings: in one with targets no
// use it declares is bound to be written by one binding and to be only
// read by another (scope.c). Notes the bindings of a table it takes.
MRHI_NODISCARD bool mrhiPassTakes(const mrhiDevice* device, mrhiFramePass* pass,
                                  const mrhiPassBinding* bindings, uint32_t count);

// Whether the bindings that the pass's tables, all set, give a pipeline of
// a reflection may stand in one draw or dispatch (scope.c). Notes it in the
// pass, so it is asked only when a table or the pipeline changed.
MRHI_NODISCARD bool mrhiBindingsAgree(mrhiFramePass* pass, const mrhiReflection* reflection);

// Whether the dispatch being recorded, with the pass's tables and a
// pipeline ready to run, may overlap every dispatch since the pass's last
// that may not: nothing one of them may write is read or written by the
// other. Asked once for each dispatch, in the pass's order, once its record
// is taken.
MRHI_NODISCARD bool mrhiMayOverlap(const mrhiDevice* device, mrhiFramePass* pass,
                                   const mrhiPipelineSlot* slot);

// The bytes of a buffer of the open frame, declared or imported.
uint64_t mrhiBufferBytesOf(const mrhiFrameResource* resource);

// The check a range a command reaches fails first: its alignment, its
// extent, then the access the pass declares; 0 when it holds.
static inline mrhiDiagnosticCode mrhiRangeFault(bool aligned, bool within, bool declared)
{
    if (!aligned)
    {
        return mrhi_diagnosticTransferAlignment;
    }
    if (!within)
    {
        return mrhi_diagnosticTransferRange;
    }
    return declared ? 0 : mrhi_diagnosticUndeclaredAccess;
}

#endif // MAUL_RHI_SRC_ENCODER_CORE_H
