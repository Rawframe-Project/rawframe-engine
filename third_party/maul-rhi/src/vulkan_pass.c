// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Passes on Vulkan (vulkan_pass.h): dynamic rendering over views of
// the pass's targets made for the frame, with the core's derived loads
// and stores; binding tables written into descriptor sets of the
// pipeline's layouts, from pools each frame slot grows as it needs and
// resets when it is reused; and the viewport flipped to +Y up.

#include "vulkan_pass.h"

#include "capabilities_core.h"
#include "invariant.h"
#include "vulkan_adapter.h"
#include "vulkan_refusal.h"

#include <string.h>

// The contract's load and store operations are Vulkan's.
static_assert((int)mrhi_loadKeep == (int)VK_ATTACHMENT_LOAD_OP_LOAD &&
                  (int)mrhi_loadClear == (int)VK_ATTACHMENT_LOAD_OP_CLEAR &&
                  (int)mrhi_loadDiscard == (int)VK_ATTACHMENT_LOAD_OP_DONT_CARE &&
                  (int)mrhi_storeKeep == (int)VK_ATTACHMENT_STORE_OP_STORE &&
                  (int)mrhi_storeDiscard == (int)VK_ATTACHMENT_STORE_OP_DONT_CARE,
              "the same operations");

static const mrhiDriverResource* Find(const mrhiDriverFrame* frame, uint32_t index1)
{
    MRHI_ASSERT(index1 != 0 && index1 <= frame->resourceCount);
    return &frame->resources[index1 - 1];
}

mrhiVulkanFrameTexture mrhiVulkanFrameImage(const mrhiVulkanRecording* recording, uint32_t index1)
{
    const mrhiDriverResource* resource = Find(recording->frame, index1);
    mrhiVulkanFrameTexture texture = {
        .def = resource->texture,
        .usage = mrhiVulkanImageUsage(resource->texture->usage, resource->texture->format),
        .lasting = true,
    };
    if (resource->kind == mrhiDriverDeviceTexture)
    {
        const mrhiVulkanTexture* object =
            &recording->frames->objects->textures[resource->handle - 1];
        texture.image = object->image;
        texture.number = object->number;
        texture.usage = object->usage;
        texture.lasting = !object->adopted || !object->ended;
    }
    else if (resource->kind == mrhiDriverSurfaceImage)
    {
        const mrhiVulkanViewed acquired = mrhiVulkanSwapchainImage(
            recording->frames->swapchains, resource->handle, resource->image);
        texture.image = acquired.image;
        texture.number = acquired.number;
    }
    else
    {
        const mrhiVulkanTransient* transient = &recording->slot->transients.used[index1 - 1];
        texture.image = transient->image;
        texture.number = transient->number;
        texture.usage = mrhiVulkanImageUsage(resource->usage, resource->texture->format);
    }
    return texture;
}

VkBuffer mrhiVulkanFrameBuffer(const mrhiVulkanRecording* recording, uint32_t index1)
{
    const mrhiDriverResource* resource = Find(recording->frame, index1);
    return resource->kind == mrhiDriverDeviceBuffer
               ? recording->frames->objects->buffers[resource->handle - 1].buffer
               : recording->slot->transients.used[index1 - 1].buffer;
}

VkImageAspectFlags mrhiVulkanAspect(mrhiTextureAspect aspect, mrhiFormat format)
{
    if (aspect == mrhi_aspectDepthOnly)
    {
        return VK_IMAGE_ASPECT_DEPTH_BIT;
    }
    if (aspect == mrhi_aspectStencilOnly)
    {
        return VK_IMAGE_ASPECT_STENCIL_BIT;
    }
    VkImageAspectFlags flags = 0;
    flags |= mrhiFormatHasDepth(format) ? VK_IMAGE_ASPECT_DEPTH_BIT : 0;
    flags |= mrhiFormatHasStencil(format) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0;
    return flags != 0 ? flags : VK_IMAGE_ASPECT_COLOR_BIT;
}

