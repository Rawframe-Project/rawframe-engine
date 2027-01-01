// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The state of a D3D12 frame's recording: its command list, the frame's
// objects by slot with each buffer's D3D12 state, the staging and
// readback buffers copies name as object 0, the descriptor rings the
// pass's targets and bindings take, and what the pass has set. Included
// by the driver's files only.

#ifndef MAUL_RHI_SRC_D3D12_STATE_H
#define MAUL_RHI_SRC_D3D12_STATE_H

#include "d3d12_pipeline.h"
#include "d3d12_resource.h"
#include "d3d12_samplers.h"
#include "d3d12_visible.h"
#include "driver.h"

#include "maul-rhi/shader.h"

// The resource barriers gathered before they are recorded together.
#define MRHI_D3D12_BARRIERS 64

// The most discards that wait for them.
#define MRHI_D3D12_DISCARDS 16

// The plan's states, which a texture's subresources are counted by.
#define MRHI_D3D12_STATES (mrhi_stateSealed + 1)
// The vertex buffers a pipeline reads at most.
#define MRHI_D3D12_VERTEX_BUFFERS D3D12_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT

// The queues a device runs a frame's passes on, its lanes: the direct
// queue, which presents and runs the native passes, the compute queue
// and the copy queue (d3d12_lanes.h).
typedef enum mrhiD3d12Lane
{
    mrhiD3d12LaneDirect,
    mrhiD3d12LaneCompute,
    mrhiD3d12LaneCopy,
    mrhiD3d12LaneCount,
} mrhiD3d12Lane;

// A frame's object: its resource, whether it is a texture (with its def)
// or a buffer, and a buffer's D3D12 state on each lane. Every buffer
// starts each lane's batch of work in the common state, since D3D12
// decays buffers to it when a command list finishes. A texture's
// undefined parts are in the initial state; a placed target is discarded
// at its first use, which D3D12 asks of placed render target and depth
// textures before anything else. The bytes of a device's zeros, which
// resolves and clears copy in pieces: enough that a texture's clear by
// copies is not slowed by their count, which made 64 KiB of them take
// 2.5 times as long on WARP.
#define MRHI_D3D12_ZERO_BYTES UINT64_C(1048576)
// The views a slot holds for clears beside one a frame resource: a clear
// past them copies zeros instead.
#define MRHI_D3D12_CLEAR_VIEWS 256u

typedef struct mrhiD3d12Object
{
    ID3D12Resource* resource;
    // The resource's number (d3d12_resource.h), 0 for a surface's image,
    // whose views are not kept.
    uint64_t number;
    const mrhiTextureDef* texture;
    D3D12_RESOURCE_STATES state[mrhiD3d12LaneCount];
    // Whether D3D12 itself took a buffer from the common state to its
    // state on the lane, as no barrier moved it there.
    bool promoted[mrhiD3d12LaneCount];
    D3D12_RESOURCE_STATES initial;
    bool discard;
    // Whether that discard waits for the barriers queued with it.
    bool discarding;
    // Whether a transient's first use has an aliasing barrier before it,
    // as its memory may have held another since its last; and, for a
    // buffer that has, that use's pass, 0 until the passes have lanes.
    bool activate;
    uint32_t activatedBy;
    // Whether a pass that may run off the direct queue is the first to use
    // it, or a part of it.
    bool startsAsync;
    // Whether a transient texture's subresources are counted by the plan's
    // state they are in, so that the frame's end knows whether it is one;
    // every count is 0 until the first barrier.
    bool counted;
    uint32_t moved[MRHI_D3D12_STATES];
    // A shared texture's state so far, which begins and ends each frame
    // common (d3d12_barrier.c).
    D3D12_RESOURCE_STATES shared;
    // The view the frame's passes read a buffer's indirect arguments
    // through where a kernel writes them again (d3d12_expand.c): null
    // until the first does.
    D3D12_GPU_DESCRIPTOR_HANDLE records;
} mrhiD3d12Object;

// A range of the readback ring a frame fills.
typedef struct mrhiD3d12Range
{
    uint64_t offset;
    uint64_t size;
} mrhiD3d12Range;

