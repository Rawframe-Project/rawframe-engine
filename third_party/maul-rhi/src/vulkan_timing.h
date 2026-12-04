// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The Vulkan driver's present times, through VK_EXT_present_timing with
// VK_KHR_present_id2 and VK_KHR_calibrated_timestamps. An adapter grants
// present timing where it offers the three with their features and can
// calibrate against the host's clock. Each timed image's present id is
// kept from its frame's submission; once the frame has finished, each
// timed swapchain's queue of past presents is read, and a complete
// report answers the present it names: shown at the time of the stage
// asked, moved into the host's clock, or skipped when that time is 0.
// One not reported a second after its frame was seen finished is
// unknown. Included by the driver's files only.

#ifndef MAUL_RHI_SRC_VULKAN_TIMING_H
#define MAUL_RHI_SRC_VULKAN_TIMING_H

#include "allocator.h"
#include "driver.h"
#include "vulkan_api.h"
#include "vulkan_swapchain.h"

// The device extensions present timing needs, which a device granted it
// enables.
#define MRHI_VULKAN_TIMING_EXTENSIONS 3
extern const char* const mrhiVulkanTimingExtensions[MRHI_VULKAN_TIMING_EXTENSIONS];

// Whether a physical device grants present timing: the instance reads
// surfaces' capabilities 2, the device offers the swapchain and the
// three extensions with the presentTiming and presentId2 features, and
// it calibrates against the host's clock.
MRHI_NODISCARD bool mrhiVulkanCanTime(const mrhiVulkan* vulkan, const mrhiAllocator* allocator,
                                      VkPhysicalDevice device);

// A timed present: its frame's tag, and its serial, which must have
// finished before it is answered, and when that was first seen, in the
// host's nanoseconds (0 until then); the image's slot in the frame plus
// one; its swapchain and present id; whether it ended unreported, as
// when its swapchain was configured again; and its time once reported.
typedef struct mrhiVulkanTimed
{
    uint64_t tag;
    uint64_t serial;
    uint64_t finishedNs;
    uint32_t resource;
    uint64_t swapchain;
    uint64_t presentId;
    bool ended;
    bool reported;
    mrhiPresentTime time;
} mrhiVulkanTimed;

// A device's timed presents, at most limit, the presentTimings budget of
// a device granted present_timing (0 otherwise); its swapchains; and the
// host clock's ticks a second (1e9 off Windows).
typedef struct mrhiVulkanTiming
{
    const mrhiVulkanSwapchains* swapchains;
    mrhiVulkanTimed* timed;
    uint32_t count;
    uint32_t limit;
    uint64_t frequency;
} mrhiVulkanTiming;

// Sets up a device's timing over its table, of limit records.
void mrhiVulkanLayTiming(mrhiVulkanTiming* timing, mrhiVulkanTimed* table, uint32_t limit,
                         const mrhiVulkanSwapchains* swapchains);

// Keeps the present ids of a frame's timed images, just presented, as
// the serial'th frame submitted.
void mrhiVulkanKeepTimed(mrhiVulkanTiming* timing, const mrhiDriverFrame* frame, uint64_t tag,
                         uint64_t serial);

// A swapchain ends: its timed presents are unknown.
void mrhiVulkanEndTiming(mrhiVulkanTiming* timing, uint64_t swapchain);

// Moves up to capacity answers for timed presents of the frames finished
// so far into times, and returns how many it moved.
size_t mrhiVulkanAnswerTimed(mrhiVulkanTiming* timing, uint64_t finished,
                             mrhiDriverPresentTime* times, size_t capacity);

#endif // MAUL_RHI_SRC_VULKAN_TIMING_H
