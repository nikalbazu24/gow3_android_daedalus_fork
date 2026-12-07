/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "runtime.h"
#include "thor_audio_checkpoint.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define FRAMES 256
#define MAIN_HANDLE INT32_C(0x20000000)
#define MUSIC_HANDLE INT32_C(0x20010008)
#define BUDGET (1u << 20)

typedef int32_t (ABI *AudioInit)(void);
typedef int32_t (ABI *AudioOpen)(int32_t, int32_t, int32_t, uint32_t, uint32_t, uint32_t);
typedef int32_t (ABI *AudioClose)(int32_t);
typedef int32_t (ABI *AudioOutput)(int32_t, const void *);
typedef int32_t (ABI *AudioVolume)(int32_t, int32_t, const int32_t *);
typedef int32_t (ABI *AudioLastTime)(int32_t, uint64_t *);

static AudioInit init;
static AudioOpen open_port;
static AudioClose close_port;
static AudioOutput output;
static AudioVolume volume;
static AudioLastTime last_time;

uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *name) {
    for (size_t i = 0; i < count; ++i) {
        if (!strcmp(table[i].name, name)) return (uintptr_t)table[i].function;
    }
    return 0;
}

static void fifo_fill(int fd) {
    unsigned char stale[512] = {0};
    while (write(fd, stale, sizeof(stale)) == sizeof(stale)) {}
    assert(errno == EAGAIN);
}

static void send_stereo(int16_t left, int16_t right) {
    int16_t stereo[FRAMES * 2];
    for (int i = 0; i < FRAMES; ++i) {
        stereo[2 * i] = left;
        stereo[2 * i + 1] = right;
    }
    assert(output(MAIN_HANDLE, stereo) == 2 * FRAMES);
}

static void send_music(int16_t sample) {
    int16_t mono[FRAMES];
    for (int i = 0; i < FRAMES; ++i) mono[i] = sample;
    assert(output(MUSIC_HANDLE, mono) == FRAMES);
}

static void read_fifo(int fd, void *buffer, size_t length) {
    unsigned char *next = buffer;
    while (length) {
        struct pollfd ready = {.fd = fd, .events = POLLIN};
        assert(poll(&ready, 1, 1000) == 1 && (ready.revents & POLLIN));
        const ssize_t bytes = read(fd, next, length);
        assert(bytes > 0);
        length -= (size_t)bytes;
        next += bytes;
    }
}

static void assert_fifo_empty(int fd) {
    unsigned char byte;
    assert(read(fd, &byte, 1) < 0 && errno == EAGAIN);
}

static void capture(FILE *state, int fd) {
    fifo_fill(fd);
    assert(init() == 0);
    assert(open_port(0, 0, 0, FRAMES, 48000, 1) == MAIN_HANDLE);
    assert(open_port(0, 1, 0, FRAMES, 48000, 0) == MUSIC_HANDLE);
    const int32_t gain[8] = {16384};
    assert(volume(MAIN_HANDLE, 1, gain) == 0);
    assert(volume(MUSIC_HANDLE, 1, gain) == 0);
    for (int i = 0; i < 3; ++i) {
        send_stereo((int16_t)(3000 + 2000 * i), (int16_t)(-2000 - 1000 * i));
        send_music((int16_t)(200 + 200 * i));
    }
    assert(thor_audio_checkpoint_write(state, 100) != 0 && ftell(state) == 0);
    assert(thor_audio_checkpoint_write(state, BUDGET) == 0);
}

static void restore(FILE *state, int fd) {
    assert(thor_audio_checkpoint_restore(state, BUDGET) == 0);
    assert(open_port(0, 2, 0, FRAMES, 48000, 0) < 0);
    assert_fifo_empty(fd);
    assert(thor_audio_checkpoint_activate() == 0);
    assert(thor_audio_checkpoint_activate() != 0);
    assert(init() != 0);
    uint64_t played = 0;
    assert(last_time(MAIN_HANDLE, &played) == 0 && played != 0);

    int16_t mixed[4 * FRAMES * 2];
    read_fifo(fd, mixed, sizeof(mixed));
    const int16_t left[4] = {0, 1600, 2700, 3800};
    const int16_t right[4] = {0, -1900, -2800, -3700};
    for (int slot = 0; slot < 4; ++slot) {
        for (int i = 0; i < FRAMES; ++i) {
            assert(mixed[2 * (slot * FRAMES + i)] == left[slot]);
            assert(mixed[2 * (slot * FRAMES + i) + 1] == right[slot]);
        }
    }

    send_stereo(6000, -1000);
    const int fifo_capacity = fcntl(fd, F_GETPIPE_SZ);
    assert(fifo_capacity > 0);
    const int blocks_to_check = fifo_capacity / (FRAMES * 2 * (int)sizeof(int16_t)) + 16;
    int found = 0;
    for (int attempt = 0; attempt < blocks_to_check && !found; ++attempt) {
        int16_t next[FRAMES * 2];
        read_fifo(fd, next, sizeof(next));
        if (next[0] == 3000) {
            for (int i = 0; i < FRAMES; ++i) {
                assert(next[2 * i] == 3000 && next[2 * i + 1] == -1000);
            }
            found = 1;
        }
    }
    assert(found);
    assert(close_port(MAIN_HANDLE) == 0);
    assert(open_port(0, 0, 0, FRAMES, 48000, 1) == MAIN_HANDLE);
}

int main(int argc, char **argv) {
    assert(argc >= 4);
    const char *mode = argv[1];
    const int saving = !strcmp(mode, "capture");
    const int fd = open(argv[3], O_RDWR | O_NONBLOCK);
    assert(fd >= 0 && setenv("GOW3_AUDIO_FIFO", argv[3], 1) == 0);
    unsetenv("GOW3_AUDIO");
    unsetenv("GOW3_AUDIO_DUMP");
    init = (AudioInit)runtime_audio_resolve("sceAudioOutInit");
    open_port = (AudioOpen)runtime_audio_resolve("sceAudioOutOpen");
    close_port = (AudioClose)runtime_audio_resolve("sceAudioOutClose");
    output = (AudioOutput)runtime_audio_resolve("sceAudioOutOutput");
    volume = (AudioVolume)runtime_audio_resolve("sceAudioOutSetVolume");
    last_time = (AudioLastTime)runtime_audio_resolve("sceAudioOutGetLastOutputTime");
    FILE *state = fopen(argv[2], saving ? "wb" : "rb");
    assert(state);
    if (saving) capture(state, fd);
    else if (!strcmp(mode, "reject")) {
        assert(argc == 5);
        assert(thor_audio_checkpoint_restore(state, BUDGET) != 0);
        assert(thor_audio_checkpoint_activate() != 0);
        assert_fifo_empty(fd);
        assert(fclose(state) == 0);
        state = fopen(argv[4], "rb");
        assert(state);
        restore(state, fd);
    } else if (!strcmp(mode, "stale")) {
        const unsigned char byte = 0x31;
        assert(write(fd, &byte, 1) == 1);
        assert(thor_audio_checkpoint_restore(state, BUDGET) != 0);
        unsigned char result = 0;
        assert(read(fd, &result, 1) == 1 && result == byte);
        rewind(state);
        restore(state, fd);
    } else {
        assert(!strcmp(mode, "restore"));
        restore(state, fd);
    }
    assert(fclose(state) == 0 && close(fd) == 0);
}
