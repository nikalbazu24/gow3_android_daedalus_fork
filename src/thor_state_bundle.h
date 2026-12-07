/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef THOR_STATE_BUNDLE_H
#define THOR_STATE_BUNDLE_H

#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    THOR_STATE_CPU,
    THOR_STATE_RAM,
    THOR_STATE_THREADS,
    THOR_STATE_FILES,
    THOR_STATE_PCM,
    THOR_STATE_AJM,
    THOR_STATE_GPU,
    THOR_STATE_PART_COUNT,
} ThorStatePart;

#define THOR_STATE_PART_BIT(part) (UINT32_C(1) << (part))
#define THOR_STATE_IDENTITY_BYTES 32

typedef struct ThorStateBundle ThorStateBundle;

/* Borrow a private, empty regular file for writing. Borrow the already
 * verified descriptor for reading. The caller owns both the identity (game,
 * runtime, AOT and driver) and each descriptor until bundle close. The mask
 * is the exact set of sections required by that session. */
ThorStateBundle *thor_state_begin_write(int fd, uint64_t budget, uint32_t parts,
                                         const uint8_t *identity);
ThorStateBundle *thor_state_begin_read(int fd, uint64_t budget, uint32_t parts,
                                        const uint8_t *identity);

/* Write one section at a time in enum order. Read sections in any order.
 * Each stream is bounded and reports EOF at its section boundary. */
FILE *thor_state_part_stream(ThorStateBundle *bundle, ThorStatePart part);
int thor_state_part_finish(FILE *stream);

/* Writes the complete header after all required sections have closed.
 * The caller syncs and publishes the staged payload only on success. */
int thor_state_finish_write(ThorStateBundle *bundle);

/* Close all section streams first. This does not close the borrowed fd. */
int thor_state_bundle_close(ThorStateBundle *bundle);

typedef int (*ThorStatePartIo)(void *context, ThorStatePart part, FILE *stream);
typedef int (*ThorStateCaptureCpu)(void *context, FILE *cpu,
                                    int (*save_parked)(void *), void *parked_context);
typedef int (*ThorStateResumeCpu)(void *context, FILE *cpu);

/* CPU, RAM and threads are required. capture_cpu writes CPU, then calls
 * save_parked exactly once while the guest is parked. The CPU stream is
 * consumed by save_parked. A failure leaves the descriptor unpublished. */
int thor_state_capture_session(int fd, uint64_t budget, uint32_t parts, const uint8_t *identity,
                                ThorStateCaptureCpu capture_cpu, ThorStatePartIo capture_part,
                                void *context);

/* Read the full table before preparing any components. This runs in a fresh
 * unpublished runtime. A restore failure requires discarding the runtime.
 * resume_cpu owns compatibility checks and the final activation barrier. */
int thor_state_restore_session(int fd, uint64_t budget, uint32_t parts, const uint8_t *identity,
                                ThorStatePartIo restore_part, ThorStateResumeCpu resume_cpu,
                                void *context);

#ifdef __cplusplus
}
#endif
#endif
