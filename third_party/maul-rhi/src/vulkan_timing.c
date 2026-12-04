// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The Vulkan driver's present times (vulkan_timing.h). A swapchain
// reports a present once its stages have all passed, in a time domain it
// names: the host's clock, whose times are taken as they are, or its own
// clock, of the stage or of the swapchain, in nanoseconds, whose times
// are moved into the host's by one pair of calibrated timestamps per
// read. Each timed swapchain's queue is read whenever answers are taken,
// whether or not a present of it is still owed, so that reports of
// presents given up on leave it; each report read frees the room its
// present took (vulkan_swapchain.h). The refresh period is the
// swapchain's own where its refresh is fixed, and 0 where it varies.

#include "vulkan_timing.h"

#include "invariant.h"
#include "vulkan_adapter.h"

#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <time.h>
#endif

// How long after its frame was seen finished a timed present is given
// up on, in nanoseconds: the bound drivers.md sets.
#define MRHI_VULKAN_GIVE_UP_NS UINT64_C(1000000000)

// The reports read at once from a swapchain's queue, and the rounds read
// at most each time answers are taken.
#define MRHI_VULKAN_REPORTS 16
#define MRHI_VULKAN_ROUNDS  4

// The stages a report may hold: every stage a present may ask for.
#define MRHI_VULKAN_STAGES 4

const char* const mrhiVulkanTimingExtensions[MRHI_VULKAN_TIMING_EXTENSIONS] = {
    VK_EXT_PRESENT_TIMING_EXTENSION_NAME,
    VK_KHR_PRESENT_ID_2_EXTENSION_NAME,
    VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME,
};

bool mrhiVulkanCanTime(const mrhiVulkan* vulkan, const mrhiAllocator* allocator,
                       VkPhysicalDevice device)
{
    const char* const names[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME, mrhiVulkanTimingExtensions[0],
                                 mrhiVulkanTimingExtensions[1], mrhiVulkanTimingExtensions[2]};
    VkTimeDomainKHR host = mrhiVulkanHostDomain();
    if (host == VK_TIME_DOMAIN_MAX_ENUM_KHR || !vulkan->surfaces ||
        vulkan->vkGetPhysicalDeviceSurfaceCapabilities2KHR == nullptr ||
        mrhiVulkanExtensions(vulkan, allocator, device, names, 4) != 0xFu)
    {
        return false;
    }
    VkPhysicalDevicePresentId2FeaturesKHR ids = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_2_FEATURES_KHR};
    VkPhysicalDevicePresentTimingFeaturesEXT timing = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_TIMING_FEATURES_EXT,
        .pNext = &ids,
    };
    VkPhysicalDeviceFeatures2 features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
        .pNext = &timing,
    };
    vulkan->vkGetPhysicalDeviceFeatures2(device, &features);
    PFN_vkVoidFunction read = vulkan->vkGetInstanceProcAddr(
        vulkan->instance, "vkGetPhysicalDeviceCalibrateableTimeDomainsKHR");
    if (!timing.presentTiming || !ids.presentId2 || read == nullptr)
    {
        return false;
    }
    PFN_vkGetPhysicalDeviceCalibrateableTimeDomainsKHR domainsOf = nullptr;
    memcpy((void*)&domainsOf, (const void*)&read, sizeof(read));
    VkTimeDomainKHR domains[8];
    uint32_t count = 8;
    VkResult listed = domainsOf(device, &count, domains);
    bool calibrates = false;
    for (uint32_t i = 0; i < count && (listed == VK_SUCCESS || listed == VK_INCOMPLETE); ++i)
    {
        calibrates = calibrates || domains[i] == host;
    }
    return calibrates;
}

void mrhiVulkanLayTiming(mrhiVulkanTiming* timing, mrhiVulkanTimed* table, uint32_t limit,
                         const mrhiVulkanSwapchains* swapchains)
{
    uint64_t frequency = UINT64_C(1000000000);
#ifdef _WIN32
    LARGE_INTEGER perSecond;
    (void)QueryPerformanceFrequency(&perSecond);
    frequency = (uint64_t)perSecond.QuadPart;
#endif
    *timing = (mrhiVulkanTiming){
        .swapchains = swapchains,
        .timed = table,
        .limit = limit,
        .frequency = frequency,
    };
}

// The host's clock's ticks in nanoseconds.
static uint64_t Nanoseconds(const mrhiVulkanTiming* timing, uint64_t ticks)
{
    uint64_t perSecond = timing->frequency;
    return ticks / perSecond * UINT64_C(1000000000) +
           ticks % perSecond * UINT64_C(1000000000) / perSecond;
}

// The host's clock now, in nanoseconds.
static uint64_t Now(const mrhiVulkanTiming* timing)
{
#ifdef _WIN32
    LARGE_INTEGER count;
    (void)QueryPerformanceCounter(&count);
    return Nanoseconds(timing, (uint64_t)count.QuadPart);
#else
    (void)timing;
    struct timespec now;
    (void)clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * UINT64_C(1000000000) + (uint64_t)now.tv_nsec;
#endif
}

