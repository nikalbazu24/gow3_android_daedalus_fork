/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "guest_cpu.h"
#include "runtime.h"
#include "thor_memory_checkpoint.h"
#include "thor_thread_checkpoint.h"

#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>

#define PAGE 16384
#define STACK_SIZE (4 * PAGE)
#define TLS_STATIC 32
#define BUDGET (1024 * 1024)
#define SENTINEL UINT64_C(0x254a9b3910732491)
#define MANAGED UINT64_C(0x1000110000)
#define COUNT 2

typedef int32_t (ABI *CreateThread)(void **, void **, void *(*)(void *), void *, const char *);
typedef int32_t (ABI *JoinThread)(void *, void **);
typedef int32_t (ABI *AttrSlot)(void **);
typedef int32_t (ABI *SetStack)(void **, uint64_t);
typedef int32_t (ABI *SetPriority)(void **, const int *);
typedef int32_t (ABI *GetPriority)(void *, int *);
typedef void *(ABI *ThreadSelf)(void);
typedef void (ABI *ExitThread)(void *);

static _Thread_local uint64_t *current_tcb;
static _Thread_local uintptr_t current_stack;
static _Thread_local size_t current_stack_size;
static atomic_uint active;
static atomic_bool release_threads;
static _Atomic(uintptr_t) capture_dtv;
static void *handles[COUNT];
static uint64_t *prelude;
static const unsigned char tls_template[] = {9, 8, 7, 6};

uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *name) {
    for (size_t i = 0; i < count; ++i) {
        if (!strcmp(table[i].name, name)) return (uintptr_t)table[i].function;
    }
    return 0;
}

static void wait_one_ms(void) {
    const struct timespec delay = {.tv_nsec = 1000000};
    nanosleep(&delay, NULL);
}

void guest_cpu_thread_stack(void *top, size_t size) {
    current_stack = (uintptr_t)top - size;
    current_stack_size = size;
}

void guest_cpu_set_gs(void *base) {
    current_tcb = base;
}

void guest_cpu_thread_end(void) {
    current_tcb = NULL;
    current_stack = 0;
    current_stack_size = 0;
}

void guest_cpu_abandon(void) {}
void runtime_thread_keys_cleanup(void) {}

uint64_t guest_cpu_call(uintptr_t entry, unsigned count, const uint64_t *args) {
    assert(entry && count == 1 && args[0] < COUNT);
    unsigned index = (unsigned)args[0];
    assert(current_stack && current_stack_size == STACK_SIZE && current_tcb);
    assert(current_tcb[0] == (uintptr_t)current_tcb && current_tcb[1]);
    atomic_store(&capture_dtv, (uintptr_t)current_tcb[1]);
    uint64_t *tls = current_tcb - TLS_STATIC / sizeof(uint64_t);
    assert(memcmp(tls, tls_template, sizeof(tls_template)) == 0);
    tls[1] = current_stack;
    tls[2] = current_stack_size;
    tls[3] = SENTINEL + index;
    current_tcb[3] = MANAGED + index * sizeof(uint64_t);
    *(uint64_t *)(uintptr_t)current_tcb[3] = SENTINEL + 10 + index;
    uint64_t *stack = (uint64_t *)current_stack;
    stack[0] = SENTINEL - index;
    stack[current_stack_size / sizeof(*stack) - 1] = SENTINEL + index + 5;
    atomic_fetch_or(&active, 1u << index);
    while (!atomic_load(&release_threads)) wait_one_ms();
    return 0;
}

static void *unused_guest_entry(void *argument) {
    return argument;
}

static void setup(void) {
    runtime_set_main_tls(tls_template, sizeof(tls_template), TLS_STATIC, 16);
    prelude = runtime_low_map(PAGE, PROT_READ | PROT_WRITE);
    assert(prelude);
    *prelude = SENTINEL;
}

static void capture(FILE *output, FILE *managed) {
    AttrSlot make_attr = (AttrSlot)runtime_thread_resolve("nsYoNRywwNg#libkernel");
    AttrSlot release_attr = (AttrSlot)runtime_thread_resolve("62KCwEMmzcM#libkernel");
    SetStack stack = (SetStack)runtime_thread_resolve("UTXzJbWhhTE#libkernel");
    SetPriority priority = (SetPriority)runtime_thread_resolve("DzES9hQF4f4#libkernel");
    CreateThread create = (CreateThread)runtime_thread_resolve("6UgtwV+0zb4#libkernel");
    JoinThread join = (JoinThread)runtime_thread_resolve("onNY9Byn-W8#libkernel");
    typedef int32_t (ABI *MapFlexible)(void **, uint64_t, int, int);
    MapFlexible map_flexible = (MapFlexible)runtime_memory_resolve("sceKernelMapFlexibleMemory");
    void *flex = (void *)MANAGED;
    assert(map_flexible(&flex, PAGE, 3, 0x10) == 0 && flex == (void *)MANAGED);
    void *attributes = NULL;
    assert(make_attr(&attributes) == 0 && stack(&attributes, STACK_SIZE) == 0);
    for (unsigned i = 0; i < COUNT; ++i) {
        int prio = (int)i + 600;
        assert(priority(&attributes, &prio) == 0);
        assert(create(&handles[i], &attributes, unused_guest_entry, (void *)(uintptr_t)i, "thor-test") == 0);
    }
    while (atomic_load(&active) != 3) wait_one_ms();
    assert(thor_thread_checkpoint_write(output, handles, COUNT, BUDGET) != 0 && ftell(output) == 0);
    assert(release_attr(&attributes) == 0);
    void *duplicate[] = {handles[0], handles[0]};
    assert(thor_thread_checkpoint_write(output, duplicate, COUNT, BUDGET) != 0 && ftell(output) == 0);
    assert(thor_thread_checkpoint_write(output, handles, COUNT, PAGE) != 0 && ftell(output) == 0);
    uint64_t *dtv = (uint64_t *)atomic_load(&capture_dtv);
    dtv[0] = 1;
    assert(thor_thread_checkpoint_write(output, handles, COUNT, BUDGET) != 0 && ftell(output) == 0);
    dtv[0] = 0;
    assert(thor_thread_checkpoint_write(output, handles, COUNT, BUDGET) == 0);
    assert(thor_memory_checkpoint_write(managed, BUDGET) == 0);
    atomic_store(&release_threads, true);
    for (unsigned i = 0; i < COUNT; ++i) assert(join(handles[i], NULL) == 0);
}