// A CPU-only descriptor ring of a frame slot: its heap's start, step,
// the descriptors it holds and those taken.
typedef struct mrhiD3d12Ring
{
    D3D12_CPU_DESCRIPTOR_HANDLE start;
    UINT step;
    uint32_t capacity;
    uint32_t taken;
} mrhiD3d12Ring;

// A buffer the bound tables use, by frame slot plus one, and the state
// the use needs.
typedef struct mrhiD3d12Bound
{
    uint32_t object;
    D3D12_RESOURCE_STATES state;
} mrhiD3d12Bound;

// The table a place was given last in the frame: its command, the pipeline
// it was written for, its descriptors and how many buffers it uses. The
// same command again under the same root signature takes the descriptors
// again, as those the frame's rings gave stay as they are.
typedef struct mrhiD3d12Table
{
    const mrhiCommand* command;
    const mrhiD3d12Pipeline* pipeline;
    D3D12_GPU_DESCRIPTOR_HANDLE views;
    D3D12_GPU_DESCRIPTOR_HANDLE samplers;
    uint32_t boundCount;
} mrhiD3d12Table;

// A vertex buffer set, by frame slot plus one (0 for none), with its
// offset and bytes.
typedef struct mrhiD3d12Vertices
{
    uint32_t object;
    uint32_t stride;
    uint64_t offset;
    uint64_t size;
} mrhiD3d12Vertices;

// The command signatures of indirect draws and dispatches without the
// vertex information.
typedef enum mrhiD3d12Indirect
{
    mrhiD3d12IndirectDraw,
    mrhiD3d12IndirectDrawIndexed,
    mrhiD3d12IndirectDispatch,
    mrhiD3d12IndirectCount,
} mrhiD3d12Indirect;

// One of the library's own compute programs: its DXIL, with the root
// signature embedded in it, the one time D3D12 is asked for it, and what it
// made: no state where it refused.
typedef struct mrhiD3d12Kernel
{
    const uint8_t* dxil;
    size_t bytes;
    ID3D12RootSignature* root;
    ID3D12PipelineState* state;
    INIT_ONCE once;
} mrhiD3d12Kernel;