void mrhiVulkanKeepTimed(mrhiVulkanTiming* timing, const mrhiDriverFrame* frame, uint64_t tag,
                         uint64_t serial)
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
        const mrhiVulkanSwapchain* slot =
            mrhiVulkanSwapchainOf(timing->swapchains, resource->handle);
        // An untimed swapchain, a present that could not ask for want of
        // room in its queue, or one that failed, is never reported.
        bool reports = slot != nullptr && slot->timed && slot->asked && slot->presented >= 0;
        timing->timed[timing->count++] = (mrhiVulkanTimed){
            .tag = tag,
            .serial = serial,
            .resource = i + 1,
            .swapchain = resource->handle,
            .presentId = reports ? slot->presentId : 0,
            .ended = !reports,
        };
    }
}

void mrhiVulkanEndTiming(mrhiVulkanTiming* timing, uint64_t swapchain)
{
    for (uint32_t i = 0; i < timing->count; ++i)
    {
        timing->timed[i].ended = timing->timed[i].ended || timing->timed[i].swapchain == swapchain;
    }
}

// A swapchain's clock against the host's: a time of it and the host's
// time then, in nanoseconds, for the domain and id they were read for.
typedef struct Calibration
{
    bool read;
    VkTimeDomainKHR domain;
    uint64_t domainId;
    uint64_t stamp;
    uint64_t hostNs;
} Calibration;

// Calibrates a swapchain's clock of a domain against the host's: false
// when the call fails.
MRHI_NODISCARD static bool Calibrate(const mrhiVulkanTiming* timing,
                                     const mrhiVulkanSwapchain* slot, VkTimeDomainKHR domain,
                                     uint64_t domainId, Calibration* calibration)
{
    const VkSwapchainCalibratedTimestampInfoEXT swapchain = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CALIBRATED_TIMESTAMP_INFO_EXT,
        .swapchain = slot->swapchain,
        .presentStage = domain == VK_TIME_DOMAIN_PRESENT_STAGE_LOCAL_EXT ? slot->stage : 0,
        .timeDomainId = domainId,
    };
    const VkCalibratedTimestampInfoKHR infos[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_KHR,
            .pNext = &swapchain,
            .timeDomain = domain,
        },
        {
            .sType = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_KHR,
            .timeDomain = mrhiVulkanHostDomain(),
        },
    };
    uint64_t stamps[2] = {0};
    uint64_t deviation = 0;
    const mrhiVulkanSwapchains* swapchains = timing->swapchains;
    if (swapchains->api->vkGetCalibratedTimestampsKHR(swapchains->device, 2, infos, stamps,
                                                      &deviation) != VK_SUCCESS)
    {
        return false;
    }
    *calibration = (Calibration){
        .read = true,
        .domain = domain,
        .domainId = domainId,
        .stamp = stamps[0],
        .hostNs = Nanoseconds(timing, stamps[1]),
    };
    return true;
}

// A reported time in the host's nanoseconds: false where its domain is
// neither the host's clock nor a swapchain's own, or calibrating fails.
MRHI_NODISCARD static bool HostTime(const mrhiVulkanTiming* timing, const mrhiVulkanSwapchain* slot,
                                    const VkPastPresentationTimingEXT* report, uint64_t time,
                                    Calibration* calibration, uint64_t* nsOut)
{
    VkTimeDomainKHR domain = report->timeDomain;
    if (domain == mrhiVulkanHostDomain())
    {
        *nsOut = Nanoseconds(timing, time);
        return true;
    }
    if (domain != VK_TIME_DOMAIN_PRESENT_STAGE_LOCAL_EXT &&
        domain != VK_TIME_DOMAIN_SWAPCHAIN_LOCAL_EXT)
    {
        return false;
    }
    bool current = calibration->read && calibration->domain == domain &&
                   calibration->domainId == report->timeDomainId;
    if (!current && !Calibrate(timing, slot, domain, report->timeDomainId, calibration))
    {
        return false;
    }
    // The swapchain's clock counts nanoseconds too.
    *nsOut = calibration->hostNs + (time - calibration->stamp);
    return true;
}

// The swapchain's refresh period where it is fixed, else 0.
static uint64_t Refresh(const mrhiVulkanTiming* timing, const mrhiVulkanSwapchain* slot)
{
    VkSwapchainTimingPropertiesEXT properties = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_TIMING_PROPERTIES_EXT};
    uint64_t counter = 0;
    const mrhiVulkanSwapchains* swapchains = timing->swapchains;
    VkResult read = swapchains->api->vkGetSwapchainTimingPropertiesEXT(
        swapchains->device, slot->swapchain, &properties, &counter);
    bool fixed = read == VK_SUCCESS && properties.refreshInterval == properties.refreshDuration;
    return fixed ? properties.refreshDuration : 0;
}

