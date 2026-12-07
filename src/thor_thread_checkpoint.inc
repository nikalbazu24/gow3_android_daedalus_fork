/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Included by runtime_thread.c to reuse its thread registry and TCB layout. */
#include "thor_low_checkpoint.h"
#include "thor_thread_checkpoint.h"

#define THOR_THREAD_LIMIT 64
static const unsigned char thor_thread_magic[8] = {'T', 'H', 'O', 'R', 'T', 'H', 'R', '1'};
static const unsigned char thor_thread_main_magic[8] = {'T', 'H', 'O', 'R', 'T', 'H', 'R', '2'};

typedef struct {
    uint64_t handle, stack_base, stack_size, tls_base;
    uint64_t attr_stack, guard, affinity, policy, inherit;
    int64_t priority;
    char name[32];
} ThorThreadRecord;

_Static_assert(sizeof(ThorThreadRecord) == 112, "thread record has no native padding");
_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "thread checkpoint is little-endian");

typedef struct {
    FILE *stream;
    size_t count;
    size_t offset;
    size_t tls_size;
    uint64_t main_slot; /* zero for a worker-only image, otherwise index + one */
    ThorThreadRecord records[THOR_THREAD_LIMIT];
} ThorThreadImage;

static int thor_thread_image_init(ThorThreadImage *image, FILE *stream, size_t count,
                                  uint64_t *budget) {
    if (!stream || !count || count > THOR_THREAD_LIMIT || !tls_align ||
        (tls_align & (tls_align - 1)) || tls_memsz > SIZE_MAX - tls_align ||
        tls_filesz > tls_memsz) return -1;
    uint64_t offset = tls_offset();
    uint64_t header = sizeof(thor_thread_magic) + 4 * sizeof(uint64_t) +
                      count * sizeof(ThorThreadRecord);
    if (offset > SIZE_MAX - 256 || offset % _Alignof(uint64_t) || header > *budget) return -1;
    image->stream = stream;
    image->count = count;
    image->offset = (size_t)offset;
    image->tls_size = (size_t)offset + 256;
    image->main_slot = 0;
    *budget -= header;
    return 0;
}

static int thor_thread_record_valid(const ThorThreadRecord *record, size_t tls_size,
                                     int main_thread, uint64_t *budget) {
    const uint64_t stack_size = record->stack_size;
    const uint64_t worker_size = record->attr_stack < MIN_STACK ? MIN_STACK : record->attr_stack;
    if (!record->handle || !record->stack_base || !record->tls_base ||
        record->handle > UINTPTR_MAX || record->stack_base > UINTPTR_MAX || record->tls_base > UINTPTR_MAX ||
        stack_size > SIZE_MAX || (main_thread ? stack_size < MIN_STACK || stack_size % 16 :
                                 stack_size != worker_size) ||
        record->policy < 1 || record->policy > 3 || (record->inherit != 0 && record->inherit != 4) ||
        record->priority < INT32_MIN || record->priority > INT32_MAX ||
        !memchr(record->name, 0, sizeof(record->name)) ||
        stack_size > *budget || tls_size - sizeof(uint64_t) > *budget - stack_size) return 0;
    *budget -= stack_size + tls_size - sizeof(uint64_t);
    return 1;
}

static GuestThread *thor_thread_find_locked(void *handle) {
    for (GuestThread *t = threads; t; t = t->next) {
        if (t == handle) return t;
    }
    return NULL;
}

static int thor_thread_collect(ThorThreadImage *image, void *const *handles, uint64_t budget) {
    size_t known = 0;
    for (GuestThread *t = threads; t; t = t->next) {
        if (++known > image->count) return -1;
    }
    if (known != image->count || attributes || thread_dtv[0] || thread_dtv[1] || thread_dtv[2])
        return -1;
    for (size_t i = 0; i < image->count; ++i) {
        GuestThread *t = thor_thread_find_locked(handles[i]);
        if (!t || t->detached || t->joined || t->finished || t->host_owned != t->checkpoint_main ||
            t->checkpoint_pending ||
            !t->guest_stack || !t->tls_block ||
            (unsigned char *)t->tcb != t->tls_block + image->offset ||
            t->tcb[0] != (uintptr_t)t->tcb || t->tcb[1] != (uintptr_t)thread_dtv ||
            t->tcb[2] != (uintptr_t)t) return -1;
        for (size_t j = 0; j < i; ++j) {
            if (handles[j] == t) return -1;
        }
        if (t->checkpoint_main) {
            if (image->main_slot || budget < sizeof(image->main_slot)) return -1;
            image->main_slot = i + 1;
            budget -= sizeof(image->main_slot);
        }
        ThorThreadRecord *record = &image->records[i];
        *record = (ThorThreadRecord){
            .handle = (uintptr_t)t, .stack_base = (uintptr_t)t->guest_stack,
            .stack_size = t->guest_stack_size, .tls_base = (uintptr_t)t->tls_block,
            .attr_stack = t->attr.stack, .guard = t->attr.guard, .affinity = t->attr.affinity,
            .policy = (uint64_t)t->attr.policy, .inherit = (uint64_t)t->attr.inherit,
            .priority = t->attr.prio,
        };
        memcpy(record->name, t->name, sizeof(record->name));
        if (!thor_thread_record_valid(record, image->tls_size, t->checkpoint_main, &budget)) return -1;
    }
    return 0;
}

