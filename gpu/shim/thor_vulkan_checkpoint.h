/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef THOR_VULKAN_CHECKPOINT_H
#define THOR_VULKAN_CHECKPOINT_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <vulkan/vulkan.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    VkDevice device;
    VkQueue queue;
    uint32_t queue_family;
    VkPhysicalDeviceMemoryProperties memory;
    PFN_vkGetDeviceProcAddr load;
} ThorVulkanContext;

/* Bind non-aliasing, transfer-capable, single-sample, optimal 2D color images to stable
 * IDs in increasing order. All subresources must have the same layout and
 * queue ownership. Capture expects layout as the current layout. Restore
 * expects freshly bound images in UNDEFINED and applies layout at the end.
 */
typedef struct {
    uint64_t id;
    VkImage image;
    VkFormat format;
    VkExtent2D extent;
    uint32_t levels;
    uint32_t layers;
    VkImageLayout layout;
} ThorVulkanImage;

/* The caller must suspend submissions that touch these images, own the queue
 * for the duration, and drain outstanding use from other queues. Capture
 * preserves the original image layouts. Restore validates all data before
 * submitting anything. On a failed Vulkan operation after submission, the
 * caller must discard the session and tear down its process.
 * This is a private stream. Validate its external compatibility and hash
 * before passing it to the renderer.
 */
int thor_vulkan_checkpoint_write(const ThorVulkanContext *context,
                                 const ThorVulkanImage *images, size_t count,
                                 FILE *output, uint64_t budget);
int thor_vulkan_checkpoint_restore(const ThorVulkanContext *context,
                                   const ThorVulkanImage *images, size_t count,
                                   FILE *input, uint64_t budget);

typedef struct {
    VkBuffer buffer;
    VkDeviceSize buffer_size;
    VkDeviceSize offset;
    VkDeviceSize size;
} ThorVulkanBufferRange;

enum { THOR_VK_BUFFER_RANGES_MAX = 4096 };

/* Read back transfer-source buffers in order from the checkpoint queue.
 * Offsets and lengths are multiples of four. The caller owns the queue and
 * keeps other queues from accessing these buffers for the transfer. The
 * callback sees packed bytes after GPU completion and host cache invalidation
 * and must consume them before returning. Returns -2 if submitting or waiting
 * for the submitted copy fails. Rebuild the renderer session in that case.
 */
int thor_vulkan_checkpoint_collect_buffers(const ThorVulkanContext *context,
                                           const ThorVulkanBufferRange *ranges, size_t count,
                                           uint64_t budget,
                                           int (*publish)(void *, const void *, size_t), void *opaque);

#ifdef __cplusplus
}
#endif
#endif
