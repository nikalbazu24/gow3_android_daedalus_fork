/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Included by runtime_memory.c to share its private allocator and mapping table. */
#include "thor_memory_checkpoint.h"

_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "Thor checkpoint format is little-endian");

#define CHECKPOINT_VMA_LIMIT 16384
static const unsigned char checkpoint_magic[8] = {'T', 'H', 'O', 'R', 'M', 'E', 'M', '1'};

typedef struct {
    Block blocks[LIMIT];
    Vma *regions;
    size_t block_count;
    size_t region_count;
    uint64_t direct_bytes;
    uint64_t flex_bytes;
    uint64_t flex_pages[FLEX_SPAN/PAGE/64];
} CheckpointLayout;

static int checkpoint_block_order(const void *left, const void *right) {
    uint64_t a = ((const Block *)left)->start;
    uint64_t b = ((const Block *)right)->start;
    return (a > b) - (a < b);
}

static int checkpoint_direct_covered(const CheckpointLayout *layout, uint64_t start, uint64_t end) {
    size_t lo = 0, hi = layout->block_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        Block block = layout->blocks[mid];
        if (block.start + block.size <= start) lo = mid + 1;
        else hi = mid;
    }
    while (start < end && lo < layout->block_count) {
        Block block = layout->blocks[lo++];
        if (block.start > start) return 0;
        start = block.start + block.size;
    }
    return start >= end;
}

static int checkpoint_validate(CheckpointLayout *layout, uint64_t budget) {
    qsort(layout->blocks, layout->block_count, sizeof(Block), checkpoint_block_order);
    uint64_t physical_end = 0;
    for (size_t i = 0; i < layout->block_count; ++i) {
        const Block *block = &layout->blocks[i];
        if (block->start < physical_end || block->start >= POOL_SIZE || block->start % PAGE ||
            !block->size || block->size % PAGE || block->size > POOL_SIZE - block->start ||
            block->type < 0 || block->type > 10) {
            return -1;
        }
        physical_end = block->start + block->size;
        layout->direct_bytes += block->size;
    }

    uintptr_t end = USER_MIN;
    for (size_t i = 0; i < layout->region_count; ++i) {
        Vma v = layout->regions[i];
        // The prototype supports data only. No low host mappings or executable pages.
        if (v.start < end || v.start >= v.end || v.end > USER_MAX || v.start % PAGE ||
            v.end % PAGE || v.phys % PAGE || (v.prot & ~0x33) || v.type < 0 || v.type > 10) {
            return -1;
        }
        end = v.end;
        uint64_t length = v.end - v.start;
        switch (v.kind) {
        case KIND_RESERVED:
            if (v.prot || v.phys || v.type) return -1;
            break;
        case KIND_DIRECT:
            if (v.phys >= POOL_SIZE || length > POOL_SIZE - v.phys ||
                !checkpoint_direct_covered(layout, v.phys, v.phys + length)) return -1;
            break;
        case KIND_FLEXIBLE:
            if (v.phys < POOL_SIZE || v.phys >= POOL_SIZE + FLEX_SPAN ||
                length > POOL_SIZE + FLEX_SPAN - v.phys || length > FLEXIBLE_SIZE - layout->flex_bytes) {
                return -1;
            }
            layout->flex_bytes += length;
            for (uint64_t page = (v.phys - POOL_SIZE) / PAGE, n = length / PAGE; n; ++page, --n) {
                uint64_t bit = UINT64_C(1) << (page % 64);
                if (layout->flex_pages[page / 64] & bit) return -1;
                layout->flex_pages[page / 64] |= bit;
            }
            break;
        default:
            return -1;
        }
    }

    // Magic plus five 64-bit header words, three words per block and six per region.
    uint64_t overhead = 8 * (6 + 3 * layout->block_count + 6 * layout->region_count);
    return overhead <= budget && layout->direct_bytes + layout->flex_bytes <= budget - overhead ? 0 : -1;
}