typedef size_t (*ThorThreadTransfer)(void *, size_t, size_t, FILE *);

static size_t thor_thread_fwrite(void *data, size_t size, size_t count, FILE *output) {
    return fwrite(data, size, count, output);
}

static int thor_thread_transfer(ThorThreadImage *image, ThorThreadTransfer transfer) {
    const size_t dtv_word = image->offset + sizeof(uint64_t);
    const size_t after_dtv = dtv_word + sizeof(uint64_t);
    for (size_t i = 0; i < image->count; ++i) {
        const ThorThreadRecord *record = &image->records[i];
        unsigned char *tls = (unsigned char *)(uintptr_t)record->tls_base;
        if (transfer((void *)(uintptr_t)record->stack_base, (size_t)record->stack_size, 1, image->stream) != 1 ||
            transfer(tls, dtv_word, 1, image->stream) != 1 ||
            transfer(tls + after_dtv, image->tls_size - after_dtv, 1, image->stream) != 1) return -1;
    }
    return 0;
}

int thor_thread_checkpoint_write(FILE *output, void *const *handles, size_t count, uint64_t budget) {
    ThorThreadImage image;
    if (!handles || thor_thread_image_init(&image, output, count, &budget)) return -1;
    pthread_mutex_lock(&lock);
    int result = -1;
    if (!thor_thread_collect(&image, handles, budget)) {
        const uint64_t header[] = {count, tls_filesz, tls_memsz, tls_align};
        const unsigned char *magic = image.main_slot ? thor_thread_main_magic : thor_thread_magic;
        if (fwrite(magic, sizeof(thor_thread_magic), 1, output) == 1 &&
            fwrite(header, sizeof(header), 1, output) == 1 &&
            (!image.main_slot || fwrite(&image.main_slot, sizeof(image.main_slot), 1, output) == 1) &&
            fwrite(image.records, sizeof(image.records[0]), count, output) == count &&
            thor_thread_transfer(&image, thor_thread_fwrite) == 0 && fflush(output) == 0) result = 0;
    }
    pthread_mutex_unlock(&lock);
    return result;
}

static int thor_thread_load_mappings(void *opaque) {
    ThorThreadImage *image = opaque;
    if (thor_thread_transfer(image, fread) || fgetc(image->stream) != EOF || ferror(image->stream))
        return -1;
    for (size_t i = 0; i < image->count; ++i) {
        const ThorThreadRecord *record = &image->records[i];
        uint64_t *tcb = (uint64_t *)((unsigned char *)(uintptr_t)record->tls_base + image->offset);
        if (tcb[0] != (uintptr_t)tcb || tcb[2] != record->handle) return -1;
        tcb[1] = (uintptr_t)thread_dtv;
    }
    return 0;
}