// A view for the frame, kept or new; VK_NULL_HANDLE, with the recording
// failed, when the device refuses.
static VkImageView TakeView(mrhiVulkanRecording* recording, const mrhiVulkanFrameTexture* texture,
                            const mrhiVulkanViewShape* shape)
{
    mrhiVulkanSlot* slot = recording->slot;
    VkImageView view = VK_NULL_HANDLE;
    bool kept = texture->lasting;
    const mrhiVulkanViewed viewed = {texture->image, texture->number};
    VkResult result = mrhiVulkanTakeView(recording->frames->views, &viewed, shape,
                                         recording->frames->submitted + 1, &view, &kept);
    if (result != VK_SUCCESS)
    {
        recording->status = mrhiVulkanStatus(result);
        recording->budget = mrhi_diagnosticSubmitMemory;
        return VK_NULL_HANDLE;
    }
    if (!kept)
    {
        MRHI_ASSERT(slot->viewCount < recording->frames->viewLimit);
        slot->views[slot->viewCount++] = view;
    }
    return view;
}

// A view of one mip and layer (a 3D texture's depth slice) of a target;
// in a multiview pass, of a layer per view from it. A view of a target
// in a format, mrhi_formatNone for the texture's.
static VkImageView TargetView(mrhiVulkanRecording* recording, uint32_t index1, uint32_t mip,
                              uint32_t layer, VkImageUsageFlags use, mrhiFormat format)
{
    mrhiVulkanFrameTexture texture = mrhiVulkanFrameImage(recording, index1);
    uint32_t views = recording->pass->viewCount;
    mrhiFormat viewed = format != mrhi_formatNone ? format : texture.def->format;
    const mrhiVulkanViewShape shape = {
        .type = views > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D,
        .format = viewed,
        .aspects = mrhiVulkanAspect(mrhi_aspectAll, viewed),
        .mip = mip,
        .mips = 1,
        .layer = layer,
        .layers = views,
        .usage = use,
    };
    return TakeView(recording, &texture, &shape);
}

static VkClearColorValue ClearOf(const mrhiColor* clear, mrhiFormat format)
{
    VkClearColorValue value;
    switch (mrhiGetFormatTarget(format).scalar)
    {
    case mrhi_scalarSint32:
        value.int32[0] = (int32_t)clear->red;
        value.int32[1] = (int32_t)clear->green;
        value.int32[2] = (int32_t)clear->blue;
        value.int32[3] = (int32_t)clear->alpha;
        break;
    case mrhi_scalarUint32:
        value.uint32[0] = (uint32_t)clear->red;
        value.uint32[1] = (uint32_t)clear->green;
        value.uint32[2] = (uint32_t)clear->blue;
        value.uint32[3] = (uint32_t)clear->alpha;
        break;
    default:
        value.float32[0] = clear->red;
        value.float32[1] = clear->green;
        value.float32[2] = clear->blue;
        value.float32[3] = clear->alpha;
        break;
    }
    return value;
}

static VkRenderingAttachmentInfo ColorOf(mrhiVulkanRecording* recording, uint32_t i)
{
    const mrhiDriverPass* pass = recording->pass;
    const mrhiColorTarget* target = &pass->colorTargets[i];
    VkRenderingAttachmentInfo color = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    if (target->resource.index1 == 0)
    {
        return color;
    }
    mrhiFormat format = mrhiVulkanFrameImage(recording, target->resource.index1).def->format;
    color.imageView = TargetView(recording, target->resource.index1, target->mip, target->layer,
                                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, target->viewFormat);
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = (VkAttachmentLoadOp)target->load;
    color.storeOp = (VkAttachmentStoreOp)pass->colorStores[i];
    color.clearValue.color = ClearOf(&target->clear, format);
    if (target->resolve.index1 != 0)
    {
        color.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
        color.resolveImageView =
            TargetView(recording, target->resolve.index1, target->resolveMip, target->resolveLayer,
                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, target->viewFormat);
        color.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }
    return color;
}

void mrhiVulkanSetViewport(const mrhiVulkanRecording* recording, float x, float y, float width,
                           float height, float minDepth, float maxDepth)
{
    const VkViewport viewport = {
        .x = x,
        .y = y + height,
        .width = width,
        .height = -height,
        .minDepth = minDepth,
        .maxDepth = maxDepth,
    };
    recording->frames->api->vkCmdSetViewport(recording->slot->commands, 0, 1, &viewport);
}

