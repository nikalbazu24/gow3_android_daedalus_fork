/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "thor_checkpoint_barrier.h"

#include <errno.h>
#include <limits.h>
#include <time.h>

int thor_checkpoint_barrier_init(ThorCheckpointBarrier *barrier) {
    if (pthread_mutex_init(&barrier->mutex, NULL)) return THOR_CHECKPOINT_INVALID;
    pthread_condattr_t attributes;
    int error = pthread_condattr_init(&attributes);
    if (!error) {
        error = pthread_condattr_setclock(&attributes, CLOCK_MONOTONIC);
        if (!error) error = pthread_cond_init(&barrier->changed, &attributes);
        pthread_condattr_destroy(&attributes);
    }
    if (error) {
        pthread_mutex_destroy(&barrier->mutex);
        return THOR_CHECKPOINT_INVALID;
    }
    barrier->members = barrier->parked = 0;
    barrier->active = 0;
    return 0;
}

int thor_checkpoint_barrier_destroy(ThorCheckpointBarrier *barrier) {
    pthread_mutex_lock(&barrier->mutex);
    int busy = barrier->members || barrier->parked || barrier->active;
    pthread_mutex_unlock(&barrier->mutex);
    if (busy) return THOR_CHECKPOINT_BUSY;
    pthread_cond_destroy(&barrier->changed);
    pthread_mutex_destroy(&barrier->mutex);
    return 0;
}

int thor_checkpoint_join(ThorCheckpointBarrier *barrier, ThorCheckpointParticipant *participant) {
    if (!participant || participant->barrier) return THOR_CHECKPOINT_INVALID;
    pthread_mutex_lock(&barrier->mutex);
    int result = THOR_CHECKPOINT_BUSY;
    if (!barrier->active && barrier->members != UINT_MAX) {
        ++barrier->members;
        participant->barrier = barrier;
        participant->owner = pthread_self();
        result = 0;
    }
    pthread_mutex_unlock(&barrier->mutex);
    return result;
}

static int checkpoint_owner(const ThorCheckpointParticipant *participant) {
    return participant && participant->barrier && pthread_equal(participant->owner, pthread_self());
}

int thor_checkpoint_leave(ThorCheckpointParticipant *participant) {
    if (!checkpoint_owner(participant)) return THOR_CHECKPOINT_INVALID;
    ThorCheckpointBarrier *barrier = participant->barrier;
    pthread_mutex_lock(&barrier->mutex);
    --barrier->members;
    participant->barrier = NULL;
    if (barrier->active) pthread_cond_broadcast(&barrier->changed);
    pthread_mutex_unlock(&barrier->mutex);
    return 0;
}

int thor_checkpoint_safe_point(ThorCheckpointParticipant *participant) {
    if (!checkpoint_owner(participant)) return THOR_CHECKPOINT_INVALID;
    ThorCheckpointBarrier *barrier = participant->barrier;
    pthread_mutex_lock(&barrier->mutex);
    if (barrier->active) {
        ++barrier->parked;
        pthread_cond_broadcast(&barrier->changed);
        while (barrier->active) pthread_cond_wait(&barrier->changed, &barrier->mutex);
        --barrier->parked;
    }
    pthread_mutex_unlock(&barrier->mutex);
    return 0;
}

static int capture_checkpoint(ThorCheckpointBarrier *barrier, unsigned required_members,
                              uint32_t timeout_ms, int (*capture)(void *), void *context) {
    if (!capture) return THOR_CHECKPOINT_INVALID;
    struct timespec deadline;
    if (clock_gettime(CLOCK_MONOTONIC, &deadline)) return THOR_CHECKPOINT_INVALID;
    deadline.tv_sec += timeout_ms / 1000;
    deadline.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        ++deadline.tv_sec;
        deadline.tv_nsec -= 1000000000L;
    }

    pthread_mutex_lock(&barrier->mutex);
    if (barrier->active || barrier->parked ||
        (required_members && barrier->members != required_members)) {
        pthread_mutex_unlock(&barrier->mutex);
        return THOR_CHECKPOINT_BUSY;
    }

    barrier->active = 1;
    int result = 0;
    while (barrier->parked < barrier->members &&
           (!required_members || barrier->members == required_members)) {
        const int error = pthread_cond_timedwait(&barrier->changed, &barrier->mutex, &deadline);
        if (error && barrier->parked < barrier->members) {
            result = error == ETIMEDOUT ? THOR_CHECKPOINT_TIMEOUT : THOR_CHECKPOINT_INVALID;
            break;
        }
    }
    if (required_members && barrier->members != required_members)
        result = THOR_CHECKPOINT_INVALID;
    if (!result) {
        pthread_mutex_unlock(&barrier->mutex);
        result = capture(context);
        pthread_mutex_lock(&barrier->mutex);
    }
    barrier->active = 0;
    pthread_cond_broadcast(&barrier->changed);
    pthread_mutex_unlock(&barrier->mutex);
    return result;
}

int thor_checkpoint_capture(ThorCheckpointBarrier *barrier, uint32_t timeout_ms,
                            int (*capture)(void *), void *context) {
    return capture_checkpoint(barrier, 0, timeout_ms, capture, context);
}

int thor_checkpoint_capture_cohort(ThorCheckpointBarrier *barrier, unsigned members,
                                   uint32_t timeout_ms, int (*capture)(void *), void *context) {
    if (!members) return THOR_CHECKPOINT_INVALID;
    return capture_checkpoint(barrier, members, timeout_ms, capture, context);
}