int thor_thread_checkpoint_restore(FILE *input, void **handles, size_t count, uint64_t budget) {
    ThorThreadImage image;
    if (!handles || thor_thread_image_init(&image, input, count, &budget)) return -1;
    unsigned char magic[sizeof(thor_thread_magic)];
    uint64_t header[4];
    if (fread(magic, sizeof(magic), 1, input) != 1) return -1;
    const int has_main = !memcmp(magic, thor_thread_main_magic, sizeof(magic));
    if ((!has_main && memcmp(magic, thor_thread_magic, sizeof(magic))) ||
        fread(header, sizeof(header), 1, input) != 1 || header[0] != count ||
        header[1] != tls_filesz || header[2] != tls_memsz || header[3] != tls_align) return -1;
    if (has_main) {
        if (budget < sizeof(image.main_slot) ||
            fread(&image.main_slot, sizeof(image.main_slot), 1, input) != 1 ||
            !image.main_slot || image.main_slot > count) return -1;
        budget -= sizeof(image.main_slot);
    }
    if (fread(image.records, sizeof(image.records[0]), count, input) != count) return -1;

    ThorLowCheckpointRange ranges[3 * THOR_THREAD_LIMIT];
    for (size_t i = 0; i < count; ++i) {
        const ThorThreadRecord *record = &image.records[i];
        if (!thor_thread_record_valid(record, image.tls_size, image.main_slot == i + 1, &budget)) return -1;
        ranges[3 * i] = (ThorLowCheckpointRange){(uintptr_t)record->handle, sizeof(GuestThread)};
        ranges[3 * i + 1] = (ThorLowCheckpointRange){(uintptr_t)record->stack_base, (size_t)record->stack_size};
        ranges[3 * i + 2] = (ThorLowCheckpointRange){(uintptr_t)record->tls_base, image.tls_size};
    }

    pthread_mutex_lock(&lock);
    int result = -1;
    if (!threads && !attributes && thor_low_checkpoint_restore(ranges, 3 * count,
                                                               thor_thread_load_mappings, &image) == 0) {
        for (size_t i = 0; i < count; ++i) {
            const ThorThreadRecord *record = &image.records[i];
            GuestThread *t = (GuestThread *)(uintptr_t)record->handle;
            t->guest_stack = (unsigned char *)(uintptr_t)record->stack_base;
            t->guest_stack_size = (size_t)record->stack_size;
            t->tls_block = (unsigned char *)(uintptr_t)record->tls_base;
            t->tcb = (uint64_t *)(t->tls_block + image.offset);
            t->attr = (ThreadAttr){.magic = ATTR_MAGIC, .policy = (int)record->policy,
                                   .prio = (int)record->priority, .inherit = (int)record->inherit,
                                   .stack = record->attr_stack, .guard = record->guard,
                                   .affinity = record->affinity};
            memcpy(t->name, record->name, sizeof(t->name));
            t->checkpoint_main = t->host_owned = image.main_slot == i + 1;
            t->checkpoint_pending = 1;
            t->checkpoint_restored = 1;
            t->next = threads;
            threads = t;
            handles[i] = t;
        }
        created += count - has_main;
        result = 0;
    }
    pthread_mutex_unlock(&lock);
    return result;
}

int thor_thread_checkpoint_set_main_stack(void *stack_base, size_t stack_size,
                                          void **handle, ThorThreadMemory *memory) {
    const uintptr_t base = (uintptr_t)stack_base;
    if (!base || (base | stack_size) % 16 || stack_size < MIN_STACK || stack_size > UINTPTR_MAX - base)
        return -1;
    pthread_mutex_lock(&lock);
    GuestThread *t = current;
    const int result = t && t->checkpoint_main && !t->guest_stack ? 0 : -1;
    if (!result) {
        t->guest_stack = stack_base;
        t->guest_stack_size = stack_size;
        if (handle) *handle = t;
        if (memory) *memory = thread_memory(t);
    }
    pthread_mutex_unlock(&lock);
    return result;
}

int thor_thread_checkpoint_set_entry_adapter(ThorThreadEntryAdapter adapter, void *context) {
    pthread_mutex_lock(&lock);
    const int result = threads ? -1 : 0;
    if (!result) {
        checkpoint_entry = adapter;
        checkpoint_entry_context = context;
    }
    pthread_mutex_unlock(&lock);
    return result;
}

int thor_thread_checkpoint_memory(void *handle, ThorThreadMemory *memory) {
    if (!memory) return -1;
    pthread_mutex_lock(&lock);
    const GuestThread *t = thor_thread_find_locked(handle);
    const int result = t && t->checkpoint_pending ? 0 : -1;
    if (!result) *memory = thread_memory(t);
    pthread_mutex_unlock(&lock);
    return result;
}

int thor_thread_checkpoint_run(void *handle,
                               int (*resume)(const ThorThreadMemory *, void *, uint64_t *),
                               void *context, uint64_t *guest_result) {
    if (current || !resume) return -1;
    pthread_mutex_lock(&lock);
    GuestThread *t = thor_thread_find_locked(handle);
    if (!t || !t->checkpoint_pending) {
        pthread_mutex_unlock(&lock);
        return -1;
    }
    t->host = pthread_self();
    t->checkpoint_pending = 0;
    pthread_mutex_unlock(&lock);

    current = t;
    set_host_name(t->name);
    const ThorThreadMemory memory = thread_memory(t);
    int result;
    if (!exit_setjmp(t)) {
        uint64_t guest_result = 0;
        result = resume(&memory, context, &guest_result);
        t->result = (void *)(uintptr_t)guest_result;
    } else {
        guest_cpu_abandon();
        result = 0;
    }
    runtime_thread_keys_cleanup();
    guest_cpu_thread_end();
    current = NULL;
    pthread_mutex_lock(&lock);
    t->finished = 1;
    if (guest_result) *guest_result = (uintptr_t)t->result;
    if (!t->host_owned) ++exited;
    pthread_cond_broadcast(&checkpoint_finished);
    pthread_mutex_unlock(&lock);
    return result;
}
