/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef THOR_MEMORY_CHECKPOINT_H
#define THOR_MEMORY_CHECKPOINT_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "../gpu/gow3gpu.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Native prototype for the runtime's managed guest memory pools.
 *
 * The caller must keep every guest writer stopped for capture. Restore must
 * occur in a new runtime before hooks or managed pool allocations are
 * installed. The thread checkpoint build can have low mappings already.
 * Inputs are a bounded, previously verified private checkpoint stream.
 * Return 0 on success. The caller owns the stream and durable publication.
 */
int thor_memory_checkpoint_write(FILE *output, uint64_t byte_budget);
int thor_memory_checkpoint_restore(FILE *input, uint64_t byte_budget);

/* A successful prepare keeps GPU submissions and writers parked until release.
 * On a failed prepare, the callback cleans up its own work. Guest writers must
 * already be stopped, and the renderer must publish all required GPU writes
 * during prepare. Both callbacks run outside the runtime memory lock.
 */
int thor_memory_checkpoint_write_with_gpu(FILE *output, uint64_t byte_budget,
                                         int (*prepare)(void *), void (*release)(void *),
                                         void *context);

/* Write an already quiesced memory image using packed GPU bytes in the file
 * only. Reject missing backing or physically overlapping writes before writing
 * the index. An empty batch takes the quiesced CPU view of guest memory.
 */
int thor_memory_checkpoint_write_with_overlay(FILE *output, uint64_t byte_budget,
                                             const ThorGuestWriteRange *ranges, size_t count,
                                             const void *bytes, size_t byte_count);

/* Apply GPU readback bytes in submission order. The data contains packed
 * ranges. Reject the whole batch if any destination lacks managed backing.
 */
int thor_memory_checkpoint_publish_gpu_writes(const ThorGuestWriteRange *ranges, size_t count,
                                              const void *data, size_t data_size);

#ifdef __cplusplus
}
#endif
#endif
