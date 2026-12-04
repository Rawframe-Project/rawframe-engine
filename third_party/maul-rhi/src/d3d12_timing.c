// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The D3D12 driver's present times (d3d12_timing.h). A swapchain's
// statistics are read each time the core takes answers, while it has a
// timed present waiting. A read gives the latest present shown, the
// refresh it was shown at, and that refresh's QueryPerformanceCounter
// time, which is the host's clock; it is kept only when the present was
// shown at that refresh, whose time is then its own. A read DXGI calls
// disjoint starts the history again.
//
// The trap is a display of variable refresh, where the desktop composes
// a windowed swapchain: there a read may give a time still to come, or
// one before the time an earlier read gave (an RTX 5080's 240 Hz
// display, #6). A read is kept only when its time has passed and it
// moves on from the newest kept in count, refresh and time; so a time is
// never answered out of order. The refresh period is reported only when
// at least MRHI_D3D12_AGREE intervals are kept and all agree within 2%,
// and is 0 for a refresh that varies.
//
// A present the statistics never come to is unknown a second after its
// frame was seen finished, whether its swapchain presents again or not:
// a swapchain that reaches no display, or one left idle after a read
// that was not kept, is never read again with its count.

#include "d3d12_timing.h"

#include "invariant.h"

#include <stdalign.h>
#include <string.h>

// How long after its frame was seen finished a timed present is given
// up on, in nanoseconds: the bound drivers.md sets.
#define MRHI_D3D12_GIVE_UP_NS UINT64_C(1000000000)

// The intervals between presents shown that must agree before a refresh
// period is reported.
#define MRHI_D3D12_AGREE 3

mrhiD3d12TimingRoom mrhiD3d12PlanTiming(mrhiLayout* layout, const mrhiDeviceBudgets* limits,
                                        bool granted)
{
    return (mrhiD3d12TimingRoom){
        .timed = mrhiLayoutAdd(layout, granted ? limits->presentTimings : 0, sizeof(mrhiD3d12Timed),
                               alignof(mrhiD3d12Timed)),
        .histories = mrhiLayoutAdd(layout, granted ? limits->surfaces : 0, sizeof(mrhiD3d12History),
                                   alignof(mrhiD3d12History)),
    };
}

void mrhiD3d12LayTiming(mrhiD3d12Timing* timing, unsigned char* block,
                        const mrhiD3d12TimingRoom* room, const mrhiDeviceBudgets* limits,
                        bool granted)
{
    LARGE_INTEGER frequency;
    (void)QueryPerformanceFrequency(&frequency);
    timing->timed = (mrhiD3d12Timed*)(block + room->timed);
    timing->count = 0;
    timing->limit = granted ? limits->presentTimings : 0;
    timing->histories = (mrhiD3d12History*)(block + room->histories);
    for (uint32_t i = 0; granted && i < limits->surfaces; ++i)
    {
        timing->histories[i] = (mrhiD3d12History){0};
    }
    timing->frequency = (uint64_t)frequency.QuadPart;
}

void mrhiD3d12KeepTimed(mrhiD3d12Timing* timing, const mrhiDriverFrame* frame, uint64_t tag,
                        uint64_t frames)
{
    for (uint32_t i = 0; i < frame->resourceCount; ++i)
    {
        const mrhiDriverResource* resource = &frame->resources[i];
        if (!resource->timed)
        {
            continue;
        }
        // The core owes at most presentTimings answers at once.
        MRHI_ASSERT(timing->count < timing->limit);
        UINT count = 0;
        IDXGISwapChain3* swapchain = mrhiD3d12DxgiOf(timing->swapchains, resource->handle);
        bool known = SUCCEEDED(IDXGISwapChain3_GetLastPresentCount(swapchain, &count));
        timing->timed[timing->count++] = (mrhiD3d12Timed){
            .tag = tag,
            .frame = frames,
            .resource = i + 1,
            .swapchain = resource->handle,
            .count = count,
            .ended = !known,
        };
    }
}

void mrhiD3d12EndTiming(mrhiD3d12Timing* timing, uint64_t swapchain)
{
    for (uint32_t i = 0; i < timing->count; ++i)
    {
        timing->timed[i].ended = timing->timed[i].ended || timing->timed[i].swapchain == swapchain;
    }
    if (timing->limit > 0)
    {
        timing->histories[swapchain - 1] = (mrhiD3d12History){0};
    }
}

// A QueryPerformanceCounter time in nanoseconds.
static uint64_t Nanoseconds(const mrhiD3d12Timing* timing, uint64_t ticks)
{
    uint64_t perSecond = timing->frequency;
    return ticks / perSecond * UINT64_C(1000000000) +
           ticks % perSecond * UINT64_C(1000000000) / perSecond;
}

