/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include "thor_vulkan_checkpoint.h"

#include <string.h>

#define THOR_VK_IMAGES_MAX 256
#define THOR_VK_MIPS_MAX 15
static const unsigned char checkpoint_magic[8] = {'T','H','O','R','V','K','I','1'};
_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "Thor Vulkan checkpoint is little-endian");

#define THOR_VK_FUNCTIONS(F) \
    F(CreateBuffer) F(DestroyBuffer) F(GetBufferMemoryRequirements) F(AllocateMemory) \
    F(FreeMemory) F(BindBufferMemory) F(MapMemory) F(UnmapMemory) \
    F(FlushMappedMemoryRanges) F(InvalidateMappedMemoryRanges) \
    F(CreateCommandPool) F(DestroyCommandPool) F(AllocateCommandBuffers) \
    F(BeginCommandBuffer) F(EndCommandBuffer) F(CmdPipelineBarrier) \
    F(CmdCopyImageToBuffer) F(CmdCopyBufferToImage) F(CmdCopyBuffer) \
    F(CreateFence) F(DestroyFence) F(QueueSubmit) F(WaitForFences) F(QueueWaitIdle)

typedef struct {
#define FIELD(name) PFN_vk##name name;
    THOR_VK_FUNCTIONS(FIELD)
#undef FIELD
} VulkanDispatch;

typedef struct {
    VkBuffer buffer;
    VkDeviceMemory memory;
    VkCommandPool pool;
    VkFence fence;
    void *map;
    int coherent;
    int in_flight;
} Staging;

static int load_dispatch(const ThorVulkanContext *ctx, VulkanDispatch *vk) {
    if (!ctx || !ctx->device || !ctx->queue || !ctx->load ||
        ctx->memory.memoryTypeCount > VK_MAX_MEMORY_TYPES) return -1;
#define LOAD(name) vk->name = (PFN_vk##name)ctx->load(ctx->device, "vk" #name); if (!vk->name) return -1;
    THOR_VK_FUNCTIONS(LOAD)
#undef LOAD
    return 0;
}
#undef THOR_VK_FUNCTIONS

static uint32_t mip_dimension(uint32_t dimension, uint32_t level) {
    const uint32_t scaled = dimension >> level;
    return scaled ? scaled : 1;
}

static uint64_t subresource_size(const ThorVulkanImage *image, uint32_t level) {
    return (uint64_t)mip_dimension(image->extent.width, level) *
           mip_dimension(image->extent.height, level) * image->layers * 4;
}

static int layout_supported(VkImageLayout layout) {
    switch (layout) {
    case VK_IMAGE_LAYOUT_GENERAL:
    case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
    case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
        return 1;
    default:
        return 0;
    }
}

static int payload_size(const ThorVulkanImage *images, size_t count, uint64_t budget, uint64_t *size) {
    if (!images || !count || count > THOR_VK_IMAGES_MAX) return -1;
    const uint64_t overhead = sizeof(checkpoint_magic) + (3 + 6 * count) * sizeof(uint64_t);
    if (budget < overhead) return -1;
    budget -= overhead;
    *size = 0;
    for (size_t i = 0; i < count; ++i) {
        const ThorVulkanImage *image = &images[i];
        const uint32_t w = image->extent.width, h = image->extent.height;
        if (!image->id || !image->image || (i && images[i - 1].id >= image->id) ||
            (image->format != VK_FORMAT_R8G8B8A8_UNORM && image->format != VK_FORMAT_R8G8B8A8_UINT) ||
            !w || w > 16384 || !h || h > 16384 || !image->layers || image->layers > 2048 ||
            !image->levels || image->levels > THOR_VK_MIPS_MAX ||
            !((w > h ? w : h) >> (image->levels - 1)) || !layout_supported(image->layout)) return -1;
        for (size_t j = 0; j < i; ++j) if (images[j].image == image->image) return -1;
        for (uint32_t level = 0; level < image->levels; ++level) {
            const uint64_t bytes = subresource_size(image, level);
            if (bytes > budget || bytes > SIZE_MAX - *size) return -1;
            budget -= bytes;
            *size += bytes;
        }
    }
    return 0;
}

static void image_record(const ThorVulkanImage *image, uint64_t record[6]) {
    record[0] = image->id;
    record[1] = (uint64_t)image->format;
    record[2] = image->extent.width;
    record[3] = image->extent.height;
    record[4] = image->levels;
    record[5] = image->layers;
}

