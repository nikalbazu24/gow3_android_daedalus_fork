/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "runtime.h"
#include "thor_checkpoint_barrier.h"
#include "thor_memory_checkpoint.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>

#define PAGE UINT64_C(16384)
#define DIRECT UINT64_C(0x1000000000)
#define ALIAS UINT64_C(0x1000010000)
#define FLEX UINT64_C(0x1000020000)
#define RESERVED UINT64_C(0x1000030000)
#define BUDGET (UINT64_C(1) << 20)
#define FIXED 0x10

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

extern int runtime_memory_write_backing(uintptr_t address, const void *data, uint64_t size);
extern int runtime_memory_region(uintptr_t address, uintptr_t *start, uintptr_t *end, int *mapped);
extern void runtime_memory_set_gpu_hooks(void (*map)(uintptr_t, uint64_t),
                                         void (*unmap)(uintptr_t, uint64_t),
                                         void (*invalidate)(uintptr_t, uint64_t));

typedef int32_t (ABI *AllocateDirect)(int64_t, int64_t, uint64_t, uint64_t, int, int64_t *);
typedef int32_t (ABI *MapDirect)(void **, uint64_t, int, int, int64_t, uint64_t);
typedef int32_t (ABI *MapFlexible)(void **, uint64_t, int, int);
typedef int32_t (ABI *ReleaseFlexible)(void *, uint64_t);
typedef int32_t (ABI *Reserve)(void **, uint64_t, int, uint64_t);
typedef int32_t (ABI *Protect)(const void *, uint64_t, int);
typedef int32_t (ABI *QueryProtection)(void *, void **, void **, uint32_t *);

typedef struct {
    ThorCheckpointBarrier barrier;
    atomic_uint ready;
    atomic_bool may_park;
    atomic_bool stop;
    uint64_t *words;
    FILE *output;
} Capture;

typedef struct {
    Capture *capture;
    unsigned index;
} Worker;

static void delay_one_ms(void) {
    const struct timespec delay = {.tv_nsec = 1000000};
    nanosleep(&delay, NULL);
}

static void *update_guest_memory(void *context) {
    Worker *worker = context;
    Capture *capture = worker->capture;
    unsigned index = worker->index;
    ThorCheckpointParticipant participant = {0};
    assert(thor_checkpoint_join(&capture->barrier, &participant) == 0);
    uint64_t value = 0;
    while (!atomic_load(&capture->stop)) {
        capture->words[2 * index] = ++value;
        capture->words[2 * index + 1] = ~value;
        atomic_fetch_or(&capture->ready, 1u << index);
        if (index == 0 || atomic_load(&capture->may_park)) {
            assert(thor_checkpoint_safe_point(&participant) == 0);
        }
        delay_one_ms();
    }
    assert(thor_checkpoint_leave(&participant) == 0);
    return NULL;
}

static int write_quiesced_memory(void *context) {
    Capture *capture = context;
    ThorCheckpointParticipant late_arrival = {0};
    assert(thor_checkpoint_join(&capture->barrier, &late_arrival) == THOR_CHECKPOINT_BUSY);
    const uint64_t first = capture->words[0], second = capture->words[2];
    delay_one_ms();
    assert(capture->words[0] == first && capture->words[1] == ~first);
    assert(capture->words[2] == second && capture->words[3] == ~second);
    return thor_memory_checkpoint_write(capture->output, BUDGET);
}

static int report_capture_failure(void *context) {
    int *calls = context;
    ++*calls;
    return -1;
}

typedef struct {
    ThorCheckpointBarrier *barrier;
    int result;
    int calls;
} CohortDeparture;

static void *capture_exact_cohort(void *context) {
    CohortDeparture *departure = context;
    departure->result = thor_checkpoint_capture_cohort(departure->barrier, 1, 5000,
                                                       report_capture_failure, &departure->calls);
    return NULL;
}