// The depth and stencil attachments of a pass's depth target.
static void DepthOf(mrhiVulkanRecording* recording, VkRenderingAttachmentInfo* depthOut,
                    VkRenderingAttachmentInfo* stencilOut, bool* hasDepth, bool* hasStencil)
{
    const mrhiDriverPass* pass = recording->pass;
    const mrhiDepthTarget* target = &pass->depthTarget;
    mrhiFormat format = mrhiVulkanFrameImage(recording, target->resource.index1).def->format;
    VkImageView view = TargetView(recording, target->resource.index1, target->mip, target->layer,
                                  VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, mrhi_formatNone);
    VkImageLayout layout = target->readOnly ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                            : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    *depthOut = (VkRenderingAttachmentInfo){
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = view,
        .imageLayout = layout,
        .loadOp = (VkAttachmentLoadOp)target->depthLoad,
        .storeOp = (VkAttachmentStoreOp)pass->depthStore,
        .clearValue.depthStencil = {.depth = target->clearDepth},
    };
    *stencilOut = *depthOut;
    stencilOut->loadOp = (VkAttachmentLoadOp)target->stencilLoad;
    stencilOut->storeOp = (VkAttachmentStoreOp)pass->stencilStore;
    stencilOut->clearValue.depthStencil =
        (VkClearDepthStencilValue){.stencil = target->clearStencil};
    // Storing and discarding are both writes, which what the pass and the
    // next ones only read would have to wait for.
    if (target->readOnly)
    {
        depthOut->storeOp = VK_ATTACHMENT_STORE_OP_NONE;
        stencilOut->storeOp = VK_ATTACHMENT_STORE_OP_NONE;
    }
    *hasDepth = mrhiFormatHasDepth(format);
    *hasStencil = mrhiFormatHasStencil(format);
}

VkPipelineStageFlags2 mrhiVulkanResolveStages(const mrhiVulkanRecording* recording)
{
    bool amd = recording->frames->pipelines->properties.vendorID == MRHI_VENDOR_AMD;
    return VK_PIPELINE_STAGE_2_COPY_BIT | (amd ? VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT : 0);
}

void mrhiVulkanOrderWrite(mrhiVulkanRecording* recording, const mrhiVulkanWrite* write)
{
    if (!mrhiVulkanAddWrite(&recording->writes, write))
    {
        return;
    }
    const VkPipelineStageFlags2 stages =
        VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT |
        ((recording->pass->commandTypes & MRHI_COMMAND_BIT(mrhiCommandResolveQueries)) != 0
             ? mrhiVulkanResolveStages(recording)
             : 0);
    const VkMemoryBarrier2 barrier = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask = stages,
        .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
        .dstStageMask = stages,
        .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
    };
    const VkDependencyInfo dependency = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .memoryBarrierCount = 1,
        .pMemoryBarriers = &barrier,
    };
    recording->frames->api->vkCmdPipelineBarrier2(recording->slot->commands, &dependency);
}

void mrhiVulkanOrderBytes(mrhiVulkanRecording* recording, uint32_t object, uint64_t offset,
                          uint64_t bytes)
{
    mrhiVulkanOrderWrite(
        recording,
        &(mrhiVulkanWrite){.object = object, .from = {offset}, .to = {offset + bytes, 1, 1, 1}});
}

MRHI_NODISCARD static bool HasTargets(const mrhiDriverPass* pass)
{
    return pass->colorTargetCount > 0 || pass->depthTarget.resource.index1 != 0;
}

