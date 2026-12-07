/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef THOR_AOT_CHECKPOINT_H
#define THOR_AOT_CHECKPOINT_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Experimental AOT interface for one root invocation with no arguments.
 * The caller provides an already mapped, readable and writable stack and TLS at the same
 * addresses on both runs. The image and import stubs must also be loaded at
 * matching addresses, with identical contents and import bindings.
 * The checkpoint must come from the private, verified checkpoint store.
 */
typedef struct ThorAotCheckpointPoint {
    uintptr_t stack_base;
    size_t stack_size;
    uintptr_t tls_base;
    /* Zero accepts the return PC from the nominated import when it starts
     * a clean AOT unit. Restore validates the selected PC from the record. */
    uintptr_t resume_pc;
    uint8_t session_identity[32];
} ThorAotCheckpointPoint;

/* Capture once, immediately after the nominated import has returned to the
 * guest within a root invocation. The callback runs before that thread resumes.
 * It may save guest memory, and must neither reenter nor change the guest.
 * Zero means the CPU stream and callback both succeeded. The guest keeps
 * running if capture or the memory callback fails. The caller owns the
 * streams and publishes them together only after success.
 */
int thor_aot_checkpoint_run(const ThorAotCheckpointPoint *point,
                            uintptr_t entry, uintptr_t checkpoint_import,
                            FILE *cpu, int (*save_memory)(void *), void *context,
                            uint64_t *guest_result);

/* Resume on a fresh host thread with guest memory already restored. The
 * original root entry and checkpoint import are not called again.
 */
int thor_aot_checkpoint_resume(const ThorAotCheckpointPoint *point, FILE *cpu,
                               uint64_t *guest_result);

/* Fixed cohort of experimental root invocations. All calls except creation
 * may use different host threads. Destroy only after all calls have returned.
 */
typedef struct ThorAotCheckpointGroup ThorAotCheckpointGroup;
ThorAotCheckpointGroup *thor_aot_checkpoint_group_create(const ThorAotCheckpointPoint *points,
                                                         size_t count);
void thor_aot_checkpoint_group_destroy(ThorAotCheckpointGroup *group);

/* Run a group member on a fresh host thread. Its root invocation must return
 * normally. Each member can own only one thread at a time. Its nominated
 * import can supply repeated safe points.
 */
int thor_aot_checkpoint_group_run(ThorAotCheckpointGroup *group, size_t index,
                                  uintptr_t entry, uintptr_t checkpoint_import,
                                  uint64_t *guest_result);

/* Enter a root invocation from an already attached runtime worker. Register
 * arguments fit in registers and preserve the root return-slot layout.
 * The runtime owns CPU cleanup on this path.
 */
int thor_aot_checkpoint_group_call(ThorAotCheckpointGroup *group, size_t index,
                                   uintptr_t entry, uintptr_t checkpoint_import,
                                   unsigned argc, const uint64_t *args, uint64_t *guest_result);

/* The coordinator calls this outside the cohort. It stages all CPU records
 * and invokes save_memory only while the whole cohort is stopped. A missing
 * or departing member or timeout fails the capture. The caller owns atomic
 * publication of the CPU and RAM streams.
 */
int thor_aot_checkpoint_group_capture(ThorAotCheckpointGroup *group, uint32_t timeout_ms,
                                      FILE *cpu, int (*save_memory)(void *), void *context);

/* Read and validate the whole cohort before starting any guest execution.
 * The caller has already restored guest memory and import stubs. Starts one
 * fresh host thread per point and waits for them to return.
 */
int thor_aot_checkpoint_group_resume(const ThorAotCheckpointPoint *points, size_t count,
                                     FILE *cpu, uint64_t *guest_results);

/* A runtime wrapper can bind a guest thread handle around each continuation.
 * Wrappers own CPU cleanup and must call resume synchronously after binding,
 * or report failure before calling it. Guest execution waits until all
 * wrappers reach resume.
 */
typedef int (*ThorAotResume)(void *context, uint64_t *result);
typedef int (*ThorAotThreadWrapper)(size_t index, ThorAotResume resume, void *resume_context,
                                    void *context, uint64_t *result);
/* Optional host-only callback after every thread binds, before any guest
 * continues. A nonzero result prevents the whole cohort from running. */
typedef int (*ThorAotRestoreReady)(void *context);
int thor_aot_checkpoint_group_resume_bound(const ThorAotCheckpointPoint *points, size_t count,
                                           FILE *cpu, uint64_t *guest_results,
                                           ThorAotThreadWrapper wrap, void *context,
                                           ThorAotRestoreReady ready, void *ready_context);

#ifdef __cplusplus
}
#endif
#endif
