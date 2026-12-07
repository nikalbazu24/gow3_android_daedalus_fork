// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <chrono>
#include <array>
#include <map>
#include <unordered_map>
#include <algorithm>
#include <bit>
#include <cstdlib>
#ifdef __ANDROID__
#include <unistd.h>
extern "C" int runtime_memory_static_certify(uintptr_t, uint64_t, uint64_t*, uint64_t*);
extern "C" int runtime_memory_static_validate(uint64_t, uint64_t, uint64_t);
#endif
#include <magic_enum/magic_enum.hpp>
#include "gow3_copy.h"
#include "gow3_toggles.h"
#include "common/alignment.h"
#include "core/memory.h"
#include "video_core/amdgpu/liverpool.h"
#include "video_core/buffer_cache/buffer.h"
#include "video_core/buffer_cache/buffer_cache.h"
#include "video_core/buffer_cache/dense_arena_policy.h"
#include "video_core/buffer_cache/memory_tracker.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/ub2_qcom_gpu_policy.h"
#include "video_core/texture_cache/texture_cache.h"
#include "thor_vulkan_checkpoint.h"

#include <vk_mem_alloc.h>

namespace VideoCore {

static constexpr size_t GDS_BUFFER_SIZE = 64_KB;
static constexpr size_t STREAM_BUFFER_SIZE = 128_MB;

static constexpr auto ARENA_USAGE =
    vk::BufferUsageFlagBits::eTransferSrc | vk::BufferUsageFlagBits::eTransferDst |
    vk::BufferUsageFlagBits::eUniformBuffer | vk::BufferUsageFlagBits::eStorageBuffer |
    vk::BufferUsageFlagBits::eIndexBuffer | vk::BufferUsageFlagBits::eVertexBuffer |
    vk::BufferUsageFlagBits::eIndirectBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress;

std::optional<u32> FindMemoryType(const vk::PhysicalDeviceMemoryProperties& properties,
                                  vk::MemoryPropertyFlags wanted, u32 memory_type_bits) {
    for (u32 i = 0; i < properties.memoryTypeCount; ++i) {
        if (((memory_type_bits >> i) & 1) == 0) {
            continue;
        }
        const auto flags = properties.memoryTypes[i].propertyFlags;
        if ((flags & wanted) == wanted) {
            return i;
        }
    }
    return std::nullopt;
}

BufferCache::BufferCache(const Vulkan::Instance& instance_, Vulkan::Scheduler& scheduler_,
                         Vulkan::Runtime& runtime_, AmdGpu::Liverpool* liverpool_,
                         TextureCache& texture_cache_, PageManager& tracker)
    : instance{instance_}, scheduler{scheduler_}, runtime{runtime_},
      staging_pool{runtime_.GetStagingPool()}, liverpool{liverpool_},
      memory{Core::Memory::Instance()}, texture_cache{texture_cache_},
      memory_tracker{std::make_unique<MemoryTracker>(tracker)},
      stream_buffer{instance, scheduler, MemoryType::Stream, STREAM_BUFFER_SIZE},
      gds_buffer{instance, 0, GDS_BUFFER_SIZE, MemoryType::Stream, "GDS Buffer"},
      memory_semaphore{instance} {
    dense_arenas = !instance.SupportsSparseBuffers();
#ifdef __ANDROID__
    const char* static_opt = std::getenv("GOW3_UB2_STATIC_BUFFERS");
    const char* pipe_opt = std::getenv("GOW3_DRAW_PIPE");
    const char* low_opt = std::getenv("GOW3_ANDROID_8GB_MEMORY");
    const char* compat_opt = std::getenv("GOW3_ARENA_PAGE_MB");
    // Keep the tested A6xx and every 8 GiB profile byte-for-byte on the
    // existing upload policy. 16 KiB host pages need separate tracking work.
    // Keep static sparse-memory promotion a separate Turnip A/B until
    // residency/invalidation has been exercised on that driver.
    const char* turnip_opt = std::getenv("GOW3_UB2_TURNIP");
    const char* turnip_static = std::getenv("GOW3_UB2_TURNIP_STATIC");
    const bool turnip_static_qualified = turnip_static && turnip_static[0] == '1' &&
        Vulkan::Ub2QcomGpu::TurnipQualified(std::getenv("BB_AOT") != nullptr,
            instance.GetDriverID() == vk::DriverId::eMesaTurnip && !(turnip_opt && turnip_opt[0] == '0'),
            instance.SupportsSparseBuffers(), low_opt && low_opt[0] == '1',
            compat_opt || (pipe_opt && pipe_opt[0] == '1'), instance.GetModelName());
    if (!dense_arenas && std::getenv("BB_AOT") &&
        (instance.GetDriverID() == vk::DriverId::eQualcommProprietary || turnip_static_qualified) &&
        !(static_opt && static_opt[0] == '0') &&
        !(pipe_opt && pipe_opt[0] == '1') && !(low_opt && low_opt[0] == '1') &&
        !compat_opt && sysconf(_SC_PAGESIZE) == 4096) {
        static_candidates.resize(Ub2StaticRange::SlotCount);
        static_unsafe_windows = std::make_unique<std::atomic<u64>[]>(StaticWindowCount / 64);
        static_published_windows.resize(StaticWindowCount / 64);
        std::printf("UB2_STATIC_BUFFERS enabled (3 submissions, 64 MiB/128 extra allocations)\n");
    }
#endif
    const char* low = std::getenv("GOW3_ANDROID_8GB_MEMORY");
    const bool low_memory = low && low[0] == '1';
    const char* compat = std::getenv("GOW3_ARENA_PAGE_MB");
    const u64 wanted = compat ? std::strtoull(compat, nullptr, 10) : 4096;
    const char* dense_page = std::getenv("GOW3_DENSE_ARENA_PAGE_MB");
    const u64 dense_mib = dense_page ? std::strtoull(dense_page, nullptr, 10) :
                                      (low_memory ? 16 : 64);
    arena_page_bits = DenseArenaPolicy::PageBits(dense_arenas, instance.GetMaxBufferSize(),
                                                wanted, dense_mib);
    arena_page_size = u64{1} << arena_page_bits;
    num_arena_pages = u64{1} << (ADDRESS_SPACE_BITS - arena_page_bits);
    address_space.resize(num_arena_pages);
    if (dense_arenas) {
        const char* limit = std::getenv("GOW3_ARENA_LIMIT_MB");
        dense_limit = std::clamp<u64>(limit ? std::strtoull(limit, nullptr, 10) :
                                             (low_memory ? 768 : 1536), 128, 4096) << 20;
        const char* age = std::getenv("GOW3_ARENA_RECLAIM_AGE_S");
        dense_reclaim_age = std::clamp<u64>(age ? std::strtoull(age, nullptr, 10) : 12, 8, 60) / 2;
        std::printf("UB2_DENSE_ARENA page=%llu MiB limit=%llu MiB idle=%llu s low_memory=%d\n",
                    (unsigned long long)(arena_page_size >> 20),
                    (unsigned long long)(dense_limit >> 20),
                    (unsigned long long)(dense_reclaim_age * 2), int(low_memory));
    }
    if (arena_page_bits != MAX_ARENA_PAGE_BITS) {
        LOG_INFO(Render_Vulkan, "Buffer arenas of {} MiB (driver buffer limit {} MiB)",
                 arena_page_size >> 20, instance.GetMaxBufferSize() >> 20);
    }
    const vk::BufferCreateInfo probe_ci = {
        .flags = dense_arenas ? vk::BufferCreateFlags{} :
            vk::BufferCreateFlagBits::eSparseBinding | vk::BufferCreateFlagBits::eSparseResidency,
        .size = arena_page_size,
        .usage = ARENA_USAGE,
        .sharingMode = vk::SharingMode::eExclusive,
    };
    const vk::DeviceBufferMemoryRequirements req_info = {
        .pCreateInfo = &probe_ci,
    };
    const auto device = instance.GetDevice();
    const auto reqs = device.getBufferMemoryRequirements(req_info).memoryRequirements;
    block_size = Common::AlignUp(std::max<u64>(reqs.alignment, dense_arenas ? 64_KB : MIN_BLOCK_SIZE), reqs.alignment);
    ASSERT_MSG(std::popcount(block_size) == 1, "Sparse block size {} is not a power of 2",
               block_size);
    block_shift = std::bit_width(block_size) - 1;
    blocks_per_arena_page = arena_page_size / block_size;
    blocks_per_arena_page_shift = arena_page_bits - block_shift;
    if (!dense_arenas) {
        arena_memory_type_index =
            FindMemoryType(instance.GetMemoryProperties(), vk::MemoryPropertyFlagBits::eDeviceLocal,
                           reqs.memoryTypeBits).value();
    }

    const u64 bda_pagetable_size =
        (blocks_per_arena_page * num_arena_pages) * sizeof(vk::DeviceAddress);
    fault_manager = std::make_unique<FaultManager>(instance, scheduler, *this, block_shift,
                                                   blocks_per_arena_page * num_arena_pages);
    bda_pagetable_buffer = std::make_unique<Buffer>(
        instance, 0, bda_pagetable_size, MemoryType::DeviceLocal, "BDA Page Table Buffer");
    runtime.FillBuffer(bda_pagetable_buffer.get(), 0u, bda_pagetable_size, 0u);
}

BufferCache::~BufferCache() = default;

void BufferCache::InvalidateMemory(VAddr device_addr, u64 size, bool assume_locks) {
    memory_tracker->InvalidateRegion(device_addr, size, [this, device_addr, size, assume_locks] {
        ReadMemory(device_addr, size, true, assume_locks);
    });
}

// gow3: the game fills its per-frame buffers (constants, skinning output) sequentially and
// every 4 KiB page cost a protection fault (~110k/s in the test scene, a fifth of each
// render worker's time in the kernel). A fault unprotects the aligned window around it instead;
// pages marked CPU-modified without being written only cost an upload when bound.
// Item: context = BufferCache, source = guest address, destination = host pointer, size,
// extra = the Buffer whose mapping holds the destination (flushed after the copy).
void BufferCache::RunGuestCopy(const Gow3Copy::Item& item) {
    auto* cache = static_cast<BufferCache*>(item.context);
    auto* dst = reinterpret_cast<u8*>(item.destination);
    cache->memory->CopySparseMemory(item.source, dst, item.size);
    auto* buffer = reinterpret_cast<Buffer*>(item.extra);
    buffer->Flush(dst - buffer->mapped_data.data(), item.size);
}

// Small guest copies run on the recording thread (it spins for work: no wakeup, and it is
// idle most of the time); PoolSmallCopies (toggle 524288) batches them for the copy threads.
void BufferCache::SmallGuestCopy(const Gow3Copy::Item& item) {
#ifdef __ANDROID__
    static const bool ub2_pool_small = [] {
        const char* opt = std::getenv("GOW3_UB2_COPY_POOL");
        const char* pipe = std::getenv("GOW3_DRAW_PIPE");
        return std::getenv("BB_AOT") && !(opt && opt[0] == '0') &&
               !(pipe && pipe[0] == '1');
    }();
    // Staging reservations are disjoint; their contents are consumed only
    // by the submitted GPU work. The existing pool path is covered by
    // WaitAsync at every WaitHostCopies and by the deferred-fence epochs.
    // Do not put these copies behind Vulkan draw recording on UB2 AOT.
    // The original FEX/desktop/explicit draw-pipe route is unchanged.
    if (ub2_pool_small && Gow3Copy::Enabled()) {
        auto mergeable = item;
        mergeable.merge_contiguous = true;
        Gow3Copy::QueueCopy(mergeable);
        return;
    }
#endif
    if (scheduler.IsRecordingDeferred() && !Gow3Toggle::Disabled(Gow3Toggle::PoolSmallCopies)) {
        scheduler.RecordHostCopy([item] { item.run(item); });
        return;
    }
    Gow3Copy::QueueCopy(item);
}

void BufferCache::ExtendWriteFault(VAddr device_addr) {
    static const u64 window = [] {
        const char* env = std::getenv("GOW3_FAULT_WINDOW");
        const u64 kib = env ? std::strtoull(env, nullptr, 10) : 256;
        return std::bit_ceil(std::clamp<u64>(kib, 4, 1024)) * 1024;
    }();
    if (window <= TRACKER_BYTES_PER_PAGE || Gow3Toggle::Disabled(Gow3Toggle::FaultWindow)) {
        return;
    }
    memory_tracker->ExtendWriteFault(Common::AlignDown(device_addr, window), window);
}

void BufferCache::ReadMemory(VAddr device_addr, u64 size, bool is_write, bool assume_locks) {
    const auto flush_request = [this, device_addr, size, is_write] {
        if (dense_arenas) {
            // Read back from existing backing only; CPU faults must not allocate
            // new dense arenas spanning holes in a guest mapping.
            for (u64 at = device_addr, end = device_addr + size; at < end;) {
                const u64 page = at >> arena_page_bits;
                if (page >= num_arena_pages) break;
                const Buffer* arena = address_space[page];
                const u64 stop = std::min<u64>(end, arena ?
                    arena->cpu_addr + arena->size_bytes : (page + 1) << arena_page_bits);
                if (arena) {
                    TouchDenseArena(arena);
                    DownloadMemory(arena, at, stop - at);
                }
                at = stop;
            }
            if (is_write) memory_tracker->MarkRegionAsCpuModified(device_addr, size);
            return;
        }
        const u32 first_block = device_addr >> block_shift;
        const u32 last_block = (device_addr + size - 1) >> block_shift;
        const auto* arena = GetArena(first_block, last_block);

        // GPU-modified ranges come as many small scattered islands,
        // so the download is widened to a window around the request
        constexpr u64 WindowSize = 512_KB;
        const VAddr arena_end = arena->cpu_addr + arena->size_bytes;
        const VAddr window_start =
            std::max<VAddr>(Common::AlignDown(device_addr, WindowSize), arena->cpu_addr);
        const VAddr window_end = std::min<VAddr>(
            std::max<VAddr>(window_start + WindowSize, device_addr + size), arena_end);
        DownloadMemory(arena, window_start, window_end - window_start);
        if (is_write) {
            memory_tracker->MarkRegionAsCpuModified(device_addr, size);
        }
    };
    if (assume_locks) {
        flush_request();
    } else {
        liverpool->SendCommand<true>(std::move(flush_request));
    }
}

void BufferCache::DownloadMemory(const Buffer* arena, VAddr device_addr, u64 size) {
    boost::container::small_vector<vk::BufferCopy, 1> copies;
    u64 total_size_bytes = 0;
    const VAddr arena_base = arena->cpu_addr;
    memory_tracker->ForEachDownloadRange<false>(device_addr, size, [&](u64 address, u64 size) {
        const auto add_download = [&](VAddr start, VAddr end) {
            const u64 new_offset = start - arena_base;
            const u64 new_size = end - start;
            copies.push_back(vk::BufferCopy{
                .srcOffset = new_offset,
                .dstOffset = total_size_bytes,
                .size = new_size,
            });
            // Align up to avoid cache conflicts
            constexpr u64 align = 64ULL;
            constexpr u64 mask = ~(align - 1ULL);
            total_size_bytes += (new_size + align - 1) & mask;
        };
        gpu_modified_ranges.ForEachInRange(address, size, add_download);
        gpu_modified_ranges.Subtract(address, size);
    });
    if (total_size_bytes == 0) {
        return;
    }
    const auto download = staging_pool.Request(total_size_bytes, VideoCore::MemoryType::HostCached);
    for (auto& copy : copies) {
        copy.dstOffset += download.offset;
    }
    runtime.CopyBuffer(arena, download.buffer, copies);
    scheduler.Finish();

    download.buffer->Invalidate(download.offset, download.size);
    for (const auto& copy : copies) {
        auto* dst_addr = std::bit_cast<u8*>(arena_base + copy.srcOffset);
        memory->TryWriteBacking(dst_addr, download.mapped + (copy.dstOffset - download.offset),
                                copy.size);
    }
    memory_tracker->UnmarkRegionAsGpuModified(device_addr, size);
}

namespace {
// gow3: GOW3_BUFFER_STATS=1 — how buffer bindings reach the GPU, by guest region (256 MiB),
// printed every 5 s: small read-only copies into the stream buffer, arena bindings, and the
// bytes those re-upload after CPU writes. Input for engine-level short paths.
struct BufferStats {
    struct Region {
        u64 stream_count{}, stream_bytes{}, arena_count{}, arena_bytes{}, upload_bytes{};
    };
    std::map<u64, Region> regions;
    /// Hot window: frame of the last binding per 64 KiB block, and the distribution of the
    /// frames between uses (1, 2, 3, 4, 5-8, 9-16, 17+): the ring's reuse distance.
    std::unordered_map<u64, u64> last_use;
    std::array<u64, 7> reuse{};
    std::chrono::steady_clock::time_point window = std::chrono::steady_clock::now();
    u64 calls = 0;
};
/// 256 MiB regions; 1 MiB inside the hot 0x104xxxxxxx window (the engine's frame data).
BufferStats& Stats();
void NoteHotUse(VAddr address, u32 size) {
    if ((address >> 28) != 0x104) {
        return;
    }
    auto& st = Stats();
    const u64 frame = Gow3Stats::gpu_frames.load(std::memory_order_relaxed);
    for (u64 block = address >> 16; block <= (address + size - 1) >> 16; ++block) {
        auto [it, inserted] = st.last_use.try_emplace(block, frame);
        if (!inserted && it->second != frame) {
            const u64 d = frame - it->second;
            ++st.reuse[d <= 4 ? d - 1 : d <= 8 ? 4 : d <= 16 ? 5 : 6];
            it->second = frame;
        }
    }
}
u64 RegionKey(VAddr address) {
    return (address >> 28) == 0x104 ? (address >> 20) | (1ull << 40) : address >> 28;
}
bool BufferStatsEnabled() {
    static const bool enabled = [] {
        const char* value = std::getenv("GOW3_BUFFER_STATS");
        return value && value[0] == '1';
    }();
    return enabled;
}
BufferStats& Stats() {
    static BufferStats stats;
    return stats;
}
void PrintBufferStats() {
    auto& st = Stats();
    if ((++st.calls & 4095) != 0) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    const double seconds = std::chrono::duration<double>(now - st.window).count();
    if (seconds < 5.0) {
        return;
    }
    std::printf("Buffer stats (%.1f s, per second): region, stream copies/bytes, arena bindings, "
                "re-uploaded bytes\n", seconds);
    std::printf("  hot window reuse distance in frames (1,2,3,4,5-8,9-16,17+): %llu %llu %llu %llu "
                "%llu %llu %llu\n",
                (unsigned long long)st.reuse[0], (unsigned long long)st.reuse[1],
                (unsigned long long)st.reuse[2], (unsigned long long)st.reuse[3],
                (unsigned long long)st.reuse[4], (unsigned long long)st.reuse[5],
                (unsigned long long)st.reuse[6]);
    st.reuse = {};
    for (const auto& [region, r] : st.regions) {
        const u64 base = (region >> 40) ? (region & ((1ull << 40) - 1)) << 20 : region << 28;
        if ((region >> 40) && r.stream_bytes + r.upload_bytes < 1e6 * seconds) {
            continue; // quiet MiB of the hot window
        }
        std::printf("  %#012llx: %8.0f copies %8.2f MB, %8.0f arena %8.2f MB bound, %8.2f MB uploads\n",
                    static_cast<unsigned long long>(base), r.stream_count / seconds,
                    r.stream_bytes / seconds / 1e6, r.arena_count / seconds,
                    r.arena_bytes / seconds / 1e6,
                    r.upload_bytes / seconds / 1e6);
    }
    st.regions.clear();
    st.window = now;
}
} // namespace

void BufferCache::NoteStaticUnsafe(VAddr address, u64 size) {
    if (!static_unsafe_windows || !size || address >= Ub2StaticRange::GuestLimit ||
        size > Ub2StaticRange::GuestLimit - address) return;
    const u64 first = address >> Ub2StaticRange::WindowShift;
    const u64 last = (address + size - 1) >> Ub2StaticRange::WindowShift;
    for (u64 w = first; w <= last; ++w)
        static_unsafe_windows[w >> 6].fetch_or(u64{1} << (w & 63), std::memory_order_release);
}
bool BufferCache::StaticUnsafe(VAddr address, u64 size) const {
    if (!static_unsafe_windows || !size || address >= Ub2StaticRange::GuestLimit ||
        size > Ub2StaticRange::GuestLimit - address) return true;
    const u64 first = address >> Ub2StaticRange::WindowShift;
    const u64 last = (address + size - 1) >> Ub2StaticRange::WindowShift;
    for (u64 w = first; w <= last; ++w)
        if (static_unsafe_windows[w >> 6].load(std::memory_order_acquire) & (u64{1} << (w & 63)))
            return true;
    return false;
}

void BufferCache::RememberStaticPages(VAddr address, u32 size, u64 generation, u64 physical) {
    const u64 begin = address & ~u64{4095};
    const u64 end = Common::AlignUp<u64>(address + size, 4096);
    for (u64 page = begin; page < end; page += 4096) {
        static_published[page] = {generation, physical - (address - begin) + page - begin, false};
        const u64 w = page >> Ub2StaticRange::WindowShift;
        static_published_windows[w >> 6] |= u64{1} << (w & 63);
    }
}

void BufferCache::RefreshFormerStaticPages(VAddr address, u64 size) {
#ifdef __ANDROID__
    if (static_published.empty() || !size || address >= Ub2StaticRange::GuestLimit ||
        size > Ub2StaticRange::GuestLimit - address) return;
    const u64 first_window = address >> Ub2StaticRange::WindowShift;
    const u64 last_window = (address + size - 1) >> Ub2StaticRange::WindowShift;
    if (first_window == last_window &&
        !(static_published_windows[first_window >> 6] & (u64{1} << (first_window & 63)))) return;
    const u64 end = address + size;
    for (auto it = static_published.lower_bound(address & ~u64{4095});
         it != static_published.end() && it->first < end; ++it) {
        const u64 page = it->first;
        auto& cert = it->second;
        if (!cert.always_refresh &&
            runtime_memory_static_validate(cert.generation, cert.physical, 4096)) continue;
        // A promoted page may later be consumed by a normal large binding,
        // a texel buffer or DMA rather than TryStaticBuffer. It must not
        // observe an old arena snapshot after a backing write or remap.
        // GPU-owned pages are still authoritative and must NOT be uploaded.
        if (!memory_tracker->IsRegionGpuModified(page, 4096)) {
            memory_tracker->MarkRegionAsCpuModified(page, 4096);
            if (!cert.always_refresh) {
                u64 generation{}, physical{};
                if (runtime_memory_static_certify(page, 4096, &generation, &physical)) {
                    cert = {generation, physical, false};
                } else {
                    // Aliases and bypass writes cannot be tracked by virtual
                    // write protection alone. Keep refreshing CPU-owned data.
                    cert.always_refresh = true;
                    NoteStaticUnsafe(page, 4096);
                }
            }
        }
    }
#else
    (void)address; (void)size;
#endif
}

std::optional<std::pair<const Buffer*, u64>> BufferCache::TryStaticBuffer(VAddr address, u32 size) {
#ifdef __ANDROID__
    static const bool small_enabled=[] {
        const char* opt=std::getenv("GOW3_UB2_SMALL_STATIC");
        return !(opt&&opt[0]=='0');
    }();
    if (static_candidates.empty() || !Ub2StaticRange::Eligible(address,size,
            small_enabled && scheduler.Ub2BindingMemoEnabled())) return std::nullopt;
    const bool small=size<1024;
    // Do not let small dynamic constants pollute the proven large-range table.
    if (small && small_static_candidates.empty()) small_static_candidates.resize(8192);
    auto& table=small?small_static_candidates:static_candidates;
    auto& c=table[Ub2StaticRange::Slot(address,size)&(table.size()-1)];
    const u64 tick = scheduler.CurrentTick();
    if (!Ub2StaticRange::Observe(c, address, size, tick)) return std::nullopt;
    const auto demote = [&] {
        c.demoted = true;
        if (Gow3Stats::enabled) Gow3Stats::ub2_static_demoted.fetch_add(1, std::memory_order_relaxed);
    };
    if (StaticUnsafe(address, size)) {
        demote();
        return std::nullopt;
    }
    const u64 first_block = address >> block_shift;
    const u64 last_block = (address + size - 1) >> block_shift;
    if (c.promoted) {
        // Do not reuse a clean flag after remapping or an untracked backing
        // write. The tracker invalidates on ordinary CPU writes.
        if (!runtime_memory_static_validate(c.generation, c.physical, size) ||
            memory_tracker->IsRegionCpuModified(address, size) ||
            !resident_ranges.Contains(first_block, last_block + 1)) {
            demote();
            return std::nullopt;
        }
        const auto* arena = GetArena(first_block, last_block);
        if (Gow3Stats::enabled) {
            Gow3Stats::ub2_static_hits.fetch_add(1, std::memory_order_relaxed);
            Gow3Stats::ub2_static_saved_bytes.fetch_add(size, std::memory_order_relaxed);
            if (size<1024) {
                Gow3Stats::ub2_small_static_hits.fetch_add(1,std::memory_order_relaxed);
                Gow3Stats::ub2_small_static_bytes.fetch_add(size,std::memory_order_relaxed);
            }
        }
        return std::pair<const Buffer*, u64>{arena, arena->Offset(address)};
    }
    if (!runtime_memory_static_certify(address, size, &c.generation, &c.physical)) {
        demote();
        return std::nullopt;
    }
    // The history cannot be evicted while its data may survive in an arena.
    // Bound it separately from new physical allocations (also covers reuse
    // of pages already resident through other bindings).
    const u64 lo = address & ~u64{4095};
    const u64 hi = Common::AlignUp<u64>(address + size, 4096);
    size_t additional_pages = 0;
    for (u64 page = lo; page < hi; page += 4096)
        additional_pages += !static_published.contains(page);
    if (additional_pages > Ub2StaticRange::MaxTrackedPages - static_published.size()) {
        demote();
        return std::nullopt;
    }
    // Extra physical backing is capped independently of the ordinary arena
    // allocator. Existing resident blocks do not consume the extra budget.
    u64 missing = 0;
    resident_ranges.ForEachGap(first_block, last_block + 1, [&](u64 a, u64 z) {
        missing += (z - a) << block_shift;
    });
    // Reserve most of the existing extra memory/allocation budget for the
    // proven >=1 KiB path. Small ranges may reuse already-resident blocks.
    if (small && missing && (small_static_allocations>=16 ||
            missing>(8ULL<<20)-small_static_extra_bytes)) {
        demote();
        return std::nullopt;
    }
    if (!static_budget.Charge(missing)) {
        demote();
        return std::nullopt;
    }
    if (small && missing) {
        small_static_extra_bytes+=missing;
        ++small_static_allocations;
    }
    const auto* arena = GetArena(first_block, last_block);
    EnsureResident(arena, first_block, last_block);
    // Upload on first promotion, including previously resident CPU-owned
    // pages; never assume that a prior arena binding supplied the same data.
    memory_tracker->MarkRegionAsCpuModified(address, size);
    SynchronizeMemory(arena, address, size, false, false);
    RememberStaticPages(address, size, c.generation, c.physical);
    c.promoted = true;
    if (Gow3Stats::enabled) {
        Gow3Stats::ub2_static_promoted.fetch_add(1, std::memory_order_relaxed);
        Gow3Stats::ub2_static_extra_bytes.store(static_budget.bytes, std::memory_order_relaxed);
    }
    return std::pair<const Buffer*, u64>{arena, arena->Offset(address)};
#else
    (void)address; (void)size;
    return std::nullopt;
#endif
}

std::pair<const Buffer*, u64> BufferCache::ObtainBuffer(VAddr device_addr, u32 size,
                                                        bool is_written, bool is_texel_buffer) {
    texture_cache.ResolveReadbacks(device_addr, size, true, ReadbackSource::BufferObtain);
    if (is_written || is_texel_buffer) NoteStaticUnsafe(device_addr, size);
    const bool stats = BufferStatsEnabled();
    if (stats) {
        PrintBufferStats();
        NoteHotUse(device_addr, size);
    }
    // For read-only buffers use device local stream buffer to reduce renderpass breaks.
    if (!is_written && size <= STREAM_THRESHOLD && !IsRegionGpuModified(device_addr, size)) {
        if (!is_texel_buffer && !static_candidates.empty()) {
            if (auto reuse = TryStaticBuffer(device_addr, size)) return *reuse;
        }
        if (stats) {
            auto& region = Stats().regions[RegionKey(device_addr)];
            ++region.stream_count;
            region.stream_bytes += size;
        }
        // gow3: the guest data is copied on a copy thread, started now; submission and
        // guest-visible fences wait for it (Scheduler::WaitHostCopies).
        if (!stream_buffer.mapped_data.empty() &&
            !Gow3Toggle::Disabled(Gow3Toggle::DeferredStreamCopies)) {
            if (const auto offset = stream_buffer.Reserve(size, instance.UniformMinAlignment())) {
                SmallGuestCopy({
                    .run = &RunGuestCopy,
                    .context = this,
                    .source = device_addr,
                    .destination = reinterpret_cast<u64>(stream_buffer.mapped_data.data() + *offset),
                    .size = size,
                    .extra = reinterpret_cast<u64>(static_cast<Buffer*>(&stream_buffer)),
                });
                return {&stream_buffer, *offset};
            }
        }
        const auto [data, offset] = stream_buffer.Map(size, instance.UniformMinAlignment());
        memory->CopySparseMemory(device_addr, data, size);
        stream_buffer.Commit();
        return {&stream_buffer, offset};
    }
    const u64 first_block = device_addr >> block_shift;
    const u64 last_block = (device_addr + size - 1) >> block_shift;
    const auto* arena = GetArena(first_block, last_block);
    EnsureResident(arena, first_block, last_block);
    const u64 uploaded_before = stats ? Gow3Stats::buffer_upload_bytes.load(std::memory_order_relaxed) : 0;
    SynchronizeMemory(arena, device_addr, size, is_written, is_texel_buffer);
    if (stats) {
        auto& region = Stats().regions[RegionKey(device_addr)];
        ++region.arena_count;
        region.arena_bytes += size;
        region.upload_bytes +=
            Gow3Stats::buffer_upload_bytes.load(std::memory_order_relaxed) - uploaded_before;
    }
    if (is_written) {
        gpu_modified_ranges.Add(device_addr, size);
    }
    return {arena, arena->Offset(device_addr)};
}

std::pair<const Buffer*, u64> BufferCache::ObtainBufferRanges(
    VAddr device_addr, u32 size, std::span<const CopyRange> requested, bool is_written) {
    const auto normalized = NormalizeCopyRanges(size, requested);
    if (!normalized || normalized->empty()) {
        return ObtainBuffer(device_addr, size, is_written);
    }
    // Resolve pending image downloads and stale promoted snapshots before
    // acquiring any page-tracker locks.
    for (auto [offset, length] : *normalized) {
        texture_cache.ResolveReadbacks(device_addr + offset, length, true, ReadbackSource::BufferObtain);
        RefreshFormerStaticPages(device_addr + offset, length);
    }
    const auto* arena = GetArena(device_addr >> block_shift, (device_addr + size - 1) >> block_shift);
    for (auto [offset, length] : *normalized) {
        EnsureResident(arena, (device_addr + offset) >> block_shift,
                       (device_addr + offset + length - 1) >> block_shift);
    }
    boost::container::small_vector<vk::BufferCopy, 4> copies;
    size_t bytes = 0;
    const Buffer* staging = nullptr;
    memory_tracker->ForEachUploadRanges(device_addr, *normalized, is_written,
        [&](u64 address, u64 length) {
            copies.emplace_back(bytes, address, length);
            bytes += length;
        }, [&] { staging = UploadCopies(arena, copies, bytes); });
    if (staging) runtime.CopyBuffer(staging, arena, copies);
    if (is_written) {
        for (auto [offset, length] : *normalized) {
            NoteStaticUnsafe(device_addr + offset, length);
            gpu_modified_ranges.Add(device_addr + offset, length);
        }
    }
    return {arena, arena->Offset(device_addr)};
}

std::pair<const Buffer*, u64> BufferCache::ObtainBufferForImage(VAddr device_addr, u32 size) {
    texture_cache.ResolveReadbacks(device_addr, size, true, ReadbackSource::BufferForImage);
    if (IsRegionGpuModified(device_addr, size)) {
        return ObtainBuffer(device_addr, size, false);
    }
    const auto staging = staging_pool.Request(size, VideoCore::MemoryType::HostUncached,
                                              instance.StorageMinAlignment());
    if (!Gow3Toggle::Disabled(Gow3Toggle::DeferredUploads)) {
        // gow3: texture data is copied on the copy threads (streaming: 100+ MB per frame);
        // the upload reads the staging only after submission, which waits for the copies.
        constexpr u64 Chunk = 1_MB;
        for (u64 offset = 0; offset < staging.size; offset += Chunk) {
            const Gow3Copy::Item item{
                .run = &RunGuestCopy,
                .context = this,
                .source = device_addr + offset,
                .destination = reinterpret_cast<u64>(staging.mapped + offset),
                .size = std::min(Chunk, staging.size - offset),
                .extra = reinterpret_cast<u64>(staging.buffer),
            };
            if (staging.size < Chunk) {
                SmallGuestCopy(item);
            } else {
                Gow3Copy::Async([item] { item.run(item); });
            }
        }
        return {staging.buffer, staging.offset};
    }
    memory->CopySparseMemory(device_addr, staging.mapped, staging.size);
    staging.Flush();
    return {staging.buffer, staging.offset};
}

bool BufferCache::IsRegionCpuModified(VAddr addr, size_t size) {
    return memory_tracker->IsRegionCpuModified(addr, size);
}

bool BufferCache::IsRegionGpuModified(VAddr addr, size_t size) {
    return memory_tracker->IsRegionGpuModified(addr, size);
}

void BufferCache::ProcessFaultBuffer() {
    fault_manager->ProcessFaultBuffer();
}

int BufferCache::CaptureCheckpointBuffers(ThorCheckpointBufferSink capture, void* context,
                                          u64 budget) {
    std::vector<ThorVulkanBufferRange> sources;
    std::vector<ThorGuestWriteRange> destinations;
    u64 bytes = 0;
    bool invalid = false;
    gpu_modified_ranges.ForEach([&](VAddr start, VAddr end) {
        if (invalid) return;
        if (start >= end || end > (u64{1} << ADDRESS_SPACE_BITS) ||
            !resident_ranges.Contains(start >> block_shift, ((end - 1) >> block_shift) + 1)) {
            invalid = true;
            return;
        }
        // The cache's byte intervals cannot recover ordering when a CPU
        // writer and an arena both own stale versions of the same page.
        VAddr tracked = start;
        memory_tracker->ForEachDownloadRange<false>(start, end - start, [&](VAddr addr, u64 size) {
            if (addr <= tracked) tracked = std::max(tracked, std::min(end, addr + size));
        });
        if (tracked != end || memory_tracker->IsRegionCpuModified(start, end - start)) {
            invalid = true;
            return;
        }
        for (VAddr at = start; at < end;) {
            const Buffer* arena = address_space[at >> arena_page_bits];
            if (!arena || at < arena->cpu_addr || at - arena->cpu_addr >= arena->size_bytes) {
                invalid = true;
                return;
            }
            const u64 offset = at - arena->cpu_addr;
            const u64 size = std::min(end - at, arena->size_bytes - offset);
            if (((offset | size) & 3) || size > budget - bytes ||
                sources.size() == THOR_VK_BUFFER_RANGES_MAX) {
                invalid = true;
                return;
            }
            sources.push_back({static_cast<VkBuffer>(arena->Handle()), arena->size_bytes, offset, size});
            destinations.push_back({at, size});
            bytes += size;
            at += size;
        }
    });
    if (invalid) return -1;
    if (sources.empty()) return capture(context, nullptr, 0, nullptr, 0);
    const ThorVulkanContext vulkan = {
        .device = static_cast<VkDevice>(instance.GetDevice()),
        .queue = static_cast<VkQueue>(instance.GetGraphicsQueue()),
        .queue_family = instance.GetGraphicsQueueFamilyIndex(),
        .memory = static_cast<const VkPhysicalDeviceMemoryProperties&>(instance.GetMemoryProperties()),
        .load = VULKAN_HPP_DEFAULT_DISPATCHER.vkGetDeviceProcAddr,
    };
    struct Delivery {
        ThorCheckpointBufferSink sink;
        void* context;
        const std::vector<ThorGuestWriteRange>& ranges;
    } delivery{capture, context, destinations};
    return thor_vulkan_checkpoint_collect_buffers(&vulkan, sources.data(), sources.size(), budget,
        [](void* opaque, const void* data, size_t size) {
            const auto& target = *static_cast<Delivery*>(opaque);
            return target.sink(target.context, target.ranges.data(), target.ranges.size(), data, size);
        }, &delivery);
}

void BufferCache::SynchronizeDmaBuffers() {
    for (const auto& range : resident_ranges) {
        const u64 page = range.start >> (arena_page_bits - block_shift);
        const VAddr device_addr = range.start << block_shift;
        const u64 size = (range.end - range.start) << block_shift;
        if (dense_arenas) TouchDenseArena(address_space[page]);
        SynchronizeMemory(address_space[page], device_addr, size, false, false);
    }
}

// Ported from TLOU's tested KGSL dense path, commit 9672d428.
// Stable Buffer objects outlive recorded handles. Every merged page is
// remapped to the same replacement, and resident GPU contents are copied
// before BDA entries are rewritten. The sparse path below is unchanged.
void BufferCache::TouchDenseArena(const Buffer* arena) {
    if (!arena) return;
    const u64 tick = scheduler.CurrentTick();
    if (dense_touch.ShouldTouch(arena, dense_epoch, tick))
        dense_use[arena] = {dense_epoch, tick};
}
void BufferCache::RetireDenseArena(const Buffer* arena) {
    dense_touch.Forget(arena);
    dense_use.erase(arena);
    retired_dense.push_back({const_cast<Buffer*>(arena), scheduler.CurrentTick() + 2});
}
const Buffer* BufferCache::CurrentDenseBuffer(const Buffer* buffer, u64& offset) const {
    if (!dense_arenas || !buffer) return buffer;
    for (const auto& retired : retired_dense) {
        if (retired.buffer != buffer) continue;
        const u64 addr = buffer->cpu_addr + offset;
        const auto* current = address_space[addr >> arena_page_bits];
        ASSERT_MSG(current, "Dense binding has no active replacement");
        offset = addr - current->cpu_addr;
        return current;
    }
    return buffer;
}
bool BufferCache::RefreshDenseHandle(vk::Buffer& handle, u64& offset) const {
    if (!dense_arenas || !handle) return false;
    for (const auto& retired : retired_dense) {
        if (retired.buffer->Handle() != handle) continue;
        const u64 addr = retired.buffer->cpu_addr + offset;
        const auto* current = address_space[addr >> arena_page_bits];
        ASSERT_MSG(current, "Dense binding has no active replacement");
        offset = addr - current->cpu_addr;
        handle = current->Handle();
        return true;
    }
    return false;
}

const Buffer* BufferCache::GetDenseArena(u64 first_block, u64 last_block) {
    const u64 first_page = first_block >> blocks_per_arena_page_shift;
    const u64 last_page = last_block >> blocks_per_arena_page_shift;
    ASSERT_MSG(first_page <= last_page && last_page < num_arena_pages,
               "Dense guest buffer outside address space");
    const auto* existing = address_space[first_page];
    if (existing && (last_page << arena_page_bits) < existing->cpu_addr + existing->size_bytes) {
        TouchDenseArena(existing);
        return existing;
    }
    const auto span = DenseArenaPolicy::Expand(first_page, last_page + 1, num_arena_pages,
        [&](u64 page) {
            const auto* old = address_space[page];
            return old ? DenseArenaPolicy::Span{old->cpu_addr >> arena_page_bits,
                (old->cpu_addr + old->size_bytes) >> arena_page_bits} : DenseArenaPolicy::Span{};
        });
    ASSERT_MSG(span.end > span.begin, "Invalid dense arena extent");
    const u64 base = span.begin << arena_page_bits;
    const u64 bytes = (span.end - span.begin) << arena_page_bits;
    ASSERT_MSG(bytes <= instance.GetMaxBufferSize(), "Dense merged range exceeds maxBufferSize");
    std::vector<const Buffer*> old_arenas;
    for (u64 page = span.begin; page < span.end; ++page) {
        const auto* old = address_space[page];
        if (old && std::ranges::find(old_arenas, old) == old_arenas.end())
            old_arenas.push_back(old);
    }
    auto* result = &arenas.emplace_back(instance, base, bytes, MemoryType::HostUncached);
    dense_bytes += bytes;
    const u64 lo = base >> block_shift;
    const u64 hi = (base + bytes) >> block_shift;
    std::vector<std::pair<u64,u64>> moved;
    struct Source { const Buffer* buffer; std::vector<vk::BufferCopy> copies; };
    std::vector<Source> sources;
    resident_ranges.ForEachInRange(lo, hi, [&](const Backing& backing) {
        u64 start = std::max(lo, backing.start);
        const u64 end = std::min(hi, backing.end);
        while (start < end) {
            const u64 address = start << block_shift;
            const Buffer* old = address_space[address >> arena_page_bits];
            ASSERT_MSG(old && old != result, "Missing old dense arena");
            const u64 stop = std::min(end, (old->cpu_addr + old->size_bytes) >> block_shift);
            ASSERT_MSG(stop > start, "Invalid dense migration extent");
            auto it = std::ranges::find_if(sources, [old](const Source& src) { return src.buffer == old; });
            if (it == sources.end()) {
                sources.push_back({old, {}});
                it = std::prev(sources.end());
            }
            it->copies.push_back({.srcOffset = address - old->cpu_addr,
                                  .dstOffset = address - base,
                                  .size = (stop - start) << block_shift});
            moved.emplace_back(start, stop);
            start = stop;
        }
    });
    for (const auto& src : sources) runtime.CopyBuffer(src.buffer, result, src.copies);
    resident_ranges.Remove(lo, hi, [this](const Backing& old, u64 a, u64 z) {
        return Backing{{a, z}, old.memory, old.offset + ((a - old.start) << block_shift)};
    });
    for (u64 page = span.begin; page < span.end; ++page) address_space[page] = result;
    for (auto [a,z] : moved) EnsureResident(result, a, z - 1);
    for (const auto* old : old_arenas) RetireDenseArena(old);
    TouchDenseArena(result);
    if (!old_arenas.empty())
        std::printf("UB2_DENSE_MERGE old=%zu pages=%llu resident_ranges=%zu allocated_mib=%llu\n",
                    old_arenas.size(), (unsigned long long)(span.end - span.begin),
                    moved.size(), (unsigned long long)(dense_bytes >> 20));
    return result;
}

void BufferCache::ReclaimDenseArenas() {
    if (!dense_arenas) return;
    // The retired handles are still referenced by submitted commands and may
    // be referenced by the current recording. Release only after the signal.
    for (auto it = retired_dense.begin(); it != retired_dense.end();) {
        if (!scheduler.IsFree(it->release_tick)) { ++it; continue; }
        auto* old = it->buffer;
        dense_bytes -= old->size_bytes;
        old->buffer.Destroy();
        old->mapped_data = {};
        it = retired_dense.erase(it);
    }
    const auto now = std::chrono::steady_clock::now();
    if (now < dense_next_reclaim) return;
    dense_next_reclaim = now + std::chrono::seconds(2);
    ++dense_epoch;
    if (dense_bytes <= dense_limit) return;
    u64 scheduled = 0;
    unsigned evicted = 0;
    for (auto it = dense_use.begin(); it != dense_use.end() && evicted < 4;) {
        const Buffer* arena = it->first;
        const auto use = it->second;
        ++it;
        if (dense_epoch - use.epoch < dense_reclaim_age || !scheduler.IsFree(use.tick)) continue;
        const u64 base = arena->cpu_addr, bytes = arena->size_bytes;
        if (gpu_modified_ranges.Intersects(base, bytes) ||
            memory_tracker->IsRegionGpuModified(base, bytes)) continue;
        const u64 lo = base >> block_shift, hi = (base + bytes) >> block_shift;
        // The guest still owns the exact bytes. Forget residency, invalidate
        // BDA entries, and force a re-upload when the arena is next needed.
        resident_ranges.Remove(lo, hi, [this](const Backing& old, u64 a, u64 z) {
            return Backing{{a, z}, old.memory, old.offset + ((a - old.start) << block_shift)};
        });
        memory_tracker->MarkRegionAsCpuModified(base, bytes);
        runtime.FillBuffer(bda_pagetable_buffer.get(), lo * sizeof(vk::DeviceAddress),
                           (hi - lo) * sizeof(vk::DeviceAddress), 0);
        for (u64 page = base >> arena_page_bits; page < (base + bytes) >> arena_page_bits; ++page) {
            ASSERT_MSG(address_space[page] == arena, "Dense eviction lost page owner");
            address_space[page] = nullptr;
        }
        RetireDenseArena(arena);
        scheduled += bytes;
        ++evicted;
        if (dense_bytes - scheduled <= dense_limit - dense_limit / 8) break;
    }
    std::printf("UB2_DENSE_RECLAIM allocated_mib=%llu active=%zu retired=%zu evicted=%u reclaim_mib=%llu\n",
                (unsigned long long)(dense_bytes >> 20), dense_use.size(),
                retired_dense.size(), evicted, (unsigned long long)(scheduled >> 20));
}

const Buffer* BufferCache::GetArena(u64 first_block, u64 last_block) {
    if (dense_arenas) return GetDenseArena(first_block, last_block);
    const u64 first_page = first_block >> blocks_per_arena_page_shift;
    const u64 last_page = last_block >> blocks_per_arena_page_shift;
    ASSERT_MSG(last_page - first_page <= 1,
               "Buffer request cannot span more than two VA arena pages");

    const auto* first_arena = address_space[first_page];
    const auto* last_arena = address_space[last_page];
    if (first_arena == last_arena) {
        if (!first_arena) {
            const u64 base_block = Common::AlignDownPow2<u64>(first_block, blocks_per_arena_page);
            const u64 num_pages = last_page - first_page + 1;
            const auto* new_arena =
                &arenas.emplace_back(instance, base_block << block_shift,
                                     num_pages << arena_page_bits, MemoryType::Sparse);
            address_space[first_page] = new_arena;
            address_space[last_page] = new_arena;
        }
        return address_space[first_page];
    }

    LOG_WARNING(Render, "Migrating arena");

    const u64 first_addr = first_arena ? first_arena->cpu_addr : (first_page << arena_page_bits);
    const u64 first_size = first_arena ? first_arena->size_bytes : arena_page_size;
    const u64 last_size = last_arena ? last_arena->size_bytes : arena_page_size;

    const u64 base_block = first_addr >> block_shift;
    const u64 total_size = first_size + last_size;
    const u64 end_block = (first_addr + total_size) >> block_shift;
    auto* new_arena = &arenas.emplace_back(instance, first_addr, total_size, MemoryType::Sparse);
    auto* bind = BindsForArena(new_arena);
    resident_ranges.ForEachInRange(base_block, end_block, [&](const Backing& backing) {
        const u64 start = std::max(base_block, backing.start);
        const u64 end = std::min(end_block, backing.end);
        bind->binds.push_back(vk::SparseMemoryBind{
            .resourceOffset = (start - base_block) << block_shift,
            .size = (end - start) << block_shift,
            .memory = backing.memory,
            .memoryOffset = backing.offset + ((start - backing.start) << block_shift),
        });
    });

    u64 base_page = first_addr >> arena_page_bits;
    for (u32 page = 0; page < (first_size >> arena_page_bits); ++page) {
        address_space[base_page + page] = new_arena;
    }
    base_page = last_page;
    for (u32 page = 0; page < (last_size >> arena_page_bits); ++page) {
        address_space[base_page + page] = new_arena;
    }
    return new_arena;
}

void BufferCache::EnsureResident(const Buffer* arena, u64 first_block, u64 last_block) {
    if (dense_arenas) {
        if (resident_ranges.Contains(first_block, last_block + 1)) return;
        IntervalList missing;
        u64 count = 0;
        resident_ranges.ForEachGap(first_block, last_block + 1, [&](u64 a, u64 z) {
            missing.Add({a,z});
            count += z - a;
        });
        if (!count) return;
        VmaAllocationInfo allocation{};
        vmaGetAllocationInfo(instance.GetAllocator(), arena->buffer.allocation, &allocation);
        ASSERT_MSG(allocation.deviceMemory, "Dense arena missing VMA backing");
        const auto staging = staging_pool.Request(count * sizeof(vk::DeviceAddress), MemoryType::HostUncached);
        auto* addresses = reinterpret_cast<vk::DeviceAddress*>(staging.mapped);
        boost::container::small_vector<vk::BufferCopy, 8> copies;
        u64 cursor = staging.offset;
        for (const auto& range : missing) {
            const u64 offset = (range.start << block_shift) - arena->cpu_addr;
            resident_ranges.Add(Backing{{range.start, range.end},
                vk::DeviceMemory{allocation.deviceMemory}, offset});
            for (u64 block = range.start; block < range.end; ++block)
                *addresses++ = arena->BufferDeviceAddress() + ((block << block_shift) - arena->cpu_addr);
            const u64 bytes = (range.end - range.start) * sizeof(vk::DeviceAddress);
            copies.push_back({cursor, range.start * sizeof(vk::DeviceAddress), bytes});
            cursor += bytes;
        }
        staging.Flush();
        runtime.CopyBuffer(staging.buffer, bda_pagetable_buffer.get(), copies);
        return;
    }
    u32 resident_blocks{};
    IntervalList bind_ranges;
    resident_ranges.ForEachGap(first_block, last_block + 1, [&](u64 start, u64 end) {
        resident_blocks += end - start;
        bind_ranges.Add({start, end});
    });

    if (bind_ranges.Empty()) {
        return;
    }
    Gow3Stats::Timer timer{Gow3Stats::t_resident};

    const vk::MemoryAllocateInfo alloc_info = {
        .allocationSize = resident_blocks << block_shift,
        .memoryTypeIndex = arena_memory_type_index,
    };
    const auto device_memory = Vulkan::Check(instance.GetDevice().allocateMemory(alloc_info));

    boost::container::small_vector<vk::BufferCopy, 8> copies;
    const auto staging =
        staging_pool.Request(resident_blocks * sizeof(vk::DeviceAddress), MemoryType::HostUncached);

    u64 memory_offset{};
    ArenaBinds* binds = BindsForArena(arena);
    auto* bda_addrs = reinterpret_cast<vk::DeviceAddress*>(staging.mapped);
    u64 offset = staging.offset;
    for (const auto& range : bind_ranges) {
        Backing backing;
        backing.start = range.start;
        backing.end = range.end;
        backing.memory = device_memory;
        backing.offset = memory_offset;
        resident_ranges.Add(backing);

        LOG_INFO(Render, "Making range start={}, end={} resident", backing.start, backing.end);

        const auto& bind = binds->binds.emplace_back(vk::SparseMemoryBind{
            .resourceOffset = (range.start << block_shift) - arena->cpu_addr,
            .size = (range.end - range.start) << block_shift,
            .memory = device_memory,
            .memoryOffset = memory_offset,
        });
        memory_offset += bind.size;

        for (u32 block = 0; block < bind.size; block += block_size) {
            *(bda_addrs++) = arena->BufferDeviceAddress() + bind.resourceOffset + block;
        }
        const u64 copy_size = (backing.end - backing.start) * sizeof(vk::DeviceAddress);
        copies.emplace_back(offset, backing.start * sizeof(vk::DeviceAddress), copy_size);
        offset += copy_size;
    }

    staging.Flush();
    runtime.CopyBuffer(staging.buffer, bda_pagetable_buffer.get(), copies);
}

bool BufferCache::SynchronizeMemory(const Buffer* arena, VAddr device_addr, u32 size,
                                    bool is_written, bool is_texel_buffer) {
    RefreshFormerStaticPages(device_addr, size);
    boost::container::small_vector<vk::BufferCopy, 4> copies;
    size_t total_size_bytes{};
    const Buffer* src_buffer{};
    memory_tracker->ForEachUploadRange(
        device_addr, size, is_written,
        [&](u64 addr, u64 size) {
            copies.emplace_back(total_size_bytes, addr, size);
            total_size_bytes += size;
        },
        [&] { src_buffer = UploadCopies(arena, copies, total_size_bytes); });

    if (src_buffer) {
        runtime.CopyBuffer(src_buffer, arena, copies);
    }
    if (is_texel_buffer && !is_written) {
        return SynchronizeMemoryFromImage(arena, device_addr, size);
    }
    return false;
}

const Buffer* BufferCache::UploadCopies(const Buffer* arena, std::span<vk::BufferCopy> copies,
                                        size_t total_size_bytes) {
    if (copies.empty()) {
        return nullptr;
    }
    // Resolve before launching host copies: a copy-thread fault could deadlock submission.
    for (const auto& copy : copies) {
        texture_cache.ResolveReadbacks(copy.dstOffset, copy.size, true, ReadbackSource::BufferUpload);
    }
    Gow3Stats::buffer_upload_bytes.fetch_add(total_size_bytes, std::memory_order_relaxed);
    const auto staging = staging_pool.Request(total_size_bytes, MemoryType::HostUncached);
    // gow3: the guest memory is copied into staging on the copy threads, started now in
    // groups of about 1 MiB; submission and guest-visible fences wait for them
    // (Scheduler::WaitHostCopies).
    if (!Gow3Toggle::Disabled(Gow3Toggle::DeferredUploads) && total_size_bytes < 1_MB) {
        // Small uploads join the calling thread's batch.
        for (auto& copy : copies) {
            SmallGuestCopy({
                .run = &RunGuestCopy,
                .context = this,
                .source = copy.dstOffset,
                .destination = reinterpret_cast<u64>(staging.mapped + copy.srcOffset),
                .size = copy.size,
                .extra = reinterpret_cast<u64>(staging.buffer),
            });
            copy.srcOffset += staging.offset;
            copy.dstOffset -= arena->cpu_addr;
        }
        return staging.buffer;
    }
    if (!Gow3Toggle::Disabled(Gow3Toggle::DeferredUploads)) {
        struct HostCopy {
            VAddr source;
            u8* destination;
            u64 size;
        };
        using Group = boost::container::small_vector<HostCopy, 8>;
        auto group = std::make_shared<Group>();
        u64 group_bytes = 0;
        const auto launch = [&] {
            Gow3Copy::Async([group, memory = memory, staging] {
                for (const auto& copy : *group) {
                    memory->CopySparseMemory(copy.source, copy.destination, copy.size);
                }
                staging.Flush();
            });
        };
        for (auto& copy : copies) {
            group->push_back({copy.dstOffset, staging.mapped + copy.srcOffset, copy.size});
            group_bytes += copy.size;
            copy.srcOffset += staging.offset;
            copy.dstOffset -= arena->cpu_addr;
            if (group_bytes >= 1_MB) {
                launch();
                group = std::make_shared<Group>();
                group_bytes = 0;
            }
        }
        if (!group->empty()) {
            launch();
        }
        return staging.buffer;
    }
    const auto copy = [&](std::size_t i) {
        memory->CopySparseMemory(copies[i].dstOffset, staging.mapped + copies[i].srcOffset,
                                 copies[i].size);
    };
    if (total_size_bytes >= 2_MB && copies.size() > 1) {
        Gow3Copy::ParallelFor(copies.size(), copy);
    } else {
        for (std::size_t i = 0; i < copies.size(); ++i) {
            copy(i);
        }
    }
    for (auto& copy : copies) {
        copy.srcOffset += staging.offset;
        copy.dstOffset -= arena->cpu_addr;
    }
    staging.Flush();
    return staging.buffer;
}

bool BufferCache::SynchronizeMemoryFromImage(const Buffer* arena, VAddr device_addr, u32 size) {
    if (auto type = texture_cache.IsMeta(device_addr)) {
        if (*type == TextureCache::MetaType::HTile) {
            static constexpr u32 ZmaskUncompressed = 0xf;
            runtime.FillBuffer(arena, arena->Offset(device_addr), size, ZmaskUncompressed);
            return true;
        } else {
            LOG_WARNING(Render_Vulkan, "Unhandled metadata type {}", magic_enum::enum_name(*type));
        }
    }
    // gow3: most texel buffers alias no image; remember misses until images change.
    const u64 generation = texture_cache.RegistryGeneration();
    auto& miss = image_miss_cache[((device_addr >> 6) ^ size * 0x9E3779B1u) % image_miss_cache.size()];
    if (miss.address == device_addr && miss.size == size && miss.generation == generation &&
        !Gow3Toggle::Disabled(Gow3Toggle::TextureBindingMemo)) {
        return false;
    }
    const ImageId image_id = texture_cache.FindImageFromRange(device_addr, size);
    if (!image_id) {
        miss = {device_addr, size, generation};
        return false;
    }
    // gow3: the lookups above only read what the texture binding helper leaves alone; the
    // copy below changes image state, so the helper finishes first.
    runtime.BeforeImageAccess();
    Image& image = texture_cache.GetImage(image_id);
    ASSERT_MSG(device_addr == image.info.guest_address,
               "Texel buffer aliases image subresources {:x} : {:x}", device_addr,
               image.info.guest_address);
    const u64 arena_offset = arena->Offset(device_addr);
    boost::container::small_vector<vk::BufferImageCopy, 8> buffer_copies;
    for (u32 mip = 0; mip < image.info.resources.levels; mip++) {
        const auto& mip_info = image.info.mips_layout[mip];
        const u32 width = std::max(image.info.size.width >> mip, 1u);
        const u32 height = std::max(image.info.size.height >> mip, 1u);
        const u32 depth = std::max(image.info.size.depth >> mip, 1u);
        if (arena_offset + mip_info.offset + mip_info.size > arena->size_bytes) {
            break;
        }
        buffer_copies.push_back(vk::BufferImageCopy{
            .bufferOffset = mip_info.offset,
            .bufferRowLength = mip_info.pitch,
            .bufferImageHeight = mip_info.height,
            .imageSubresource{
                .aspectMask = image.aspect_mask & ~vk::ImageAspectFlagBits::eStencil,
                .mipLevel = mip,
                .baseArrayLayer = 0,
                .layerCount = image.info.resources.layers,
            },
            .imageOffset = {0, 0, 0},
            .imageExtent = {width, height, depth},
        });
    }
    if (buffer_copies.empty()) {
        return false;
    }
    auto& tile_manager = texture_cache.GetTileManager();
    tile_manager.TileImage(image, buffer_copies, arena, arena_offset);
    return true;
}

void BufferCache::SubmitPendingArenaBinds(Vulkan::SubmitInfo& info) {
    if (dense_arenas) {
        ASSERT_MSG(pending_binds.empty(), "Dense backend queued a sparse bind");
        return;
    }
    if (pending_binds.empty()) {
        return;
    }

    std::vector<vk::SparseBufferMemoryBindInfo> buffer_binds;
    buffer_binds.reserve(pending_binds.size());

    for (const auto& binds : pending_binds) {
        buffer_binds.emplace_back(vk::SparseBufferMemoryBindInfo{
            .buffer = binds.arena->Handle(),
            .bindCount = static_cast<u32>(binds.binds.size()),
            .pBinds = binds.binds.data(),
        });
    }

    const u64 signal_tick = memory_semaphore.NextTick();
    const auto signal_sema = memory_semaphore.Handle();

    const vk::TimelineSemaphoreSubmitInfo timeline_si = {
        .signalSemaphoreValueCount = 1u,
        .pSignalSemaphoreValues = &signal_tick,
    };

    const vk::BindSparseInfo sparse_info = {
        .pNext = &timeline_si,
        .bufferBindCount = static_cast<u32>(buffer_binds.size()),
        .pBufferBinds = buffer_binds.data(),
        .signalSemaphoreCount = 1u,
        .pSignalSemaphores = &signal_sema,
    };

    info.AddWait(signal_sema, signal_tick);
    auto submit_result = instance.GetSparseQueue().bindSparse(sparse_info);
    ASSERT_MSG(submit_result != vk::Result::eErrorDeviceLost, "Device lost during submit");

    pending_binds.clear();
}

} // namespace VideoCore