static void reject_departed_member(void) {
    ThorCheckpointBarrier barrier;
    ThorCheckpointParticipant participant = {0};
    CohortDeparture departure = {.barrier = &barrier};
    pthread_t coordinator;
    assert(thor_checkpoint_barrier_init(&barrier) == 0);
    assert(thor_checkpoint_join(&barrier, &participant) == 0);
    assert(pthread_create(&coordinator, NULL, capture_exact_cohort, &departure) == 0);
    bool active = false;
    for (unsigned i = 0; i < 1000 && !active; ++i) {
        pthread_mutex_lock(&barrier.mutex);
        active = barrier.active;
        pthread_mutex_unlock(&barrier.mutex);
        if (!active) delay_one_ms();
    }
    assert(active);
    assert(thor_checkpoint_leave(&participant) == 0);
    assert(pthread_join(coordinator, NULL) == 0);
    assert(departure.result == THOR_CHECKPOINT_INVALID && departure.calls == 0);
    assert(thor_checkpoint_barrier_destroy(&barrier) == 0);
}

static int capture_after_resume(Capture *capture, int (*callback)(void *), void *context) {
    int result = THOR_CHECKPOINT_BUSY;
    for (int attempts = 0; attempts < 500 && result == THOR_CHECKPOINT_BUSY; ++attempts) {
        result = thor_checkpoint_capture(&capture->barrier, 2000, callback, context);
        if (result == THOR_CHECKPOINT_BUSY) delay_one_ms();
    }
    return result;
}

static void coordinated_capture(FILE *output, void *flex) {
    Capture capture = {.words = (uint64_t *)((char *)flex + PAGE - 4 * sizeof(uint64_t)),
                       .output = output};
    assert(thor_checkpoint_barrier_init(&capture.barrier) == 0);
    pthread_t workers[2];
    Worker arguments[] = {{&capture, 0}, {&capture, 1}};
    for (unsigned i = 0; i < 2; ++i) {
        assert(pthread_create(&workers[i], NULL, update_guest_memory, &arguments[i]) == 0);
    }
    while (atomic_load(&capture.ready) != 3) delay_one_ms();
    int calls = 0;
    assert(thor_checkpoint_capture(&capture.barrier, 20, report_capture_failure, &calls) ==
           THOR_CHECKPOINT_TIMEOUT);
    assert(calls == 0 && ftell(output) == 0);

    atomic_store(&capture.may_park, true);
    assert(capture_after_resume(&capture, report_capture_failure, &calls) == -1);
    assert(calls == 1);
    assert(capture_after_resume(&capture, write_quiesced_memory, &capture) == 0);
    atomic_store(&capture.stop, true);
    for (unsigned i = 0; i < 2; ++i) assert(pthread_join(workers[i], NULL) == 0);
    assert(thor_checkpoint_barrier_destroy(&capture.barrier) == 0);
}

static void make_snapshot(FILE *output) {
    AllocateDirect allocate = (AllocateDirect)runtime_memory_resolve("sceKernelAllocateDirectMemory");
    MapDirect map_direct = (MapDirect)runtime_memory_resolve("sceKernelMapDirectMemory");
    MapFlexible map_flexible = (MapFlexible)runtime_memory_resolve("sceKernelMapFlexibleMemory");
    Reserve reserve = (Reserve)runtime_memory_resolve("sceKernelReserveVirtualRange");
    Protect protect = (Protect)runtime_memory_resolve("sceKernelMprotect");
    int64_t physical = -1;
    assert(allocate(0, 4 * PAGE, 2 * PAGE, PAGE, 2, &physical) == 0 && physical == 0);
    void *direct = (void *)DIRECT, *alias = (void *)ALIAS;
    assert(map_direct(&direct, 2 * PAGE, 3, FIXED, physical, PAGE) == 0);
    assert(map_direct(&alias, 2 * PAGE, 3, FIXED, physical, PAGE) == 0);
    strcpy(direct, "direct data");
    strcpy((char *)alias + PAGE, "aliased direct page");

    void *flex = (void *)FLEX, *reserved = (void *)RESERVED;
    assert(map_flexible(&flex, 3 * PAGE, 3, FIXED) == 0);
    strcpy(flex, "flexible first page");
    strcpy((char *)flex + PAGE, "flexible middle page");
    strcpy((char *)flex + 2 * PAGE, "flexible last page");
    assert(protect((char *)flex + PAGE, PAGE, 1) == 0);
    assert(reserve(&reserved, PAGE, FIXED, PAGE) == 0);
    assert(thor_memory_checkpoint_write(output, PAGE) != 0);
    assert(ftell(output) == 0);
    coordinated_capture(output, flex);
}

