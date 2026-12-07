/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef THOR_CHECKPOINT_BARRIER_H
#define THOR_CHECKPOINT_BARRIER_H

#include <pthread.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t changed;
    unsigned members;
    unsigned parked;
    int active;
} ThorCheckpointBarrier;

typedef struct {
    ThorCheckpointBarrier *barrier;
    pthread_t owner;
} ThorCheckpointParticipant;

enum {
    THOR_CHECKPOINT_BUSY = -2,
    THOR_CHECKPOINT_TIMEOUT = -3,
    THOR_CHECKPOINT_INVALID = -4,
};

int thor_checkpoint_barrier_init(ThorCheckpointBarrier *barrier);
int thor_checkpoint_barrier_destroy(ThorCheckpointBarrier *barrier);

/* Zero-initialize a participant and register it on its own thread before any
 * guest writes. Leave only after that thread has finished its last update. */
int thor_checkpoint_join(ThorCheckpointBarrier *barrier, ThorCheckpointParticipant *participant);
int thor_checkpoint_leave(ThorCheckpointParticipant *participant);

/* Call at a cooperative boundary with no locks or native frames required
 * by another participant's progress. May park until capture finishes. */
int thor_checkpoint_safe_point(ThorCheckpointParticipant *participant);

/* Runs capture only after every participant parks or leaves. Enrollment stays
 * closed during capture. A busy or timed-out barrier invokes no callback.
 * The timeout bounds the wait for participants, not the callback's I/O. */
int thor_checkpoint_capture(ThorCheckpointBarrier *barrier, uint32_t timeout_ms,
                            int (*capture)(void *), void *context);

/* A CPU checkpoint needs a record for every thread in its declared cohort.
 * Returns BUSY until all members join, and INVALID if any leave during capture.
 */
int thor_checkpoint_capture_cohort(ThorCheckpointBarrier *barrier, unsigned members,
                                   uint32_t timeout_ms, int (*capture)(void *), void *context);

#ifdef __cplusplus
}
#endif

#endif