static int transfer_header(FILE *stream, const ThorVulkanImage *images, size_t count, uint64_t bytes,
                           int restore) {
    unsigned char magic[sizeof(checkpoint_magic)];
    const uint64_t header[2] = {count, bytes};
    uint64_t incoming[2];
    if (restore) {
        if (fread(magic, sizeof(magic), 1, stream) != 1 ||
            memcmp(magic, checkpoint_magic, sizeof(magic)) ||
            fread(incoming, sizeof(incoming), 1, stream) != 1 ||
            memcmp(incoming, header, sizeof(header))) return -1;
    } else if (fwrite(checkpoint_magic, sizeof(checkpoint_magic), 1, stream) != 1 ||
               fwrite(header, sizeof(header), 1, stream) != 1) return -1;
    for (size_t i = 0; i < count; ++i) {
        uint64_t record[6], saved[6];
        image_record(&images[i], record);
        if (restore) {
            if (fread(saved, sizeof(saved), 1, stream) != 1 || memcmp(saved, record, sizeof(record))) return -1;
        } else if (fwrite(record, sizeof(record), 1, stream) != 1) return -1;
    }
    return 0;
}

static uint64_t image_checksum(const void *data, size_t length) {
    const unsigned char *bytes = data;
    uint64_t checksum = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < length; ++i) checksum = (checksum ^ bytes[i]) * UINT64_C(1099511628211);
    return checksum;
}

static int make_staging(const ThorVulkanContext *ctx, const VulkanDispatch *vk, Staging *staging,
                        uint64_t size, int restore) {
    const VkBufferCreateInfo buffer = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size,
        .usage = restore ? VK_BUFFER_USAGE_TRANSFER_SRC_BIT : VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VkBuffer mapped_buffer;
    if (vk->CreateBuffer(ctx->device, &buffer, NULL, &mapped_buffer) != VK_SUCCESS) return -1;
    staging->buffer = mapped_buffer;
    VkMemoryRequirements requirements;
    vk->GetBufferMemoryRequirements(ctx->device, staging->buffer, &requirements);
    uint32_t index = ctx->memory.memoryTypeCount;
    for (uint32_t i = 0; i < ctx->memory.memoryTypeCount; ++i) {
        const VkMemoryPropertyFlags flags = ctx->memory.memoryTypes[i].propertyFlags;
        if (!(requirements.memoryTypeBits & (1u << i)) || !(flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)) continue;
        index = i;
        if (flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) { staging->coherent = 1; break; }
    }
    if (index == ctx->memory.memoryTypeCount) return -1;
    const VkMemoryAllocateInfo allocation = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = requirements.size, .memoryTypeIndex = index,
    };
    VkDeviceMemory memory;
    if (vk->AllocateMemory(ctx->device, &allocation, NULL, &memory) != VK_SUCCESS) return -1;
    staging->memory = memory;
    void *mapping;
    if (vk->BindBufferMemory(ctx->device, staging->buffer, staging->memory, 0) != VK_SUCCESS ||
        vk->MapMemory(ctx->device, staging->memory, 0, VK_WHOLE_SIZE, 0, &mapping) != VK_SUCCESS) return -1;
    staging->map = mapping;
    return 0;
}

static void destroy_staging(const ThorVulkanContext *ctx, const VulkanDispatch *vk, const Staging *staging) {
    // If completion could not be established, let the owning device's
    // teardown reclaim this batch. Its command buffer may still be in use.
    if (staging->in_flight) return;
    if (staging->fence) vk->DestroyFence(ctx->device, staging->fence, NULL);
    if (staging->pool) vk->DestroyCommandPool(ctx->device, staging->pool, NULL);
    if (staging->map) vk->UnmapMemory(ctx->device, staging->memory);
    if (staging->buffer) vk->DestroyBuffer(ctx->device, staging->buffer, NULL);
    if (staging->memory) vk->FreeMemory(ctx->device, staging->memory, NULL);
}

static void transition_image(const VulkanDispatch *vk, VkCommandBuffer command, const ThorVulkanImage *image,
                             VkImageLayout from, VkImageLayout to, VkAccessFlags source_mask,
                             VkAccessFlags target_mask, VkPipelineStageFlags source_stage,
                             VkPipelineStageFlags target_stage) {
    const VkImageMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = source_mask, .dstAccessMask = target_mask, .oldLayout = from, .newLayout = to,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image->image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, image->levels, 0, image->layers},
    };
    vk->CmdPipelineBarrier(command, source_stage, target_stage, 0, 0, NULL, 0, NULL, 1, &barrier);
}