// Answers the timed present a complete report names, if one is owed: the
// time of the stage it asked for, 0 for an image replaced first.
static void Report(mrhiVulkanTiming* timing, uint64_t handle, const mrhiVulkanSwapchain* slot,
                   const VkPastPresentationTimingEXT* report, Calibration* calibration)
{
    mrhiVulkanTimed* timed = nullptr;
    for (uint32_t i = 0; i < timing->count && timed == nullptr; ++i)
    {
        mrhiVulkanTimed* candidate = &timing->timed[i];
        bool named = candidate->swapchain == handle && candidate->presentId == report->presentId;
        timed = named && !candidate->ended && !candidate->reported ? candidate : nullptr;
    }
    if (timed == nullptr || !report->reportComplete)
    {
        return;
    }
    uint64_t time = 0;
    for (uint32_t s = 0; s < report->presentStageCount; ++s)
    {
        time =
            report->pPresentStages[s].stage == slot->stage ? report->pPresentStages[s].time : time;
    }
    uint64_t ns = 0;
    timed->reported = true;
    if (time == 0)
    {
        timed->time = (mrhiPresentTime){.outcome = mrhi_presentSkipped};
    }
    else if (HostTime(timing, slot, report, time, calibration, &ns))
    {
        timed->time = (mrhiPresentTime){
            .outcome = mrhi_presentShown,
            .shownNs = ns,
            .refreshNs = Refresh(timing, slot),
        };
    }
}

// Reads a timed swapchain's queue of reports.
static void Read(mrhiVulkanTiming* timing, uint64_t handle, mrhiVulkanSwapchain* slot)
{
    const mrhiVulkanSwapchains* swapchains = timing->swapchains;
    VkPresentStageTimeEXT stages[MRHI_VULKAN_REPORTS][MRHI_VULKAN_STAGES];
    VkPastPresentationTimingEXT reports[MRHI_VULKAN_REPORTS];
    Calibration calibration = {0};
    VkResult read = VK_INCOMPLETE;
    for (uint32_t round = 0; round < MRHI_VULKAN_ROUNDS && read == VK_INCOMPLETE; ++round)
    {
        for (uint32_t i = 0; i < MRHI_VULKAN_REPORTS; ++i)
        {
            reports[i] = (VkPastPresentationTimingEXT){
                .sType = VK_STRUCTURE_TYPE_PAST_PRESENTATION_TIMING_EXT,
                .presentStageCount = MRHI_VULKAN_STAGES,
                .pPresentStages = stages[i],
            };
        }
        VkPastPresentationTimingPropertiesEXT properties = {
            .sType = VK_STRUCTURE_TYPE_PAST_PRESENTATION_TIMING_PROPERTIES_EXT,
            .presentationTimingCount = MRHI_VULKAN_REPORTS,
            .pPresentationTimings = reports,
        };
        const VkPastPresentationTimingInfoEXT info = {
            .sType = VK_STRUCTURE_TYPE_PAST_PRESENTATION_TIMING_INFO_EXT,
            .swapchain = slot->swapchain,
        };
        read =
            swapchains->api->vkGetPastPresentationTimingEXT(swapchains->device, &info, &properties);
        uint32_t count =
            read == VK_SUCCESS || read == VK_INCOMPLETE ? properties.presentationTimingCount : 0;
        count = count < MRHI_VULKAN_REPORTS ? count : MRHI_VULKAN_REPORTS;
        for (uint32_t i = 0; i < count; ++i)
        {
            Report(timing, handle, slot, &reports[i], &calibration);
        }
        // Each report read leaves the queue.
        slot->pending -= count < slot->pending ? count : slot->pending;
    }
}

size_t mrhiVulkanAnswerTimed(mrhiVulkanTiming* timing, uint64_t finished,
                             mrhiDriverPresentTime* times, size_t capacity)
{
    if (timing->limit == 0)
    {
        return 0;
    }
    uint64_t now = Now(timing);
    for (uint32_t i = 0; i < timing->count; ++i)
    {
        mrhiVulkanTimed* timed = &timing->timed[i];
        timed->finishedNs =
            timed->serial <= finished && timed->finishedNs == 0 ? now : timed->finishedNs;
    }
    const mrhiVulkanSwapchains* swapchains = timing->swapchains;
    for (uint32_t i = 0; i < swapchains->capacity; ++i)
    {
        mrhiVulkanSwapchain* slot = &swapchains->slots[i];
        if (slot->swapchain != VK_NULL_HANDLE && slot->timed)
        {
            Read(timing, (uint64_t)slot->generation << 32 | (uint64_t)(i + 1), slot);
        }
    }
    size_t moved = 0;
    uint32_t i = 0;
    while (i < timing->count && moved < capacity)
    {
        const mrhiVulkanTimed* timed = &timing->timed[i];
        bool due = timed->serial <= finished && (timed->reported || timed->ended ||
                                                 now - timed->finishedNs >= MRHI_VULKAN_GIVE_UP_NS);
        if (!due)
        {
            ++i;
            continue;
        }
        mrhiPresentTime time = {.outcome = mrhi_presentUnknown};
        times[moved++] = (mrhiDriverPresentTime){
            .tag = timed->tag,
            .resource = timed->resource,
            .time = timed->reported ? timed->time : time,
        };
        timing->timed[i] = timing->timed[--timing->count];
    }
    return moved;
}
