/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "runtime.h"
#include "thor_memory_checkpoint.h"
#include "thor_vulkan_checkpoint.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

enum { RESOURCE_COUNT = 2, BUDGET = 64 * 1024 };

#define PAGE UINT64_C(16384)
#define DIRECT UINT64_C(0x1000000000)
#define ALIAS UINT64_C(0x1000010000)
#define FLEX UINT64_C(0x1000020000)
#define FIXED 0x10

typedef int32_t (ABI *AllocateDirect)(int64_t, int64_t, uint64_t, uint64_t, int, int64_t *);
typedef int32_t (ABI *MapDirect)(void **, uint64_t, int, int, int64_t, uint64_t);
typedef int32_t (ABI *MapFlexible)(void **, uint64_t, int, int);

extern void runtime_memory_set_gpu_hooks(void (*map)(uintptr_t, uint64_t),
                                         void (*unmap)(uintptr_t, uint64_t),
                                         void (*invalidate)(uintptr_t, uint64_t));

uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *name) {
    for (size_t i = 0; i < count; ++i) {
        if (!strcmp(table[i].name, name)) return (uintptr_t)table[i].function;
    }
    return 0;
}

int32_t *runtime_errno(void) {
    static int32_t value;
    return &value;
}

typedef struct {
    VkInstance instance;
    VkPhysicalDevice physical;
    ThorVulkanContext checkpoint;
    VkCommandPool pool;
} Backend;

typedef struct {
    ThorVulkanImage desc[RESOURCE_COUNT];
    VkDeviceMemory memory[RESOURCE_COUNT];
} Images;

static unsigned checkpoint_submits;
static int fail_checkpoint_submit;
static VKAPI_ATTR VkResult VKAPI_CALL checkpoint_submit(VkQueue queue, uint32_t count,
                                                        const VkSubmitInfo *infos, VkFence fence) {
    ++checkpoint_submits;
    if (fail_checkpoint_submit) return VK_ERROR_DEVICE_LOST;
    return vkQueueSubmit(queue, count, infos, fence);
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL get_device_proc(VkDevice device, const char *name) {
    if (!strcmp(name, "vkQueueSubmit")) return (PFN_vkVoidFunction)checkpoint_submit;
    return vkGetDeviceProcAddr(device, name);
}

static Backend init_vulkan(void) {
    Backend gpu = {0};
    const VkApplicationInfo app = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "Thor checkpoint validation", .apiVersion = VK_API_VERSION_1_0,
    };
    const int validate = getenv("THOR_VULKAN_VALIDATION") != NULL;
    const char *layer = "VK_LAYER_KHRONOS_validation";
    const char *extension = VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME;
    const VkValidationFeatureEnableEXT sync_checks = VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT;
    const VkValidationFeaturesEXT features = {
        .sType = VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT,
        .enabledValidationFeatureCount = 1, .pEnabledValidationFeatures = &sync_checks,
    };
    const VkInstanceCreateInfo instance = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app,
        .pNext = validate ? &features : NULL,
        .enabledLayerCount = validate ? 1u : 0u, .ppEnabledLayerNames = &layer,
        .enabledExtensionCount = validate ? 1u : 0u, .ppEnabledExtensionNames = &extension,
    };
    assert(vkCreateInstance(&instance, NULL, &gpu.instance) == VK_SUCCESS);
    uint32_t count = 1;
    const VkResult result = vkEnumeratePhysicalDevices(gpu.instance, &count, &gpu.physical);
    assert((result == VK_SUCCESS || result == VK_INCOMPLETE) && count == 1);
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(gpu.physical, &properties);
    printf("Vulkan device: %s\n", properties.deviceName);
    if (validate) puts("Vulkan synchronization validation enabled");

    vkGetPhysicalDeviceQueueFamilyProperties(gpu.physical, &count, NULL);
    VkQueueFamilyProperties *available = calloc(count, sizeof(*available));
    assert(available);
    vkGetPhysicalDeviceQueueFamilyProperties(gpu.physical, &count, available);
    uint32_t family = 0;
    while (family < count && (!available[family].queueCount ||
                             !(available[family].queueFlags & VK_QUEUE_GRAPHICS_BIT))) ++family;
    free(available);
    assert(family < count);
    const float priority = 1;
    const VkDeviceQueueCreateInfo queue = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = family, .queueCount = 1, .pQueuePriorities = &priority,
    };
    const VkDeviceCreateInfo device = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &queue,
    };
    assert(vkCreateDevice(gpu.physical, &device, NULL, &gpu.checkpoint.device) == VK_SUCCESS);
    vkGetDeviceQueue(gpu.checkpoint.device, family, 0, &gpu.checkpoint.queue);
    vkGetPhysicalDeviceMemoryProperties(gpu.physical, &gpu.checkpoint.memory);
    gpu.checkpoint.load = get_device_proc;
    gpu.checkpoint.queue_family = family;
    const VkCommandPoolCreateInfo pool = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = family,
    };
    assert(vkCreateCommandPool(gpu.checkpoint.device, &pool, NULL, &gpu.pool) == VK_SUCCESS);
    return gpu;
}