void mrhiVulkanBeginPass(mrhiVulkanRecording* recording)
{
    const mrhiDriverPass* pass = recording->pass;
    recording->pipeline = nullptr;
    memset(recording->root, 0, sizeof(recording->root));
    recording->tablesBound = 0;
    recording->dispatched = false;
    recording->writes.count = 0;
    if (!HasTargets(pass))
    {
        return;
    }
    VkRenderingAttachmentInfo colors[MRHI_MAX_COLOR_TARGETS];
    for (uint32_t i = 0; i < pass->colorTargetCount; ++i)
    {
        colors[i] = ColorOf(recording, i);
    }
    VkRenderingAttachmentInfo depth = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    VkRenderingAttachmentInfo stencil = depth;
    bool hasDepth = false;
    bool hasStencil = false;
    if (pass->depthTarget.resource.index1 != 0)
    {
        DepthOf(recording, &depth, &stencil, &hasDepth, &hasStencil);
    }
    const VkRenderingInfo info = {
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea = {.extent = {pass->width, pass->height}},
        .layerCount = 1,
        // A view per layer from the targets'; Vulkan ignores the layer
        // count then.
        .viewMask = pass->viewCount > 1 ? (1u << pass->viewCount) - 1 : 0,
        .colorAttachmentCount = pass->colorTargetCount,
        .pColorAttachments = colors,
        .pDepthAttachment = hasDepth ? &depth : nullptr,
        .pStencilAttachment = hasStencil ? &stencil : nullptr,
    };
    VkCommandBuffer commands = recording->slot->commands;
    const mrhiVulkanDevice* api = recording->frames->api;
    api->vkCmdBeginRendering(commands, &info);
    mrhiVulkanSetViewport(recording, 0.0f, 0.0f, (float)pass->width, (float)pass->height, 0.0f,
                          1.0f);
    const VkRect2D scissor = {.extent = {pass->width, pass->height}};
    api->vkCmdSetScissor(commands, 0, 1, &scissor);
    const float constants[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    api->vkCmdSetBlendConstants(commands, constants);
    api->vkCmdSetStencilReference(commands, VK_STENCIL_FACE_FRONT_AND_BACK, 0);
}

void mrhiVulkanEndPass(mrhiVulkanRecording* recording)
{
    if (HasTargets(recording->pass))
    {
        recording->frames->api->vkCmdEndRendering(recording->slot->commands);
    }
}

// Makes the slot's next descriptor pool.
static VkResult AddPool(mrhiVulkanRecording* recording)
{
    mrhiVulkanSlot* slot = recording->slot;
    if (slot->poolCount == MRHI_VULKAN_POOLS)
    {
        return VK_ERROR_OUT_OF_POOL_MEMORY;
    }
    static const VkDescriptorPoolSize sizes[] = {
        {VK_DESCRIPTOR_TYPE_SAMPLER, MRHI_VULKAN_POOL_DESCRIPTORS},
        {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, MRHI_VULKAN_POOL_DESCRIPTORS},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, MRHI_VULKAN_POOL_DESCRIPTORS},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, MRHI_VULKAN_POOL_DESCRIPTORS},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, MRHI_VULKAN_POOL_DESCRIPTORS},
    };
    const VkDescriptorPoolCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = MRHI_VULKAN_POOL_SETS,
        .poolSizeCount = sizeof(sizes) / sizeof(sizes[0]),
        .pPoolSizes = sizes,
    };
    VkResult result = recording->frames->api->vkCreateDescriptorPool(
        recording->frames->device, &info, nullptr, &slot->pools[slot->poolCount]);
    slot->poolCount += result == VK_SUCCESS ? 1 : 0;
    return result;
}

// A new set of a layout from the slot's pools, moving to the next pool
// when one is full.
static VkDescriptorSet TakeSet(mrhiVulkanRecording* recording, VkDescriptorSetLayout layout)
{
    mrhiVulkanSlot* slot = recording->slot;
    for (;;)
    {
        VkResult result = slot->poolInUse < slot->poolCount ? VK_SUCCESS : AddPool(recording);
        VkDescriptorSet set = VK_NULL_HANDLE;
        if (result == VK_SUCCESS)
        {
            const VkDescriptorSetAllocateInfo info = {
                .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                .descriptorPool = slot->pools[slot->poolInUse],
                .descriptorSetCount = 1,
                .pSetLayouts = &layout,
            };
            result = recording->frames->api->vkAllocateDescriptorSets(recording->frames->device,
                                                                      &info, &set);
        }
        if (result == VK_SUCCESS)
        {
            return set;
        }
        bool full = result == VK_ERROR_OUT_OF_POOL_MEMORY || result == VK_ERROR_FRAGMENTED_POOL;
        if (!full || slot->poolInUse == MRHI_VULKAN_POOLS - 1)
        {
            recording->status = full ? mrhi_errorCapacity : mrhiVulkanStatus(result);
            recording->budget =
                full ? mrhi_diagnosticSubmitDescriptors : mrhi_diagnosticSubmitMemory;
            return VK_NULL_HANDLE;
        }
        ++slot->poolInUse;
    }
}