static int resume(const ThorThreadMemory *memory, void *opaque, uint64_t *result) {
    unsigned index = *(unsigned *)opaque;
    ThreadSelf self = (ThreadSelf)runtime_thread_resolve("aI+OeCz8xrQ#libkernel");
    GetPriority priority = (GetPriority)runtime_thread_resolve("1tKyG7RlMJo#libkernel");
    uint64_t *tcb = (uint64_t *)memory->guest_tcb;
    uint64_t *tls = tcb - TLS_STATIC / sizeof(uint64_t);
    uint64_t *stack = (uint64_t *)memory->stack_base;
    assert(self() == handles[index]);
    int prio = 0;
    assert(priority(handles[index], &prio) == 0 && prio == (int)index + 600);
    assert(tcb[0] == memory->guest_tcb && tcb[1] && tcb[2] == (uintptr_t)handles[index]);
    assert(tcb[3] == MANAGED + index * sizeof(uint64_t));
    assert(*(uint64_t *)(uintptr_t)tcb[3] == SENTINEL + 10 + index);
    assert(memcmp(tls, tls_template, sizeof(tls_template)) == 0);
    assert(tls[1] == memory->stack_base && tls[2] == memory->stack_size && tls[3] == SENTINEL + index);
    assert(stack[0] == SENTINEL - index && stack[memory->stack_size / sizeof(*stack) - 1] == SENTINEL + index + 5);
    atomic_fetch_or(&active, 1u << index);
    if (index) {
        ExitThread guest_exit = (ExitThread)runtime_thread_resolve("3kg7rT0NQIs#libkernel");
        guest_exit((void *)(uintptr_t)(42 + index));
        abort();
    }
    *result = 42;
    return 0;
}

static void *restored_worker(void *opaque) {
    unsigned index = *(unsigned *)opaque;
    uint64_t result = 0;
    assert(thor_thread_checkpoint_run(handles[index], resume, opaque, &result) == 0);
    assert(result == 42 + index);
    return NULL;
}

static void restore_and_run(FILE *input) {
    assert(thor_thread_checkpoint_restore(input, handles, COUNT, BUDGET) == 0);
    JoinThread join = (JoinThread)runtime_thread_resolve("onNY9Byn-W8#libkernel");
    assert(join(handles[0], NULL) != 0); /* No pthread has bound the restored handle yet. */
    pthread_t workers[COUNT];
    unsigned indexes[] = {0, 1};
    for (unsigned i = 0; i < COUNT; ++i) {
        assert(pthread_create(&workers[i], NULL, restored_worker, &indexes[i]) == 0);
    }
    while (atomic_load(&active) != 3) wait_one_ms();
    for (unsigned i = 0; i < COUNT; ++i) {
        void *result = NULL;
        assert(join(handles[i], &result) == 0 && (uintptr_t)result == 42 + i);
        assert(pthread_join(workers[i], NULL) == 0);
    }
    /* Later low allocations stay clear of the restored registry. */
    void *next = runtime_low_map(PAGE, PROT_READ | PROT_WRITE);
    assert(next && (uintptr_t)next > (uintptr_t)handles[0] && (uintptr_t)next > (uintptr_t)handles[1]);
    assert(*prelude == SENTINEL);
}

int main(int argc, char **argv) {
    assert(argc >= 4);
    const bool saving = strcmp(argv[1], "capture") == 0;
    setup();
    FILE *stream = fopen(argv[2], saving ? "wb" : "rb");
    FILE *managed = fopen(argv[3], saving ? "wb" : "rb");
    assert(stream && managed);
    if (!saving) assert(thor_memory_checkpoint_restore(managed, BUDGET) == 0);
    if (saving) {
        capture(stream, managed);
    } else if (!strcmp(argv[1], "collision")) {
        assert(argc == 5);
        void *address = (void *)(uintptr_t)strtoull(argv[4], NULL, 0);
        uint64_t *other = mmap(address, PAGE, PROT_READ | PROT_WRITE,
                               MAP_FIXED_NOREPLACE | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        assert(other == address);
        *other = ~SENTINEL;
        assert(thor_thread_checkpoint_restore(stream, handles, COUNT, BUDGET) != 0);
        assert(handles[0] == NULL && handles[1] == NULL && *other == ~SENTINEL && *prelude == SENTINEL);
        assert(munmap(other, PAGE) == 0);
        rewind(stream);
        restore_and_run(stream);
    } else if (!strcmp(argv[1], "reject")) {
        assert(argc == 5);
        assert(thor_thread_checkpoint_restore(stream, handles, COUNT, BUDGET) != 0);
        assert(handles[0] == NULL && handles[1] == NULL && *prelude == SENTINEL);
        assert(fclose(stream) == 0);
        stream = fopen(argv[4], "rb");
        assert(stream);
        restore_and_run(stream);
    } else {
        assert(!strcmp(argv[1], "restore"));
        restore_and_run(stream);
    }
    assert(fclose(stream) == 0 && fclose(managed) == 0);
}