static Images create_images(const Backend *gpu) {
    Images result = {
        .desc = {
            {.id = 17, .format = VK_FORMAT_R8G8B8A8_UINT, .extent = {19, 13},
             .levels = 3, .layers = 2, .layout = VK_IMAGE_LAYOUT_GENERAL},
            {.id = 72, .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {11, 7},
             .levels = 2, .layers = 3, .layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL},
        },
    };
    const VkDevice device = gpu->checkpoint.device;
    for (unsigned i = 0; i < RESOURCE_COUNT; ++i) {
        ThorVulkanImage *image = &result.desc[i];
        const VkImageCreateInfo create = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
            .format = image->format, .extent = {image->extent.width, image->extent.height, 1},
            .mipLevels = image->levels, .arrayLayers = image->layers,
            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        assert(vkCreateImage(device, &create, NULL, &image->image) == VK_SUCCESS);
        VkMemoryRequirements memory;
        vkGetImageMemoryRequirements(device, image->image, &memory);
        uint32_t type = 0;
        while (type < gpu->checkpoint.memory.memoryTypeCount &&
               !(memory.memoryTypeBits & (1u << type))) ++type;
        assert(type < gpu->checkpoint.memory.memoryTypeCount);
        const VkMemoryAllocateInfo allocation = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = memory.size, .memoryTypeIndex = type,
        };
        assert(vkAllocateMemory(device, &allocation, NULL, &result.memory[i]) == VK_SUCCESS);
        assert(vkBindImageMemory(device, image->image, result.memory[i], 0) == VK_SUCCESS);
    }
    return result;
}

static void destroy_images(const Backend *gpu, const Images *images) {
    for (unsigned i = 0; i < RESOURCE_COUNT; ++i) {
        vkDestroyImage(gpu->checkpoint.device, images->desc[i].image, NULL);
        vkFreeMemory(gpu->checkpoint.device, images->memory[i], NULL);
    }
}

static VkCommandBuffer begin(const Backend *gpu) {
    const VkCommandBufferAllocateInfo allocation = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = gpu->pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1,
    };
    const VkCommandBufferBeginInfo info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    VkCommandBuffer command;
    assert(vkAllocateCommandBuffers(gpu->checkpoint.device, &allocation, &command) == VK_SUCCESS);
    assert(vkBeginCommandBuffer(command, &info) == VK_SUCCESS);
    return command;
}

static void submit(const Backend *gpu, VkCommandBuffer command) {
    const VkSubmitInfo info = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command,
    };
    assert(vkEndCommandBuffer(command) == VK_SUCCESS);
    assert(vkQueueSubmit(gpu->checkpoint.queue, 1, &info, VK_NULL_HANDLE) == VK_SUCCESS);
}

static void end(const Backend *gpu, VkCommandBuffer command) {
    submit(gpu, command);
    assert(vkQueueWaitIdle(gpu->checkpoint.queue) == VK_SUCCESS);
    vkFreeCommandBuffers(gpu->checkpoint.device, gpu->pool, 1, &command);
}

static void transition(VkCommandBuffer command, const ThorVulkanImage *image,
                        VkImageLayout before, VkImageLayout after) {
    const VkImageMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = before == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = after == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL
                         ? VK_ACCESS_TRANSFER_WRITE_BIT : VK_ACCESS_TRANSFER_READ_BIT,
        .oldLayout = before, .newLayout = after,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image->image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, image->levels, 0, image->layers},
    };
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, NULL, 0, NULL, 1, &barrier);
}