static VkImageViewType ViewTypeOf(mrhiTextureKind kind)
{
    static const VkImageViewType types[] = {
        [mrhi_texture2d] = VK_IMAGE_VIEW_TYPE_2D,
        [mrhi_texture2dArray] = VK_IMAGE_VIEW_TYPE_2D_ARRAY,
        [mrhi_textureCube] = VK_IMAGE_VIEW_TYPE_CUBE,
        [mrhi_textureCubeArray] = VK_IMAGE_VIEW_TYPE_CUBE_ARRAY,
        [mrhi_texture3d] = VK_IMAGE_VIEW_TYPE_3D,
    };
    MRHI_ASSERT(kind <= mrhi_texture3d);
    return types[kind];
}

static VkDescriptorType TypeOf(mrhiBindingKind kind)
{
    static const VkDescriptorType types[] = {
        [mrhi_bindingUniformBuffer] = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        [mrhi_bindingStorageBuffer] = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        [mrhi_bindingReadOnlyStorageBuffer] = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        [mrhi_bindingSampler] = VK_DESCRIPTOR_TYPE_SAMPLER,
        [mrhi_bindingSampledTexture] = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
        [mrhi_bindingStorageTexture] = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
    };
    MRHI_ASSERT(kind != mrhi_bindingNone && kind <= mrhi_bindingStorageTexture);
    return types[kind];
}

// What a binding record's descriptor is written from.
static mrhiVulkanInfo InfoOf(mrhiVulkanRecording* recording, const mrhiCommandBinding* binding)
{
    switch (binding->kind)
    {
    case mrhi_bindingUniformBuffer:
    case mrhi_bindingStorageBuffer:
    case mrhi_bindingReadOnlyStorageBuffer:
        return (mrhiVulkanInfo){
            .buffer = {mrhiVulkanFrameBuffer(recording, binding->object), binding->offset,
                       binding->size},
        };
    case mrhi_bindingSampler:
        return (mrhiVulkanInfo){
            .image = {.sampler = recording->frames->objects->samplers[binding->offset - 1]},
        };
    default:
        break;
    }
    bool storage = binding->kind == mrhi_bindingStorageTexture;
    mrhiVulkanFrameTexture texture = mrhiVulkanFrameImage(recording, binding->object);
    const mrhiVulkanViewShape shape = {
        .type = ViewTypeOf(binding->viewKind),
        .format = binding->viewFormat,
        .aspects = mrhiVulkanAspect(binding->aspect, binding->viewFormat),
        .mip = binding->baseMip,
        .mips = binding->mipCount,
        .layer = (uint32_t)binding->offset,
        .layers = (uint32_t)binding->size,
        .usage = storage ? VK_IMAGE_USAGE_STORAGE_BIT : VK_IMAGE_USAGE_SAMPLED_BIT,
    };
    return (mrhiVulkanInfo){
        .image = {.imageView = TakeView(recording, &texture, &shape),
                  .imageLayout = storage ? VK_IMAGE_LAYOUT_GENERAL
                                         : mrhiVulkanSampledLayout(texture.def->format)},
    };
}

// Whether two pipelines are of one container, whose sets fit both, be it of
// one shader made from it or of two.
MRHI_NODISCARD static bool IsOfContainer(const mrhiVulkanPipeline* a, const mrhiVulkanPipeline* b)
{
    return a == b || memcmp(a->digest, b->digest, MRHI_DIGEST_BYTES) == 0;
}

static void BindSet(mrhiVulkanRecording* recording, uint32_t table, VkDescriptorSet set)
{
    const mrhiVulkanPipeline* pipeline = recording->pipeline;
    recording->frames->api->vkCmdBindDescriptorSets(recording->slot->commands, pipeline->bindPoint,
                                                    pipeline->layout, table, 1, &set, 0, nullptr);
    recording->tables[table] = set;
    recording->tableOwners[table] = pipeline;
    recording->tablesBound |= 1u << table;
}

// Whether a binding's record is the one at its place in the table before.
MRHI_NODISCARD static bool IsSame(const mrhiCommand* record, const mrhiCommand* before)
{
    return memcmp(record, before, sizeof(*record)) == 0;
}