static void record_images(const VulkanDispatch *vk, VkCommandBuffer command, VkBuffer buffer,
                          const ThorVulkanImage *images, size_t count, int restore) {
    VkDeviceSize offset = 0;
    const VkImageLayout transfer = restore ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL
                                           : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    const VkAccessFlags copy_access = restore ? VK_ACCESS_TRANSFER_WRITE_BIT : VK_ACCESS_TRANSFER_READ_BIT;
    const VkAccessFlags accesses = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    for (size_t i = 0; i < count; ++i) {
        const ThorVulkanImage *image = &images[i];
        VkBufferImageCopy regions[THOR_VK_MIPS_MAX];
        for (uint32_t level = 0; level < image->levels; ++level) {
            regions[level] = (VkBufferImageCopy){
                .bufferOffset = offset,
                .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, image->layers},
                .imageExtent = {mip_dimension(image->extent.width, level),
                                mip_dimension(image->extent.height, level), 1},
            };
            offset += subresource_size(image, level);
        }
        transition_image(vk, command, image, restore ? VK_IMAGE_LAYOUT_UNDEFINED : image->layout, transfer,
                         restore ? 0 : accesses, copy_access,
                         restore ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT);
        if (restore) vk->CmdCopyBufferToImage(command, buffer, image->image, transfer, image->levels, regions);
        else vk->CmdCopyImageToBuffer(command, image->image, transfer, buffer, image->levels, regions);
        transition_image(vk, command, image, transfer, image->layout, copy_access, accesses,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    }
}

static void record_host_read(const VulkanDispatch *vk, VkCommandBuffer command, VkBuffer buffer) {
    const VkBufferMemoryBarrier host = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .buffer = buffer, .size = VK_WHOLE_SIZE,
    };
    vk->CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                           0, 0, NULL, 1, &host, 0, NULL);
}

static int begin_transfer(const ThorVulkanContext *ctx, const VulkanDispatch *vk, Staging *staging,
                          VkCommandBuffer *command) {
    const VkCommandPoolCreateInfo pool = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
        .queueFamilyIndex = ctx->queue_family,
    };
    const VkFenceCreateInfo fence = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkCommandPool command_pool;
    if (vk->CreateCommandPool(ctx->device, &pool, NULL, &command_pool) != VK_SUCCESS) return -1;
    staging->pool = command_pool;
    VkFence signal;
    if (vk->CreateFence(ctx->device, &fence, NULL, &signal) != VK_SUCCESS) return -1;
    staging->fence = signal;
    const VkCommandBufferAllocateInfo allocate = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = staging->pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1,
    };
    const VkCommandBufferBeginInfo begin = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    if (vk->AllocateCommandBuffers(ctx->device, &allocate, command) != VK_SUCCESS ||
        vk->BeginCommandBuffer(*command, &begin) != VK_SUCCESS) return -1;
    return 0;
}

static int submit_transfer(const ThorVulkanContext *ctx, const VulkanDispatch *vk, Staging *staging,
                           VkCommandBuffer command) {
    if (vk->EndCommandBuffer(command) != VK_SUCCESS) return -1;
    const VkSubmitInfo submit = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command,
    };
    if (vk->QueueSubmit(ctx->queue, 1, &submit, staging->fence) != VK_SUCCESS) return -2;
    const VkResult result = vk->WaitForFences(ctx->device, 1, &staging->fence, VK_TRUE, UINT64_MAX);
    if (result == VK_SUCCESS) return 0;
    if (result != VK_ERROR_DEVICE_LOST) {
        const VkResult idle = vk->QueueWaitIdle(ctx->queue);
        staging->in_flight = idle != VK_SUCCESS && idle != VK_ERROR_DEVICE_LOST;
    }
    return -2;
}

static int invalidate_staging(const ThorVulkanContext *ctx, const VulkanDispatch *vk, const Staging *staging) {
    if (staging->coherent) return 0;
    const VkMappedMemoryRange range = {
        .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, .memory = staging->memory, .size = VK_WHOLE_SIZE,
    };
    return vk->InvalidateMappedMemoryRanges(ctx->device, 1, &range) == VK_SUCCESS ? 0 : -1;
}