static void check_snapshot(FILE *input) {
    QueryProtection query = (QueryProtection)runtime_memory_resolve("sceKernelQueryMemoryProtection");
    ReleaseFlexible release = (ReleaseFlexible)runtime_memory_resolve("sceKernelReleaseFlexibleMemory");
    assert(thor_memory_checkpoint_restore(input, BUDGET) == 0);
    assert(runtime_memory_is_mapped(DIRECT, 2 * PAGE));
    assert(runtime_memory_is_mapped(ALIAS, 2 * PAGE));
    assert(runtime_memory_is_mapped(FLEX, 3 * PAGE));
    assert(!runtime_memory_is_mapped(RESERVED, PAGE));
    uintptr_t lo = 0, hi = 0;
    int mapped = 1;
    assert(runtime_memory_region(RESERVED, &lo, &hi, &mapped));
    assert(lo == RESERVED && hi == RESERVED + PAGE && !mapped);
    assert(!strcmp((const char *)DIRECT, "direct data"));
    assert(!strcmp((const char *)(DIRECT + PAGE), "aliased direct page"));
    strcpy((char *)ALIAS, "change through alias");
    assert(!strcmp((const char *)DIRECT, "change through alias"));
    assert(!strcmp((const char *)FLEX, "flexible first page"));
    assert(!strcmp((const char *)(FLEX + PAGE), "flexible middle page"));
    assert(!strcmp((const char *)(FLEX + 2 * PAGE), "flexible last page"));
    const uint64_t *words = (const uint64_t *)(FLEX + PAGE - 4 * sizeof(uint64_t));
    assert(words[0] != 0 && words[1] == ~words[0]);
    assert(words[2] != 0 && words[3] == ~words[2]);
    uint32_t protection = 0;
    assert(query((void *)(FLEX + PAGE), NULL, NULL, &protection) == 0 && protection == 1);
    assert(runtime_memory_write_backing(FLEX + PAGE, "middle", sizeof("middle")));
    assert(!strcmp((const char *)FLEX, "flexible first page"));
    assert(!strcmp((const char *)(FLEX + PAGE), "middle"));
    assert(release((void *)(FLEX + PAGE), PAGE) == 0);
    assert(!runtime_memory_is_mapped(FLEX + PAGE, PAGE));
    assert(!strcmp((const char *)(FLEX + 2 * PAGE), "flexible last page"));
}

static unsigned observed_mappings;

static void observe_map(uintptr_t address, uint64_t size) {
    assert(address && size);
    ++observed_mappings;
}

