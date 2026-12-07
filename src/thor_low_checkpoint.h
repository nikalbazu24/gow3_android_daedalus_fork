/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef THOR_LOW_CHECKPOINT_H
#define THOR_LOW_CHECKPOINT_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uintptr_t start;
    size_t length;
} ThorLowCheckpointRange;

/* Restore data-only mappings in the runtime's low address range. The caller
 * describes validated ranges and initializes their contents in load(), before
 * any thread uses them. A collision or callback failure unmaps this batch.
 */
int thor_low_checkpoint_restore(const ThorLowCheckpointRange *ranges, size_t count,
                                int (*load)(void *), void *context);

#endif
