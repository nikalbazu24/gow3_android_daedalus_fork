/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef THOR_AUDIO_CHECKPOINT_H
#define THOR_AUDIO_CHECKPOINT_H

#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Experimental Bionic AudioOut state. Pause guest writers before capture.
 * Restore in a fresh runtime with a fresh app-side playback FIFO. The PCM
 * already handed to the host player and decoder state are outside this API.
 */
int thor_audio_checkpoint_write(FILE *output, uint64_t budget);
int thor_audio_checkpoint_restore(FILE *input, uint64_t budget);
/* Call after other subsystems are ready and before releasing guest threads. */
int thor_audio_checkpoint_activate(void);

#ifdef __cplusplus
}
#endif
#endif