static void make_overlay_snapshot(FILE *output) {
    AllocateDirect allocate = (AllocateDirect)runtime_memory_resolve("sceKernelAllocateDirectMemory");
    MapDirect map = (MapDirect)runtime_memory_resolve("sceKernelMapDirectMemory");
    MapFlexible flex = (MapFlexible)runtime_memory_resolve("sceKernelMapFlexibleMemory");
    int64_t first, second;
    assert(allocate(0, 4 * PAGE, PAGE, PAGE, 2, &first) == 0);
    assert(allocate(0, 4 * PAGE, PAGE, PAGE, 3, &second) == 0 && second == first + (int64_t)PAGE);
    void *a = (void *)DIRECT, *b = (void *)(DIRECT + PAGE), *alias = (void *)ALIAS;
    void *flex_a = (void *)FLEX, *flex_b = (void *)(FLEX + PAGE);
    assert(map(&a, PAGE, 3, FIXED, first, PAGE) == 0);
    assert(map(&b, PAGE, 1, FIXED, second, PAGE) == 0);
    assert(map(&alias, PAGE, 1, FIXED, first, PAGE) == 0);
    // Allocate the higher virtual flexible page first to reverse their
    // physical order in the file and exercise splitting at both boundaries.
    assert(flex(&flex_b, PAGE, 3, FIXED) == 0);
    assert(flex(&flex_a, PAGE, 3, FIXED) == 0);
    memcpy((char *)a + 4, "keep", 4);
    runtime_memory_set_gpu_hooks(observe_map, NULL, NULL);
    assert(observed_mappings == 5);
    assert(thor_memory_checkpoint_write(output, BUDGET) != 0);

    const ThorGuestWriteRange aliased[] = {{DIRECT + 4, 4}, {ALIAS + 4, 4}};
    const ThorGuestWriteRange hole[] = {{ALIAS + 4, 4}, {DIRECT + 2 * PAGE - 2, 4}};
    assert(thor_memory_checkpoint_write_with_overlay(output, BUDGET, aliased, 2, "12345678", 8) != 0);
    assert(thor_memory_checkpoint_write_with_overlay(output, BUDGET, hole, 2, "12345678", 8) != 0);
    const ThorGuestWriteRange valid[] = {{FLEX + PAGE - 4, 8}, {ALIAS + 4, 4}, {DIRECT + PAGE - 4, 8}};
    const char bytes[] = "abcdefghabcd12345678";
    assert(thor_memory_checkpoint_write_with_overlay(output, BUDGET, valid, 3, bytes, 19) != 0);
    assert(thor_memory_checkpoint_write_with_overlay(output, PAGE, valid, 3, bytes, 20) != 0);
    assert(ftell(output) == 0 && !memcmp((const char *)DIRECT + 4, "keep", 4));
    assert(thor_memory_checkpoint_write_with_overlay(output, BUDGET, valid, 3, bytes, 20) == 0);
    assert(!memcmp((const char *)DIRECT + 4, "keep", 4));
    assert(!memcmp((const char *)ALIAS + 4, "keep", 4));
    assert(!memcmp((const char *)(FLEX + PAGE - 4), "\0\0\0\0\0\0\0\0", 8));
    assert(!memcmp((const char *)(DIRECT + PAGE - 4), "\0\0\0\0\0\0\0\0", 8));
}

static void check_overlay_snapshot(FILE *input) {
    assert(thor_memory_checkpoint_restore(input, BUDGET) == 0);
    assert(!memcmp((const char *)(FLEX + PAGE - 4), "abcdefgh", 8));
    assert(!memcmp((const char *)(DIRECT + PAGE - 4), "12345678", 8));
    assert(!memcmp((const char *)(DIRECT + 4), "abcd", 4));
    assert(!memcmp((const char *)(ALIAS + 4), "abcd", 4));
    assert(((const char *)(DIRECT + PAGE))[4] == 0);
}

int main(int argc, char **argv) {
    assert(argc == 3 || argc == 4);
    int capturing = !strcmp(argv[1], "capture");
    const bool overlay = !strcmp(argv[1], "capture-overlay");
    FILE *stream = fopen(argv[2], capturing || overlay ? "wb" : "rb");
    assert(stream);
    if (overlay) {
        make_overlay_snapshot(stream);
    } else if (!strcmp(argv[1], "restore-overlay")) {
        check_overlay_snapshot(stream);
    } else if (capturing) {
        reject_departed_member();
        make_snapshot(stream);
    } else if (!strcmp(argv[1], "reject")) {
        assert(argc == 4);
        assert(thor_memory_checkpoint_restore(stream, BUDGET) != 0);
        assert(!runtime_memory_is_mapped(DIRECT, PAGE));
        assert(!runtime_memory_is_mapped(ALIAS, PAGE));
        assert(!runtime_memory_is_mapped(FLEX, PAGE));
        fclose(stream);
        stream = fopen(argv[3], "rb");
        assert(stream);
        check_snapshot(stream);
    } else if (!strcmp(argv[1], "collision")) {
        void *collision = mmap((void *)FLEX, PAGE, PROT_READ | PROT_WRITE,
                               MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        assert(collision == (void *)FLEX);
        strcpy(collision, "existing process data");
        assert(thor_memory_checkpoint_restore(stream, BUDGET) != 0);
        assert(!strcmp(collision, "existing process data"));
        assert(!runtime_memory_is_mapped(DIRECT, PAGE));
        assert(!runtime_memory_is_mapped(ALIAS, PAGE));
        assert(munmap(collision, PAGE) == 0);
        rewind(stream);
        check_snapshot(stream);
    } else if (!strcmp(argv[1], "restore")) {
        assert(thor_memory_checkpoint_restore(stream, PAGE) != 0);
        rewind(stream);
        check_snapshot(stream);
    } else {
        assert(0);
    }
    assert(fclose(stream) == 0);
}