// Reads a swapchain's statistics into its history.
static void Read(mrhiD3d12Timing* timing, uint64_t swapchain)
{
    mrhiD3d12History* history = &timing->histories[swapchain - 1];
    DXGI_FRAME_STATISTICS stats = {0};
    HRESULT result =
        IDXGISwapChain3_GetFrameStatistics(mrhiD3d12DxgiOf(timing->swapchains, swapchain), &stats);
    if (result == DXGI_ERROR_FRAME_STATISTICS_DISJOINT)
    {
        history->count = 0;
        return;
    }
    const mrhiD3d12Shown* newest =
        history->count > 0 ? &history->shown[history->count - 1] : nullptr;
    LARGE_INTEGER now;
    (void)QueryPerformanceCounter(&now);
    if (FAILED(result) || stats.SyncQPCTime.QuadPart <= 0 ||
        stats.SyncQPCTime.QuadPart > now.QuadPart || stats.PresentCount == 0 ||
        stats.PresentRefreshCount != stats.SyncRefreshCount)
    {
        return;
    }
    uint64_t ns = Nanoseconds(timing, (uint64_t)stats.SyncQPCTime.QuadPart);
    if (newest != nullptr && (stats.PresentCount <= newest->count ||
                              stats.PresentRefreshCount <= newest->refresh || ns <= newest->ns))
    {
        return;
    }
    if (history->count == MRHI_D3D12_SHOWN)
    {
        memmove(history->shown, history->shown + 1,
                (MRHI_D3D12_SHOWN - 1) * sizeof(history->shown[0]));
        --history->count;
    }
    history->shown[history->count++] = (mrhiD3d12Shown){
        .count = stats.PresentCount,
        .refresh = stats.PresentRefreshCount,
        .ns = ns,
    };
}

// The refresh period over a swapchain's history, when every interval
// between the presents kept agrees within 2%; 0 for fewer than
// MRHI_D3D12_AGREE intervals, which agree by chance on a refresh that
// varies, or for intervals that do not agree.
static uint64_t Period(const mrhiD3d12History* history)
{
    if (history->count <= MRHI_D3D12_AGREE)
    {
        return 0;
    }
    uint64_t shortest = UINT64_MAX;
    uint64_t longest = 0;
    for (uint32_t i = 1; i < history->count; ++i)
    {
        const mrhiD3d12Shown* before = &history->shown[i - 1];
        const mrhiD3d12Shown* after = &history->shown[i];
        uint64_t period = (after->ns - before->ns) / (after->refresh - before->refresh);
        shortest = period < shortest ? period : shortest;
        longest = period > longest ? period : longest;
    }
    return longest > 0 && longest - shortest <= longest / 50 ? longest : 0;
}

// What became of a timed present by its swapchain's history, or false
// while the statistics have not come to it yet.
MRHI_NODISCARD static bool Settle(const mrhiD3d12Timing* timing, const mrhiD3d12Timed* timed,
                                  uint64_t now, mrhiPresentTime* timeOut)
{
    *timeOut = (mrhiPresentTime){.outcome = mrhi_presentUnknown};
    if (timed->ended)
    {
        return true;
    }
    const mrhiD3d12History* history = &timing->histories[timed->swapchain - 1];
    for (uint32_t i = 0; i < history->count; ++i)
    {
        const mrhiD3d12Shown* shown = &history->shown[i];
        if (shown->count == timed->count)
        {
            *timeOut = (mrhiPresentTime){
                .outcome = mrhi_presentShown,
                .shownNs = shown->ns,
                .refreshNs = Period(history),
            };
            return true;
        }
        // Between two presents shown a refresh apart, it was replaced
        // before it was shown.
        if (i > 0 && history->shown[i - 1].count < timed->count && timed->count < shown->count)
        {
            bool adjacent = shown->refresh - history->shown[i - 1].refresh == 1;
            timeOut->outcome = adjacent ? mrhi_presentSkipped : mrhi_presentUnknown;
            return true;
        }
    }
    // Before the history's oldest, it passed unseen.
    bool waiting = (history->count == 0 || history->shown[0].count < timed->count) &&
                   now - timed->finishedNs < MRHI_D3D12_GIVE_UP_NS;
    return !waiting;
}

size_t mrhiD3d12AnswerTimed(mrhiD3d12Timing* timing, uint64_t finished,
                            mrhiDriverPresentTime* times, size_t capacity)
{
    LARGE_INTEGER counter;
    (void)QueryPerformanceCounter(&counter);
    uint64_t now = Nanoseconds(timing, (uint64_t)counter.QuadPart);
    // Each swapchain with a timed present its frame finished is read once.
    for (uint32_t i = 0; i < timing->count; ++i)
    {
        mrhiD3d12Timed* timed = &timing->timed[i];
        if (timed->frame <= finished && timed->finishedNs == 0)
        {
            timed->finishedNs = now;
        }
        bool first = timed->frame <= finished && !timed->ended;
        for (uint32_t j = 0; first && j < i; ++j)
        {
            first = !(timing->timed[j].frame <= finished && !timing->timed[j].ended &&
                      timing->timed[j].swapchain == timed->swapchain);
        }
        if (first)
        {
            Read(timing, timed->swapchain);
        }
    }
    size_t moved = 0;
    uint32_t i = 0;
    while (i < timing->count && moved < capacity)
    {
        const mrhiD3d12Timed* timed = &timing->timed[i];
        mrhiPresentTime time;
        if (timed->frame > finished || !Settle(timing, timed, now, &time))
        {
            ++i;
            continue;
        }
        times[moved++] = (mrhiDriverPresentTime){
            .tag = timed->tag,
            .resource = timed->resource,
            .time = time,
        };
        timing->timed[i] = timing->timed[--timing->count];
    }
    return moved;
}