static int checkpoint_write_index(FILE *output, const CheckpointLayout *layout) {
    const uint64_t header[] = {POOL_SIZE, PAGE, layout->block_count, layout->region_count,
                              layout->direct_bytes + layout->flex_bytes};
    if (fwrite(checkpoint_magic, sizeof(checkpoint_magic), 1, output) != 1 ||
        fwrite(header, sizeof(header), 1, output) != 1) return -1;
    for (size_t i = 0; i < layout->block_count; ++i) {
        Block block = layout->blocks[i];
        const uint64_t fields[] = {block.start, block.size, (uint64_t)block.type};
        if (fwrite(fields, sizeof(fields), 1, output) != 1) return -1;
    }
    for (size_t i = 0; i < layout->region_count; ++i) {
        Vma v = layout->regions[i];
        const uint64_t fields[] = {v.start, v.end, (uint64_t)v.kind, (uint64_t)v.prot,
                                   (uint64_t)v.type, v.phys};
        if (fwrite(fields, sizeof(fields), 1, output) != 1) return -1;
    }
    return 0;
}

static int checkpoint_read_index(FILE *input, CheckpointLayout *layout, uint64_t budget) {
    unsigned char magic[sizeof(checkpoint_magic)];
    uint64_t header[5];
    if (fread(magic, sizeof(magic), 1, input) != 1 || memcmp(magic, checkpoint_magic, sizeof(magic)) ||
        fread(header, sizeof(header), 1, input) != 1 || header[0] != POOL_SIZE || header[1] != PAGE ||
        header[2] > LIMIT || header[3] > CHECKPOINT_VMA_LIMIT || header[4] > budget) return -1;
    layout->block_count = (size_t)header[2];
    layout->region_count = (size_t)header[3];
    if (layout->region_count) {
        layout->regions = calloc(layout->region_count, sizeof(Vma));
        if (!layout->regions) return -1;
    }
    uint64_t previous_block = 0;
    for (size_t i = 0; i < layout->block_count; ++i) {
        uint64_t fields[3];
        if (fread(fields, sizeof(fields), 1, input) != 1 || fields[2] > 10 ||
            (i && fields[0] <= previous_block)) return -1;
        previous_block = fields[0];
        layout->blocks[i] = (Block){fields[0], fields[1], (int)fields[2], 1};
    }
    for (size_t i = 0; i < layout->region_count; ++i) {
        uint64_t fields[6];
        if (fread(fields, sizeof(fields), 1, input) != 1 || fields[0] > UINTPTR_MAX ||
            fields[1] > UINTPTR_MAX || fields[2] < KIND_RESERVED || fields[2] > KIND_FLEXIBLE ||
            fields[3] > 0x33 || fields[4] > 10) return -1;
        layout->regions[i] = (Vma){(uintptr_t)fields[0], (uintptr_t)fields[1],
                                  (int)fields[2], (int)fields[3], (int)fields[4], fields[5]};
    }
    if (checkpoint_validate(layout, budget)) return -1;
    return layout->direct_bytes + layout->flex_bytes == header[4] ? 0 : -1;
}

typedef struct {
    uint64_t start, end;
    const unsigned char *bytes;
} CheckpointOverlay;

typedef struct {
    const ThorGuestWriteRange *ranges;
    size_t count;
    const unsigned char *bytes;
    size_t length;
} CheckpointGpuWrites;

typedef struct {
    CheckpointOverlay *parts;
    size_t count;
} CheckpointPayload;

static int checkpoint_overlay_order(const void *left, const void *right) {
    const uint64_t a = ((const CheckpointOverlay *)left)->start;
    const uint64_t b = ((const CheckpointOverlay *)right)->start;
    return (a > b) - (a < b);
}

static int checkpoint_plan_overlay(const CheckpointGpuWrites *writes, CheckpointPayload *payload) {
    if (!writes || (!writes->count && !writes->length)) return 0;
    if (!writes->ranges || !writes->bytes || !writes->count || writes->count > CHECKPOINT_VMA_LIMIT)
        return -1;
    // Disjoint writes can split once per touched VMA boundary.
    const size_t capacity = writes->count + vma_count;
    payload->parts = calloc(capacity, sizeof(*payload->parts));
    if (!payload->parts) return -1;

    size_t offset = 0;
    for (size_t n = 0; n < writes->count; ++n) {
        const ThorGuestWriteRange range = writes->ranges[n];
        if (!range.size || range.size > writes->length - offset || range.address < USER_MIN ||
            range.address >= USER_MAX || range.size > USER_MAX - range.address) return -1;
        const uintptr_t end = range.address + range.size;
        for (uintptr_t at = range.address; at < end;) {
            const size_t index = vma_index(at);
            if (index == vma_count || vmas[index].start > at || vmas[index].kind == KIND_RESERVED ||
                payload->count == capacity) return -1;
            const Vma v = vmas[index];
            const size_t size = (v.end < end ? v.end : end) - at;
            const uint64_t physical = v.phys + (at - v.start);
            payload->parts[payload->count++] = (CheckpointOverlay){physical, physical + size,
                                                                  writes->bytes + offset};
            at += size;
            offset += size;
        }
    }
    if (offset != writes->length) return -1;
    qsort(payload->parts, payload->count, sizeof(*payload->parts), checkpoint_overlay_order);
    for (size_t i = 1; i < payload->count; ++i) {
        if (payload->parts[i - 1].end > payload->parts[i].start) return -1;
    }
    return 0;
}