typedef struct mrhiD3d12Recorder
{
    ID3D12Device* device;
    // The list recording, its lane, and the states that lane's lists take.
    ID3D12GraphicsCommandList* list;
    mrhiD3d12Lane lane;
    D3D12_RESOURCE_STATES laneStates;
    // The device's objects; its query sets keep the queries the frame
    // writes.
    mrhiD3d12Objects* objects;
    const mrhiD3d12Pipelines* pipelines;
    const mrhiDriverFrame* frame;
    const mrhiDriverPass* pass;
    // The number of this recording, by which the sets keep the queries it
    // wrote: a frame that is refused leaves none to the next.
    uint64_t recording;
    // The frame's objects by slot less one; a null resource for one no
    // pass uses.
    mrhiD3d12Object* table;
    // The buffer the frame's uploads are in, its region's, and the slot's
    // own, which has the records its single draws are written to.
    ID3D12Resource* staging;
    ID3D12Resource* words;
    ID3D12Resource* readback;
    mrhiD3d12Ring targets;
    mrhiD3d12Ring depths;
    // The places its tables take in the visible heaps.
    mrhiD3d12ViewRing* views;
    const mrhiD3d12Places* samplers;
    // Each program heap's resource and sampler descriptors, and the
    // regions of the pass's heap, which heap tables point at.
    uint32_t heapEntries;
    uint32_t heapSamplers;
    D3D12_GPU_DESCRIPTOR_HANDLE heapViews;
    D3D12_GPU_DESCRIPTOR_HANDLE heapSamplerViews;
    D3D12_RESOURCE_BARRIER barriers[MRHI_D3D12_BARRIERS];
    uint32_t barrierCount;
    // The placed targets to discard once the queued barriers are recorded.
    mrhiD3d12Object* discards[MRHI_D3D12_DISCARDS];
    uint32_t discardCount;
    // The frame's next barrier to record.
    size_t barrierAt;
    uint32_t labelCount;
    // The ranges of the readback ring the frame fills.
    mrhiD3d12Range* readbacks;
    uint32_t readbackCount;
    uint32_t readbackLimit;
    // The pipeline set, and the root signatures set for each bind point.
    // The pass's root block: zeros where it wrote none, set whole with
    // each pipeline, since root constants hold nothing defined until set
    // and a new root signature drops them.
    const mrhiD3d12Pipeline* pipeline;
    uint8_t root[MRHI_MAX_CONTAINER_ROOT_BLOCK_BYTES];
    ID3D12RootSignature* graphicsRoot;
    ID3D12RootSignature* computeRoot;
    // Whether the pass has dispatched, so that a later dispatch may have to
    // wait for what that one wrote.
    bool dispatched;
    // The buffers each table bound for graphics (0) and compute (1) uses.
    mrhiD3d12Bound bound[2][MRHI_D3D12_TABLES][MRHI_MAX_TABLE_BINDINGS];
    uint32_t boundCounts[2][MRHI_D3D12_TABLES];
    // The last table of each place, which outlives its pass, and a bit for
    // each that the pass itself has set.
    mrhiD3d12Table lastTables[2][MRHI_D3D12_TABLES];
    uint32_t tablesSet[2];
    // The sampler tables written, and whether one of the frame's tables of
    // either kind found too few places left.
    mrhiD3d12SamplerRuns* samplerRuns;
    bool placesFull;
    // The vertex buffers the pass has set, in vertexSlots slots from the
    // first, which go to the list at the next draw since their strides are
    // the pipeline's; those the list has, with their strides; and the
    // index buffer.
    mrhiD3d12Vertices vertices[MRHI_D3D12_VERTEX_BUFFERS];
    mrhiD3d12Vertices listVertices[MRHI_D3D12_VERTEX_BUFFERS];
    uint32_t vertexSlots;
    bool verticesChanged;
    uint32_t indexObject;
    // Whether every buffer the pass has set is in the state its use needs:
    // until a pipeline, a table or a buffer is set. Nothing else within a
    // pass takes one out of it: read-only uses gather their states, and a
    // buffer that a pass both writes and reads as storage changes between
    // the two with a table.
    bool buffersReady;
    // The queries the pass has open, by set, 0 for none, and index: the list
    // does not close with one open.
    uint64_t openOcclusionSet;
    uint64_t openStatisticsSet;
    uint32_t openQuery;
    uint32_t openStatistics;
    ID3D12CommandSignature* const* signatures;
    // The zeros a resolve copies for queries the frame did not write,
    // and a clear copies, MRHI_D3D12_ZERO_BYTES of them, and the CPU-only
    // views a clear of a buffer's view names.
    ID3D12Resource* zeros;
    // As many set bytes, on a device that fills transients.
    ID3D12Resource* ones;
    mrhiD3d12Ring clears;
    // The slot's buffer that the arguments of indirect draws setting the
    // vertex information and of guarded dispatches are written to, made at
    // its first use, its state, and where in it the arguments of the
    // pass's next such draw or dispatch lie.
    ID3D12Resource** scratch;
    uint64_t scratchBytes;
    uint64_t scratchUsed;
    D3D12_RESOURCE_STATES scratchState;
    uint64_t argumentsAt;
    // Where the frame's single draws of that kind have their records: in
    // the slot's own buffer from a byte on, past the room for uploads.
    uint32_t* places;
    uint64_t placesAt;
    uint32_t placeCount;
    uint32_t placeLimit;
    // The kernel expanding counted draws' records.
    const mrhiD3d12Kernel* expand;
    // The kernel guarding indirect dispatches' counts in the scratch
    // buffer, and the device's workgroupsPerDimension.
    const mrhiD3d12Kernel* guard;
    uint32_t workgroupsPerDimension;
    // mrhi_errorCapacity once a descriptor ring or the scratch buffer runs
    // out, or what D3D12 says where it makes no command list, which fails
    // the frame, and the budget that ran out.
    mrhiResult status;
    mrhiDiagnosticCode budget;
} mrhiD3d12Recorder;

// Fails the frame for a budget that ran out, unless it failed already.
static inline void mrhiD3d12RunOut(mrhiD3d12Recorder* recorder, mrhiDiagnosticCode budget)
{
    if (recorder->status == mrhi_success)
    {
        recorder->status = mrhi_errorCapacity;
        recorder->budget = budget;
    }
}

#endif // MAUL_RHI_SRC_D3D12_STATE_H
