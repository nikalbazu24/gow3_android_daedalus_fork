/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef THOR_FILE_CHECKPOINT_H
#define THOR_FILE_CHECKPOINT_H

#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The caller parks all guest and host services that use the guest file table.
 * Capture supports unchanged, read-only assets and directory listings from
 * the configured game mounts. It never copies or rewrites game files or saves.
 * Restore runs after setting up mounts and before opening any guest files.
 * It publishes the descriptors and positions only after opening and checking
 * the entire set. Use a private, previously verified checkpoint stream.
 */
int thor_file_checkpoint_write(FILE *output, uint64_t budget);
int thor_file_checkpoint_restore(FILE *input, uint64_t budget);

#ifdef __cplusplus
}
#endif
#endif