static int checkpoint_write_payload(FILE *stream, uint64_t at, size_t length, void *opaque) {
    const CheckpointPayload *payload = opaque;
    const uint64_t end = at + length;
    size_t lo = 0, hi = payload->count;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (payload->parts[mid].end <= at) lo = mid + 1;
        else hi = mid;
    }
    for (size_t i = lo; at < end && i < payload->count && payload->parts[i].start < end; ++i) {
        const CheckpointOverlay part = payload->parts[i];
        if (at < part.start) {
            if (fwrite(backing_base + at, part.start - at, 1, stream) != 1) return -1;
            at = part.start;
        }
        const uint64_t stop = part.end < end ? part.end : end;
        if (fwrite(part.bytes + (at - part.start), stop - at, 1, stream) != 1) return -1;
        at = stop;
    }
    return at == end || fwrite(backing_base + at, end - at, 1, stream) == 1 ? 0 : -1;
}

static int checkpoint_read_payload(FILE *stream, uint64_t start, size_t length, void *opaque) {
    unsigned char *backing = opaque;
    return fread(backing + start, length, 1, stream) == 1 ? 0 : -1;
}

static int checkpoint_transfer(FILE *stream, const CheckpointLayout *layout, void *context,
                               int (*transfer)(FILE *, uint64_t, size_t, void *)) {
    for (size_t i = 0; i < layout->block_count; ++i) {
        Block block = layout->blocks[i];
        if (transfer(stream, block.start, (size_t)block.size, context)) return -1;
    }
    for (size_t i = 0; i < layout->region_count; ++i) {
        Vma v = layout->regions[i];
        if (v.kind == KIND_FLEXIBLE && transfer(stream, v.phys, v.end - v.start, context)) {
            return -1;
        }
    }
    return 0;
}

static int checkpoint_write_managed(FILE *output, uint64_t budget, const CheckpointGpuWrites *gpu) {
    if (!output || exclusive_depth) return -1;
    CheckpointLayout layout = {0};
    CheckpointPayload payload = {0};
    write_lock();
    int result = -1;
    if ((!gpu && (hook_map || hook_unmap || hook_invalidate)) ||
        pending_count || vma_count > CHECKPOINT_VMA_LIMIT) {
        goto done;
    }
    layout.regions = vmas;
    layout.region_count = vma_count;
    for (size_t i = 0; i < LIMIT; ++i) {
        if (blocks[i].used) layout.blocks[layout.block_count++] = blocks[i];
    }
    result = checkpoint_validate(&layout, budget) || checkpoint_plan_overlay(gpu, &payload) ||
             checkpoint_write_index(output, &layout) ||
             checkpoint_transfer(output, &layout, &payload, checkpoint_write_payload) || fflush(output)
                 ? -1 : 0;
done:
    free(payload.parts);
    write_unlock();
    return result;
}

int thor_memory_checkpoint_write(FILE *output, uint64_t budget) {
    return checkpoint_write_managed(output, budget, NULL);
}

int thor_memory_checkpoint_write_with_gpu(FILE *output, uint64_t budget,
                                         int (*prepare)(void *), void (*release)(void *),
                                         void *context) {
    if (!output || exclusive_depth || !prepare || !release || prepare(context)) return -1;
    int result = checkpoint_write_managed(output, budget, &(CheckpointGpuWrites){0});
    release(context);
    return result;
}