void mrhiVulkanBindTable(mrhiVulkanRecording* recording, const mrhiCommand* command)
{
    const mrhiVulkanPipeline* pipeline = recording->pipeline;
    MRHI_ASSERT(pipeline != nullptr && command->a < pipeline->setCount);
    uint32_t count = (uint32_t)command->b;
    MRHI_ASSERT(count <= MRHI_MAX_TABLE_BINDINGS);
    // A program that draws many objects sets much the same table again, so
    // only what differs from the last one is looked up.
    mrhiVulkanTable* last = &recording->lastTables[command->a];
    const mrhiCommand* before = last->command;
    uint32_t countBefore = before != nullptr ? (uint32_t)before->b : 0;
    last->command = nullptr;
    uint32_t changed = 0;
    for (uint32_t i = 0; i < count; ++i)
    {
        const mrhiCommand* record = &command[1 + i];
        if (i >= countBefore || !IsSame(record, &before[1 + i]))
        {
            mrhiCommandBinding binding;
            memcpy(&binding, record, sizeof(binding));
            last->infos[i] = InfoOf(recording, &binding);
            ++changed;
        }
    }
    VkDescriptorSetLayout layout = pipeline->sets[command->a];
    if (before == nullptr || changed != 0 || count != countBefore || last->layout != layout)
    {
        last->set = TakeSet(recording, layout);
        if (last->set == VK_NULL_HANDLE)
        {
            return;
        }
        VkWriteDescriptorSet writes[MRHI_MAX_TABLE_BINDINGS];
        for (uint32_t i = 0; i < count; ++i)
        {
            mrhiCommandBinding binding;
            memcpy(&binding, &command[1 + i], sizeof(binding));
            writes[i] = (VkWriteDescriptorSet){
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = last->set,
                .dstBinding = binding.slot,
                .descriptorCount = 1,
                .descriptorType = TypeOf(binding.kind),
                .pImageInfo = &last->infos[i].image,
                .pBufferInfo = &last->infos[i].buffer,
            };
        }
        recording->frames->api->vkUpdateDescriptorSets(recording->frames->device, count, writes, 0,
                                                       nullptr);
    }
    last->layout = layout;
    last->command = command;
    BindSet(recording, command->a, last->set);
}

void mrhiVulkanBindPipeline(mrhiVulkanRecording* recording)
{
    const mrhiVulkanPipeline* pipeline = recording->pipeline;
    recording->frames->api->vkCmdBindPipeline(recording->slot->commands, pipeline->bindPoint,
                                              pipeline->pipeline);
    if (pipeline->rootStages != 0)
    {
        recording->frames->api->vkCmdPushConstants(recording->slot->commands, pipeline->layout,
                                                   pipeline->rootStages, 0, pipeline->rootBytes,
                                                   recording->root);
    }
    // The pass's heap, bound again with each pipeline reading heaps,
    // since pipelines of other table layouts disturb it.
    uint64_t heap = recording->pass->heap;
    if (pipeline->heap && heap != 0)
    {
        VkDescriptorSet set = mrhiVulkanHeapSet(recording->frames->heaps, heap);
        recording->frames->api->vkCmdBindDescriptorSets(recording->slot->commands,
                                                        pipeline->bindPoint, pipeline->layout,
                                                        MRHI_VULKAN_TABLES, 1, &set, 0, nullptr);
    }
}

void mrhiVulkanSetPipeline(mrhiVulkanRecording* recording, const mrhiCommand* command)
{
    const mrhiVulkanPipeline* before = recording->pipeline;
    const mrhiVulkanPipeline* pipeline = &recording->frames->pipelines->pipelines[command->b - 1];
    recording->pipeline = pipeline;
    recording->verticesChanged = true;
    mrhiVulkanBindPipeline(recording);
    if (before == nullptr || IsOfContainer(before, pipeline))
    {
        return;
    }
    // A set bound under another layout may have disturbed the tables set for
    // this one, which stay set all the same.
    for (uint32_t t = 0; t < pipeline->setCount; ++t)
    {
        if ((recording->tablesBound & (1u << t)) != 0 &&
            IsOfContainer(recording->tableOwners[t], pipeline))
        {
            BindSet(recording, t, recording->tables[t]);
        }
    }
}