static int checkpoint_transfer(const ThorVulkanContext *ctx, const ThorVulkanImage *images,
                               size_t count, FILE *stream, uint64_t budget, int restore) {
    uint64_t bytes;
    VulkanDispatch vk;
    if (!stream || payload_size(images, count, budget, &bytes) || load_dispatch(ctx, &vk)) return -1;
    if (restore && transfer_header(stream, images, count, bytes, 1)) return -1;
    int result = -1;
    Staging staging = {0};
    if (make_staging(ctx, &vk, &staging, bytes, restore)) goto done;

    const VkMappedMemoryRange range = {
        .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, .memory = staging.memory, .size = VK_WHOLE_SIZE,
    };
    uint64_t checksum;
    if (restore) {
        unsigned char trailing[2];
        if (fread(staging.map, (size_t)bytes, 1, stream) != 1 ||
            fread(&checksum, sizeof(checksum), 1, stream) != 1 ||
            fread(trailing, 1, sizeof(trailing), stream) != 0 || ferror(stream) ||
            checksum != image_checksum(staging.map, (size_t)bytes) ||
            (!staging.coherent && vk.FlushMappedMemoryRanges(ctx->device, 1, &range) != VK_SUCCESS))
            goto done;
    }
    VkCommandBuffer command;
    if (begin_transfer(ctx, &vk, &staging, &command)) goto done;
    record_images(&vk, command, staging.buffer, images, count, restore);
    if (!restore) record_host_read(&vk, command, staging.buffer);
    if (submit_transfer(ctx, &vk, &staging, command)) goto done;
    if (!restore) {
        if (invalidate_staging(ctx, &vk, &staging)) goto done;
        checksum = image_checksum(staging.map, (size_t)bytes);
        if (transfer_header(stream, images, count, bytes, 0) ||
            fwrite(staging.map, (size_t)bytes, 1, stream) != 1 ||
            fwrite(&checksum, sizeof(checksum), 1, stream) != 1 || fflush(stream)) goto done;
    }
    result = 0;
done:
    destroy_staging(ctx, &vk, &staging);
    return result;
}

int thor_vulkan_checkpoint_write(const ThorVulkanContext *context, const ThorVulkanImage *images,
                                 size_t count, FILE *output, uint64_t budget) {
    return checkpoint_transfer(context, images, count, output, budget, 0);
}

int thor_vulkan_checkpoint_restore(const ThorVulkanContext *context, const ThorVulkanImage *images,
                                   size_t count, FILE *input, uint64_t budget) {
    return checkpoint_transfer(context, images, count, input, budget, 1);
}

int thor_vulkan_checkpoint_collect_buffers(const ThorVulkanContext *ctx,
                                           const ThorVulkanBufferRange *ranges, size_t count,
                                           uint64_t budget,
                                           int (*publish)(void *, const void *, size_t), void *opaque) {
    VulkanDispatch vk;
    if (!ranges || !count || count > THOR_VK_BUFFER_RANGES_MAX || !publish ||
        load_dispatch(ctx, &vk)) return -1;
    uint64_t bytes = 0;
    for (size_t i = 0; i < count; ++i) {
        const ThorVulkanBufferRange *range = &ranges[i];
        if (!range->buffer || !range->size || range->offset > range->buffer_size ||
            range->size > range->buffer_size - range->offset ||
            ((range->offset | range->size) & 3) ||
            range->size > budget - bytes || range->size > SIZE_MAX - bytes) return -1;
        bytes += range->size;
    }

    int result = -1;
    Staging staging = {0};
    VkCommandBuffer command;
    if (make_staging(ctx, &vk, &staging, bytes, 0) ||
        begin_transfer(ctx, &vk, &staging, &command)) goto done;
    const VkMemoryBarrier ready = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
    };
    vk.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                          0, 1, &ready, 0, NULL, 0, NULL);
    VkDeviceSize at = 0;
    for (size_t i = 0; i < count; ++i) {
        const VkBufferCopy copy = {.srcOffset = ranges[i].offset, .dstOffset = at, .size = ranges[i].size};
        vk.CmdCopyBuffer(command, ranges[i].buffer, staging.buffer, 1, &copy);
        at += ranges[i].size;
    }
    record_host_read(&vk, command, staging.buffer);
    const int transfer = submit_transfer(ctx, &vk, &staging, command);
    if (transfer) {
        result = transfer;
        goto done;
    }
    if (invalidate_staging(ctx, &vk, &staging)) goto done;
    result = publish(opaque, staging.map, (size_t)bytes);
done:
    destroy_staging(ctx, &vk, &staging);
    return result;
}
