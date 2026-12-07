/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef THOR_AJM_CHECKPOINT_H
#define THOR_AJM_CHECKPOINT_H

#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Experimental AJM state. The caller stops guest submissions and supplies a
 * private stream whose completeness and compatibility have been verified.
 * Restore into a fresh runtime before allowing guest calls.
 */
int thor_ajm_checkpoint_write(FILE *output, uint64_t budget);
int thor_ajm_checkpoint_restore(FILE *input, uint64_t budget);

#ifdef __cplusplus
}
#endif
#endif