int thor_memory_checkpoint_write_with_overlay(FILE *output, uint64_t budget,
                                             const ThorGuestWriteRange *ranges, size_t count,
                                             const void *bytes, size_t byte_count) {
    const CheckpointGpuWrites writes = {ranges, count, bytes, byte_count};
    return checkpoint_write_managed(output, budget, &writes);
}

static int checkpoint_gpu_range_has_backing(ThorGuestWriteRange range) {
    if (!range.size || range.address < USER_MIN || range.address >= USER_MAX ||
        range.size > USER_MAX - range.address) return 0;
    const uintptr_t end = range.address + range.size;
    for (uintptr_t at = range.address; at < end;) {
        const size_t i = vma_index(at);
        if (i == vma_count || vmas[i].start > at || vmas[i].kind == KIND_RESERVED) return 0;
        at = vmas[i].end;
    }
    return 1;
}

int thor_memory_checkpoint_publish_gpu_writes(const ThorGuestWriteRange *ranges, size_t count,
                                              const void *data, size_t data_size) {
    if (!ranges || !count || !data || !data_size || exclusive_depth) return -1;
    size_t offset = 0;
    int result = -1;
    write_lock();
    if (!backing_base || pending_count) goto done;
    for (size_t i = 0; i < count; ++i) {
        if (ranges[i].size > data_size - offset || !checkpoint_gpu_range_has_backing(ranges[i]))
            goto done;
        offset += ranges[i].size;
    }
    if (offset != data_size) goto done;
    offset = 0;
    for (size_t i = 0; i < count; ++i) {
        /* The backing check and copy share the write lock. Direct aliases
           share physical pages, so later records replace overlapping bytes. */
        if (!runtime_memory_write_backing(ranges[i].address, (const unsigned char *)data + offset,
                                          ranges[i].size)) goto done;
        offset += ranges[i].size;
    }
    result = 0;
done:
    write_unlock();
    return result;
}

int thor_memory_checkpoint_restore(FILE *input, uint64_t budget) {
    if (!input || exclusive_depth) return -1;
    CheckpointLayout layout = {0};
    const size_t backing_size = POOL_SIZE + FLEX_SPAN;
    int fd = -1, result = -1;
    unsigned char *backing = MAP_FAILED;
    size_t installed = 0;
    write_lock();
    // Restored thread memory and initial import mappings live below USER_MIN.
#ifndef THOR_EXPERIMENTAL_THREAD_CHECKPOINT
    if (low_next != LOW_MIN) goto done;
#endif
    if (backing_base || pool_fd >= 0 || vma_count ||
        hook_map || hook_unmap || hook_invalidate || pending_count ||
        checkpoint_read_index(input, &layout, budget)) goto done;

    fd = memfd_create("thor-checkpoint-memory", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, (off_t)backing_size)) goto done;
    backing = mmap(NULL, backing_size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_NORESERVE, fd, 0);
    if (backing == MAP_FAILED || checkpoint_transfer(input, &layout, backing, checkpoint_read_payload) ||
        fgetc(input) != EOF || ferror(input)) goto done;

    for (; installed < layout.region_count; ++installed) {
        Vma v = layout.regions[installed];
        const int reserved = v.kind == KIND_RESERVED;
        int flags = MAP_FIXED_NOREPLACE | (reserved ? MAP_PRIVATE | MAP_ANONYMOUS : MAP_SHARED);
        void *view = mmap((void *)v.start, v.end - v.start, host_prot(v.prot), flags,
                          reserved ? -1 : fd, (off_t)v.phys);
        if (view != (void *)v.start) {
            if (view != MAP_FAILED) munmap(view, v.end - v.start);
            goto done;
        }
    }

    free(vmas);
    vmas = layout.regions;
    vma_count = vma_capacity = layout.region_count;
    layout.regions = NULL;
    memcpy(blocks, layout.blocks, sizeof(blocks));
    memcpy(flex_bitmap, layout.flex_pages, sizeof(flex_bitmap));
    live_bytes = layout.direct_bytes;
    flexible_bytes = layout.flex_bytes;
    backing_base = backing;
    pool_fd = fd;
    result = 0;
done:
    if (result) {
        while (installed) {
            Vma v = layout.regions[--installed];
            munmap((void *)v.start, v.end - v.start);
        }
        if (backing != MAP_FAILED) munmap(backing, backing_size);
        if (fd >= 0) close(fd);
    }
    free(layout.regions);
    write_unlock();
    return result;
}
