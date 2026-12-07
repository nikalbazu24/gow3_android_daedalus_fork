/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef THOR_THREAD_CHECKPOINT_H
#define THOR_THREAD_CHECKPOINT_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Experimental Android/AOT thread-memory checkpoint. The caller parks all
 * guest writers and supplies the whole live, joinable guest thread cohort in
 * CPU-record order. A fresh runtime must configure the same static TLS before
 * restore. Streams must come from a previously verified private checkpoint.
 */
int thor_thread_checkpoint_write(FILE *output, void *const *handles, size_t count, uint64_t budget);
int thor_thread_checkpoint_restore(FILE *input, void **handles, size_t count, uint64_t budget);

typedef struct {
    uintptr_t stack_base;
    size_t stack_size;
    uintptr_t guest_tcb;
} ThorThreadMemory;

/* Register the guest stack of the attached main thread before entering the
 * guest image. stack_base points to low runtime memory. stack_size is the
 * usable space as passed to the CPU. The optional outputs describe the main
 * thread for the checkpoint cohort.
 */
int thor_thread_checkpoint_set_main_stack(void *stack_base, size_t stack_size,
                                          void **handle, ThorThreadMemory *memory);

/* Install a worker entry adapter before creating runtime threads. Called
 * from the worker after its guest stack and TCB have been attached.
 */
typedef uint64_t (*ThorThreadEntryAdapter)(void *handle, const ThorThreadMemory *memory,
                                           uintptr_t entry, uint64_t argument, void *context);
int thor_thread_checkpoint_set_entry_adapter(ThorThreadEntryAdapter adapter, void *context);

/* Inspect a rebuilt handle before launching its CPU continuation. */
int thor_thread_checkpoint_memory(void *handle, ThorThreadMemory *memory);

/* Run a rebuilt thread on a fresh host pthread. The callback installs the
 * guest CPU continuation using the supplied memory and returns its guest
 * result. The runtime attaches the restored handle and provides a fresh exit
 * target for guest pthread_exit. The caller joins the host pthread; a guest
 * pthread_join during replay waits on its logical thread handle.
 */
int thor_thread_checkpoint_run(void *handle,
                               int (*resume)(const ThorThreadMemory *, void *, uint64_t *),
                               void *context, uint64_t *guest_result);

#ifdef __cplusplus
}
#endif
#endif
