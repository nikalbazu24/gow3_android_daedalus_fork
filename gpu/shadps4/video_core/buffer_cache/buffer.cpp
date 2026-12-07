// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "gow3_toggles.h"
#include <numeric>
#include <string_view>

#include "common/alignment.h"
#include "common/assert.h"
#include "common/logging/log.h"
#include "core/emulator_settings.h"
#include "video_core/buffer_cache/buffer.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_platform.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

#include <vk_mem_alloc.h>

namespace VideoCore {

std::string_view BufferTypeName(MemoryType type) {
    switch (type) {
    case MemoryType::HostUncached:
        return "HostUncached";
    case MemoryType::HostCached:
        return "HostCached";
    case MemoryType::Stream:
        return "Stream";
    case MemoryType::DeviceLocal:
        return "DeviceLocal";
    case MemoryType::Sparse:
        return "Sparse";
    default:
        return "Invalid";
    }
}

namespace {
void LogBufferOutOfDeviceMemory(VmaAllocator allocator, VkDeviceSize size, MemoryType type) {
    const auto name = BufferTypeName(type);
    std::fprintf(stderr, "THOR_VULKAN_BUFFER_OOM bytes=%llu type=%.*s\n",
                 static_cast<unsigned long long>(size), static_cast<int>(name.size()), name.data());

    const VkPhysicalDeviceMemoryProperties* properties = nullptr;
    vmaGetMemoryProperties(allocator, &properties);
    VmaBudget budgets[VK_MAX_MEMORY_HEAPS]{};
    vmaGetHeapBudgets(allocator, budgets);
    // Without the allocator's EXT_memory_budget flag, usage and budget are VMA
    // estimates. Report them separately from the physical heap size and live allocations.
    for (uint32_t index = 0; index < properties->memoryHeapCount; ++index) {
        const auto& heap = properties->memoryHeaps[index];
        const auto& budget = budgets[index];
        std::fprintf(stderr,
                     "THOR_VULKAN_HEAP index=%u size_bytes=%llu vma_budget_bytes=%llu "
                     "vma_usage_bytes=%llu block_bytes=%llu allocation_count=%u\n",
                     index, static_cast<unsigned long long>(heap.size),
                     static_cast<unsigned long long>(budget.budget),
                     static_cast<unsigned long long>(budget.usage),
                     static_cast<unsigned long long>(budget.statistics.blockBytes),
                     budget.statistics.allocationCount);
    }
    std::fflush(stderr);
}
} // namespace

/// gow3: where the stream buffer lives (GOW3_STREAM_MEMORY). Every draw copies its small
/// read-only buffers from guest memory into it on the Vulkan recording thread. "device"
/// (shadPS4's choice) is VRAM written through the PCIe BAR: cheap with AMD Smart Access Memory
/// on a desktop, but on a laptop NVIDIA GPU these writes took half of that thread's time and
/// limited the frame rate. "cached" is cached system memory the GPU reads over PCIe instead;
/// "host" is uncached system memory. The default follows the vendor: NVIDIA benefits from
/// "cached", AMD keeps "device" (UMA / discrete SAM) unless overridden.
enum class StreamPlacement { Device, Host, Cached };
static StreamPlacement StreamMemory() {
    static const StreamPlacement placement = [] {
        const char* env = std::getenv("GOW3_STREAM_MEMORY");
        StreamPlacement placement;
        if (env) {
            const std::string_view value = env;
            placement = value == "device"  ? StreamPlacement::Device
                        : value == "host"  ? StreamPlacement::Host
                                           : StreamPlacement::Cached;
        } else {
            // PCI vendor ID 0x10DE is NVIDIA; everything else keeps shadPS4's device placement.
            placement =
                Gow3GpuVendorId() == 0x10DE ? StreamPlacement::Cached : StreamPlacement::Device;
        }
        LOG_INFO(Render_Vulkan, "Stream buffers: {} memory{}",
                 placement == StreamPlacement::Device    ? "device-local"
                 : placement == StreamPlacement::Cached  ? "cached host"
                                                         : "uncached host",
                 env ? " (GOW3_STREAM_MEMORY)" : " (vendor default)");
        return placement;
    }();
    return placement;
}

[[nodiscard]] VkMemoryPropertyFlags MemoryUsagePreferredVmaFlags(MemoryType type) {
    if (type == MemoryType::Stream && StreamMemory() == StreamPlacement::Cached) {
        return VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    }
    return type != MemoryType::DeviceLocal ? VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                                           : VkMemoryPropertyFlagBits{};
}

[[nodiscard]] VmaAllocationCreateFlags MemoryUsageVmaFlags(MemoryType type) {
    if (type == MemoryType::Stream && StreamMemory() == StreamPlacement::Cached) {
        return VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;
    }
    switch (type) {
    case MemoryType::HostUncached:
    case MemoryType::Stream:
        return VMA_ALLOCATION_CREATE_MAPPED_BIT |
               VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
    case MemoryType::HostCached:
        return VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;
    case MemoryType::DeviceLocal:
    default:
        return {};
    }
}

[[nodiscard]] VmaMemoryUsage MemoryUsageVma(MemoryType type) {
    if (type == MemoryType::Stream && StreamMemory() != StreamPlacement::Device) {
        return VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
    }
    switch (type) {
    case MemoryType::DeviceLocal:
    case MemoryType::Stream:
        return VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    case MemoryType::HostUncached:
    case MemoryType::HostCached:
        return VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
    default:
        return VMA_MEMORY_USAGE_UNKNOWN;
    }
}

UniqueBuffer::UniqueBuffer(vk::Device device_, VmaAllocator allocator_)
    : device{device_}, allocator{allocator_} {}

UniqueBuffer::~UniqueBuffer() {
    Destroy();
}

void UniqueBuffer::Destroy() {
    if (allocation) {
        vmaDestroyBuffer(allocator, buffer, allocation);
    } else if (buffer) {
        device.destroyBuffer(buffer);
    }
    buffer = VK_NULL_HANDLE;
    allocation = VK_NULL_HANDLE;
    bda_addr = 0;
}

void UniqueBuffer::Create(vk::BufferCreateInfo& buffer_ci, MemoryType mem_type,
                          VmaAllocationInfo* out_alloc_info) {
    Create(buffer_ci, mem_type, out_alloc_info, {});
}

void UniqueBuffer::Create(vk::BufferCreateInfo& buffer_ci, MemoryType mem_type,
                          VmaAllocationInfo* out_alloc_info, BufferAllocationRecovery recovery) {
    const bool with_bda = bool(buffer_ci.usage & vk::BufferUsageFlagBits::eShaderDeviceAddress);
    if (mem_type != MemoryType::Sparse) {
        const VmaAllocationCreateFlags bda_flag =
            with_bda ? VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT : 0;
        const VmaAllocationCreateInfo alloc_ci = {
            .flags =
                VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT | bda_flag | MemoryUsageVmaFlags(mem_type),
            .usage = MemoryUsageVma(mem_type),
            .requiredFlags = 0,
            .preferredFlags = MemoryUsagePreferredVmaFlags(mem_type),
            .pool = VK_NULL_HANDLE,
            .pUserData = nullptr,
        };

        const VkBufferCreateInfo buffer_ci_unsafe = static_cast<VkBufferCreateInfo>(buffer_ci);
        VkBuffer unsafe_buffer{};
        const VkResult result = AllocateBufferWithRecovery(
            [&] {
                return vmaCreateBuffer(allocator, &buffer_ci_unsafe, &alloc_ci,
                                       &unsafe_buffer, &allocation, out_alloc_info);
            },
            VK_ERROR_OUT_OF_DEVICE_MEMORY, recovery);
        if (result == VK_ERROR_OUT_OF_DEVICE_MEMORY) {
            LogBufferOutOfDeviceMemory(allocator, buffer_ci_unsafe.size, mem_type);
        }
        ASSERT_MSG(result == VK_SUCCESS, "Failed allocating buffer with error {}",
                   vk::to_string(vk::Result{result}));
        buffer = vk::Buffer{unsafe_buffer};
    } else {
        buffer_ci.flags |=
            vk::BufferCreateFlagBits::eSparseBinding | vk::BufferCreateFlagBits::eSparseResidency;
        buffer = Vulkan::Check(device.createBuffer(buffer_ci));
    }

    if (with_bda) {
        const vk::BufferDeviceAddressInfo bda_info = {
            .buffer = buffer,
        };
        auto bda_result = device.getBufferAddress(bda_info);
        ASSERT_MSG(bda_result != 0, "Failed to get buffer device address");
        bda_addr = bda_result;
    }
}

Buffer::Buffer(const Vulkan::Instance& instance, VAddr cpu_addr_, u64 size_bytes_,
               MemoryType mem_type_, std::string_view debug_name, vk::BufferUsageFlags usage)
    : Buffer{instance, cpu_addr_, size_bytes_, mem_type_, debug_name, usage, {}} {}

Buffer::Buffer(const Vulkan::Instance& instance, VAddr cpu_addr_, u64 size_bytes_,
               MemoryType mem_type_, std::string_view debug_name, vk::BufferUsageFlags usage,
               BufferAllocationRecovery recovery)
    : cpu_addr{cpu_addr_}, size_bytes{size_bytes_}, mem_type{mem_type_},
      buffer{instance.GetDevice(), instance.GetAllocator()} {

    vk::BufferCreateInfo buffer_ci = {
        .size = size_bytes,
        .usage = usage,
        .sharingMode = vk::SharingMode::eExclusive,
    };
    VmaAllocationInfo alloc_info{};
    if (recovery.reclaim) {
        buffer.Create(buffer_ci, mem_type, &alloc_info, recovery);
    } else {
        buffer.Create(buffer_ci, mem_type, &alloc_info);
    }

    const auto device = instance.GetDevice();
    if (!debug_name.empty()) {
        Vulkan::SetObjectName(device, Handle(), debug_name);
    } else {
        Vulkan::SetObjectName(device, Handle(), "Buffer {:#x}:{:#x}", cpu_addr, size_bytes);
    }

    if (mem_type != MemoryType::Sparse) {
        VkMemoryPropertyFlags property_flags{};
        vmaGetAllocationMemoryProperties(instance.GetAllocator(), buffer.allocation,
                                         &property_flags);
        if (alloc_info.pMappedData) {
            mapped_data = std::span<u8>{std::bit_cast<u8*>(alloc_info.pMappedData), size_bytes};
        }
        is_coherent = property_flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    }
}

void Buffer::Flush(u64 offset, u64 size) {
    if (mapped_data.empty() || is_coherent) {
        return;
    }
    vmaFlushAllocation(buffer.allocator, buffer.allocation, offset, size);
}

void Buffer::Invalidate(u64 offset, u64 size) {
    if (mapped_data.empty() || is_coherent) {
        return;
    }
    vmaInvalidateAllocation(buffer.allocator, buffer.allocation, offset, size);
}

constexpr u64 WATCHES_INITIAL_RESERVE = 0x100;
constexpr u64 WATCHES_RESERVE_CHUNK = 0x100;

StreamBuffer::StreamBuffer(const Vulkan::Instance& instance, Vulkan::Scheduler& scheduler_,
                           MemoryType mem_type, u64 size_bytes)
    : StreamBuffer{instance, scheduler_, mem_type, size_bytes, {}} {}

StreamBuffer::StreamBuffer(const Vulkan::Instance& instance, Vulkan::Scheduler& scheduler_,
                           MemoryType mem_type, u64 size_bytes, BufferAllocationRecovery recovery)
    : Buffer{instance, 0, size_bytes, mem_type, "", AllFlags, recovery}, scheduler{scheduler_},
      non_coherent_atom_size{instance.NonCoherentAtomSize()} {
    ReserveWatches(current_watches, WATCHES_INITIAL_RESERVE);
    ReserveWatches(previous_watches, WATCHES_INITIAL_RESERVE);
    Vulkan::SetObjectName(instance.GetDevice(), Handle(), "StreamBuffer({}):{:#x}",
                          BufferTypeName(mem_type), size_bytes);
}

bool StreamBuffer::PrepareMap(u64 size, u64 alignment, bool allow_wait) {
    if (!mapped_data.empty() && !is_coherent) {
        size = Common::AlignUp(size, non_coherent_atom_size);
        alignment =
            alignment > 0 ? std::lcm(alignment, non_coherent_atom_size) : non_coherent_atom_size;
    }

    if (size > this->size_bytes) {
        return false;
    }

    if (alignment > 0) {
        offset = Common::AlignUp(offset, alignment);
    }

    if (offset + size > this->size_bytes) {
        ++wrap_generation;
        // The buffer would overflow, save the amount of used watches and reset the state.
        invalidation_mark = current_watch_cursor;
        current_watch_cursor = 0;
        offset = 0;

        // Swap watches and reset waiting cursors.
        std::swap(previous_watches, current_watches);
        wait_cursor = 0;
        wait_bound = 0;
    }

    if (!WaitPendingOperations(offset + size, allow_wait)) {
        return false;
    }

    mapped_size = size;
    return true;
}

std::pair<u8*, u64> StreamBuffer::Map(u64 size, u64 alignment, bool allow_wait) {
    if (!PrepareMap(size, alignment, allow_wait)) {
        return {nullptr, 0};
    }
    u8* const data = mapped_data.empty() ? nullptr : mapped_data.data() + offset;
    return {data, offset};
}

u64 StreamBuffer::CopyReadOnlyCached(const void* src,size_t size,size_t alignment,
                                      std::uintptr_t identity) {
    static const bool enabled=[] {
        const char* opt=std::getenv("GOW3_UB2_FLAT_COPY_MEMO");
        return !(opt&&opt[0]=='0');
    }();
    if (!enabled || !scheduler.Ub2BindingMemoEnabled() || !size ||
        size>1024 || mapped_data.empty() || mem_type==MemoryType::HostCached)
        return Copy(src,size,alignment);
    if (!readonly_memo) readonly_memo=std::make_unique<std::array<ReadOnlyMemo,64>>();
    auto& entry=(*readonly_memo)[((identity>>4)^(identity>>11))%readonly_memo->size()];
    if (entry.valid && entry.identity==identity && entry.tick==scheduler.CurrentTick() &&
        entry.generation==wrap_generation && entry.size==size && entry.alignment==alignment &&
        std::memcmp(entry.bytes.data(),src,size)==0) {
        if (Gow3Stats::enabled) {
            Gow3Stats::ub2_flat_copy_hits.fetch_add(1,std::memory_order_relaxed);
            Gow3Stats::ub2_flat_copy_bytes.fetch_add(size,std::memory_order_relaxed);
        }
        return entry.offset;
    }
    const u64 result=Copy(src,size,alignment);
    std::memcpy(entry.bytes.data(),src,size);
    entry.identity=identity; entry.tick=scheduler.CurrentTick();
    entry.generation=wrap_generation; entry.size=size; entry.alignment=alignment;
    entry.offset=result; entry.valid=true;
    return result;
}

void StreamBuffer::Commit() {
    if (mem_type == MemoryType::HostCached) {
        Invalidate(offset, mapped_size);
    } else {
        Flush(offset, mapped_size);
    }
    AdvanceAndWatch();
}

std::optional<u64> StreamBuffer::Reserve(u64 size, u64 alignment, bool allow_wait) {
    if (!PrepareMap(size, alignment, allow_wait)) {
        return std::nullopt;
    }
    const u64 reserved_offset = offset;
    AdvanceAndWatch();
    return reserved_offset;
}

void StreamBuffer::AdvanceAndWatch() {
    offset += mapped_size;
    const u64 tick = scheduler.CurrentTick();
    last_tick = tick;

    // Extend the last watch if it belongs to the same tick.
    if (current_watch_cursor != 0 && current_watches[current_watch_cursor - 1].tick == tick) {
        current_watches[current_watch_cursor - 1].upper_bound = offset;
        return;
    }

    if (current_watch_cursor + 1 >= current_watches.size()) {
        // Ensure that there are enough watches.
        ReserveWatches(current_watches, WATCHES_RESERVE_CHUNK);
    }

    auto& watch = current_watches[current_watch_cursor++];
    watch.upper_bound = offset;
    watch.tick = tick;
}

void StreamBuffer::ReserveWatches(std::vector<Watch>& watches, std::size_t grow_size) {
    watches.resize(watches.size() + grow_size);
}

bool StreamBuffer::WaitPendingOperations(u64 requested_upper_bound, bool allow_wait) {
    if (!invalidation_mark) {
        return true;
    }
    while (requested_upper_bound > wait_bound && wait_cursor < *invalidation_mark) {
        auto& watch = previous_watches[wait_cursor];
        if (!scheduler.IsFree(watch.tick) && !allow_wait) {
            return false;
        }
        scheduler.Wait(watch.tick);
        wait_bound = watch.upper_bound;
        ++wait_cursor;
    }
    return true;
}

} // namespace VideoCore