static void render_patterns(const Backend *gpu, const Images *images) {
    VkCommandBuffer command = begin(gpu);
    for (unsigned i = 0; i < RESOURCE_COUNT; ++i) {
        const ThorVulkanImage *image = &images->desc[i];
        transition(command, image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        for (uint32_t level = 0; level < image->levels; ++level) {
            for (uint32_t layer = 0; layer < image->layers; ++layer) {
                const VkImageSubresourceRange sub = {VK_IMAGE_ASPECT_COLOR_BIT, level, 1, layer, 1};
                const uint32_t bytes[4] = {20 + 100 * i, 11 + 30 * level, 3 + layer * 12, 255};
                VkClearColorValue value;
                for (unsigned c = 0; c < 4; ++c) {
                    if (image->format == VK_FORMAT_R8G8B8A8_UINT) value.uint32[c] = bytes[c];
                    else value.float32[c] = (float)bytes[c] / 255.0f;
                }
                vkCmdClearColorImage(command, image->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &value, 1, &sub);
            }
        }
        transition(command, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, image->layout);
    }
    end(gpu, command);
}

static void copy_restored_images(const Backend *gpu, const Images *source, const Images *target) {
    VkCommandBuffer command = begin(gpu);
    for (unsigned i = 0; i < RESOURCE_COUNT; ++i) {
        const ThorVulkanImage *image = &source->desc[i], *copy = &target->desc[i];
        transition(command, copy, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        uint32_t width = image->extent.width, height = image->extent.height;
        for (uint32_t level = 0; level < image->levels; ++level) {
            const VkImageSubresourceLayers sub = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, image->layers};
            const VkImageCopy region = {.srcSubresource = sub, .dstSubresource = sub, .extent = {width, height, 1}};
            vkCmdCopyImage(command, image->image, image->layout, copy->image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            if (width > 1) width /= 2;
            if (height > 1) height /= 2;
        }
        transition(command, copy, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, copy->layout);
    }
    end(gpu, command);
}

static void restore(const Backend *gpu, const Images *images, FILE *input, FILE *output) {
    assert(thor_vulkan_checkpoint_restore(&gpu->checkpoint, images->desc, RESOURCE_COUNT, input, BUDGET) == 0);
    assert(checkpoint_submits == 1);
    const Images copies = create_images(gpu);
    copy_restored_images(gpu, images, &copies);
    assert(thor_vulkan_checkpoint_write(&gpu->checkpoint, copies.desc, RESOURCE_COUNT, output, BUDGET) == 0);
    assert(checkpoint_submits == 2);
    destroy_images(gpu, &copies);
}

enum { FILL_A = 0x1122446f, FILL_B = 0x62026fff, FILL_C = 0x5478ab37, FILL_D = 0x213bbc08 };

typedef struct {
    const ThorVulkanContext *gpu;
    ThorVulkanBufferRange sources[4];
    unsigned prepares, releases, publications;
    int fail_to_prepare;
} MemoryCapture;

static uint32_t guest_word(uintptr_t address) {
    uint32_t word;
    memcpy(&word, (const void *)address, sizeof(word));
    return word;
}

static void check_guest_pattern(int overlay) {
    assert(runtime_memory_is_mapped(DIRECT, 2 * PAGE));
    assert(runtime_memory_is_mapped(ALIAS, PAGE));
    assert(runtime_memory_is_mapped(FLEX, PAGE));
    const uint32_t expected[] = {0, FILL_A, overlay ? FILL_A : FILL_B, overlay ? FILL_A : FILL_B, FILL_A, 0};
    assert(!memcmp((const void *)(DIRECT + 28), expected, sizeof(expected)));
    assert(!memcmp((const void *)(ALIAS + 28), expected, sizeof(expected)));
    if (overlay) assert(guest_word(ALIAS + 52) == FILL_B && guest_word(DIRECT + 56) == FILL_B);
    assert(guest_word(DIRECT + PAGE - 4) == FILL_C && guest_word(DIRECT + PAGE) == FILL_C);
    assert(guest_word(DIRECT + PAGE - 8) == 0 && guest_word(DIRECT + PAGE + 4) == 0);
    assert(guest_word(FLEX + 12) == 0 && guest_word(FLEX + 16) == FILL_D);
}

static int publish_memory(void *context, const void *bytes, size_t size) {
    MemoryCapture *capture = context;
    ++capture->publications;
    const ThorGuestWriteRange invalid[] = {{DIRECT + 4, 4}, {DIRECT + 2 * PAGE - 4, 4 + 28}};
    assert(size == 36);
    assert(thor_memory_checkpoint_publish_gpu_writes(invalid, 2, bytes, size) != 0);
    assert(guest_word(DIRECT + 4) == 0 && guest_word(DIRECT + 2 * PAGE - 4) == 0);
    const ThorGuestWriteRange destinations[] = {
        {DIRECT + 32, 16}, {ALIAS + 36, 8}, {DIRECT + PAGE - 4, 8}, {FLEX + 16, 4},
    };
    assert(thor_memory_checkpoint_publish_gpu_writes(destinations, 4, bytes, size - 1) != 0);
    const int result = thor_memory_checkpoint_publish_gpu_writes(destinations, 4, bytes, size);
    if (!result) check_guest_pattern(0);
    return result;
}

static int prepare_memory(void *context) {
    MemoryCapture *capture = context;
    ++capture->prepares;
    if (capture->fail_to_prepare) return -1;
    return thor_vulkan_checkpoint_collect_buffers(capture->gpu, capture->sources, 4, BUDGET,
                                                  publish_memory, capture);
}

static void release_memory(void *context) {
    MemoryCapture *capture = context;
    ++capture->releases;
}

static unsigned observed_maps;
static void observe_map(uintptr_t address, uint64_t size) {
    assert(address && size);
    ++observed_maps;
}

static int save_overlay(void *context, const void *bytes, size_t size) {
    const ThorGuestWriteRange ranges[] = {
        {DIRECT + 32, 16}, {ALIAS + 52, 8}, {DIRECT + PAGE - 4, 8}, {FLEX + 16, 4},
    };
    assert(size == 36);
    const int result = thor_memory_checkpoint_write_with_overlay(context, BUDGET, ranges, 4, bytes, size);
    assert(guest_word(DIRECT + 32) == 0 && guest_word(ALIAS + 52) == 0);
    assert(guest_word(DIRECT + PAGE) == 0 && guest_word(FLEX + 16) == 0);
    return result;
}

static void capture_guest_memory(FILE *output, const Backend *gpu, int overlay) {
    const AllocateDirect allocate = (AllocateDirect)runtime_memory_resolve("sceKernelAllocateDirectMemory");
    const MapDirect map = (MapDirect)runtime_memory_resolve("sceKernelMapDirectMemory");
    const MapFlexible flex = (MapFlexible)runtime_memory_resolve("sceKernelMapFlexibleMemory");
    int64_t physical = -1;
    assert(allocate(0, 4 * PAGE, 2 * PAGE, PAGE, 2, &physical) == 0);
    void *first = (void *)DIRECT, *second = (void *)(DIRECT + PAGE);
    void *alias = (void *)ALIAS, *flexible = (void *)FLEX;
    assert(map(&first, PAGE, 3, FIXED, physical, PAGE) == 0);
    assert(map(&second, PAGE, 1, FIXED, physical + PAGE, PAGE) == 0);
    assert(map(&alias, PAGE, 1, FIXED, physical, PAGE) == 0);
    assert(flex(&flexible, PAGE, 3, FIXED) == 0);
    runtime_memory_set_gpu_hooks(observe_map, NULL, NULL);
    assert(observed_maps == 4);
    assert(thor_memory_checkpoint_write(output, BUDGET) != 0);
    assert(ftell(output) == 0);

    const VkDevice device = gpu->checkpoint.device;
    const VkBufferCreateInfo create = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 36,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VkBuffer buffer;
    assert(vkCreateBuffer(device, &create, NULL, &buffer) == VK_SUCCESS);
    VkMemoryRequirements requirements;
    vkGetBufferMemoryRequirements(device, buffer, &requirements);
    uint32_t type = 0;
    while (type < gpu->checkpoint.memory.memoryTypeCount && !(requirements.memoryTypeBits & (1u << type)))
        ++type;
    assert(type < gpu->checkpoint.memory.memoryTypeCount);
    const VkMemoryAllocateInfo allocation = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = requirements.size, .memoryTypeIndex = type,
    };
    VkDeviceMemory memory;
    assert(vkAllocateMemory(device, &allocation, NULL, &memory) == VK_SUCCESS);
    assert(vkBindBufferMemory(device, buffer, memory, 0) == VK_SUCCESS);
    VkCommandBuffer command = begin(gpu);
    vkCmdFillBuffer(command, buffer, 0, 16, FILL_A);
    vkCmdFillBuffer(command, buffer, 16, 8, FILL_B);
    vkCmdFillBuffer(command, buffer, 24, 8, FILL_C);
    vkCmdFillBuffer(command, buffer, 32, 4, FILL_D);
    submit(gpu, command);

    MemoryCapture capture = {
        .gpu = &gpu->checkpoint, .fail_to_prepare = 1,
        .sources = {{buffer, 36, 0, 16}, {buffer, 36, 16, 8}, {buffer, 36, 24, 8}, {buffer, 36, 32, 4}},
    };
    if (overlay) {
        fail_checkpoint_submit = 1;
        assert(thor_vulkan_checkpoint_collect_buffers(capture.gpu, capture.sources, 4, BUDGET,
                                                     save_overlay, output) == -2);
        assert(ftell(output) == 0 && checkpoint_submits == 1);
        fail_checkpoint_submit = 0;
        assert(thor_vulkan_checkpoint_collect_buffers(capture.gpu, capture.sources, 4, BUDGET,
                                                     save_overlay, output) == 0);
        assert(checkpoint_submits == 2);
    } else {
        ThorVulkanBufferRange bad_source = {buffer, 36, 34, 4};
        assert(thor_vulkan_checkpoint_collect_buffers(capture.gpu, &bad_source, 1, BUDGET,
                                                     publish_memory, &capture) != 0);
        assert(thor_vulkan_checkpoint_collect_buffers(capture.gpu, capture.sources, 4, 35,
                                                     publish_memory, &capture) != 0);
        assert(thor_memory_checkpoint_write_with_gpu(output, BUDGET, prepare_memory, release_memory, &capture) != 0);
        assert(capture.prepares == 1 && !capture.releases && !capture.publications && !checkpoint_submits);
        assert(ftell(output) == 0 && guest_word(DIRECT + 32) == 0);
        capture.fail_to_prepare = 0;
        assert(thor_memory_checkpoint_write_with_gpu(output, 64, prepare_memory, release_memory, &capture) != 0);
        assert(ftell(output) == 0 && capture.prepares == 2 && capture.releases == 1 && capture.publications == 1);
        assert(thor_memory_checkpoint_write_with_gpu(output, BUDGET, prepare_memory, release_memory, &capture) == 0);
        assert(capture.prepares == 3 && capture.releases == 2 && capture.publications == 2 && checkpoint_submits == 2);
    }

    vkFreeCommandBuffers(device, gpu->pool, 1, &command);
    vkDestroyBuffer(device, buffer, NULL);
    vkFreeMemory(device, memory, NULL);
}

static void destroy_vulkan(const Backend *gpu) {
    vkDestroyCommandPool(gpu->checkpoint.device, gpu->pool, NULL);
    vkDestroyDevice(gpu->checkpoint.device, NULL);
    vkDestroyInstance(gpu->instance, NULL);
}

int main(int argc, char **argv) {
    if (argc == 3 && (!strcmp(argv[1], "memory-restore") || !strcmp(argv[1], "overlay-restore"))) {
        FILE *input = fopen(argv[2], "rb");
        assert(input && thor_memory_checkpoint_restore(input, BUDGET) == 0);
        assert(fclose(input) == 0);
        check_guest_pattern(!strcmp(argv[1], "overlay-restore"));
        return 0;
    }
    if (argc == 3 && (!strcmp(argv[1], "memory-capture") || !strcmp(argv[1], "overlay-capture"))) {
        const Backend gpu = init_vulkan();
        FILE *output = fopen(argv[2], "wb");
        assert(output);
        capture_guest_memory(output, &gpu, !strcmp(argv[1], "overlay-capture"));
        assert(fclose(output) == 0);
        destroy_vulkan(&gpu);
        return 0;
    }
    assert(argc == 4 || argc == 5);
    const char *mode = argv[1];
    const int capture = !strcmp(mode, "capture");
    Backend gpu = init_vulkan();
    const Images images = create_images(&gpu);
    FILE *input = fopen(argv[2], capture ? "wb" : "rb");
    FILE *output = fopen(argv[3], "wb");
    assert(input && output);
    if (capture) {
        render_patterns(&gpu, &images);
        assert(thor_vulkan_checkpoint_write(&gpu.checkpoint, images.desc, RESOURCE_COUNT, input, 16) != 0);
        assert(ftell(input) == 0 && checkpoint_submits == 0);
        assert(thor_vulkan_checkpoint_write(&gpu.checkpoint, images.desc, RESOURCE_COUNT, input, BUDGET) == 0);
        assert(thor_vulkan_checkpoint_write(&gpu.checkpoint, images.desc, RESOURCE_COUNT, output, BUDGET) == 0);
        assert(checkpoint_submits == 2);
    } else {
        if (!strcmp(mode, "reject")) {
            assert(argc == 5);
            assert(thor_vulkan_checkpoint_restore(&gpu.checkpoint, images.desc, RESOURCE_COUNT, input, BUDGET) != 0);
            assert(checkpoint_submits == 0);
            assert(fclose(input) == 0);
            input = fopen(argv[4], "rb");
            assert(input);
        } else assert(!strcmp(mode, "restore"));
        restore(&gpu, &images, input, output);
    }
    assert(fclose(input) == 0 && fclose(output) == 0);
    destroy_images(&gpu, &images);
    destroy_vulkan(&gpu);
}
