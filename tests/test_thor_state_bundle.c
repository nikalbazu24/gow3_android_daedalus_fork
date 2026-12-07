/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "thor_state_bundle.h"

#include <assert.h>
#include <string.h>
#include <unistd.h>

static const uint8_t identity[THOR_STATE_IDENTITY_BYTES] = {0x64, 0x6c};
static const uint32_t parts = THOR_STATE_PART_BIT(THOR_STATE_CPU) |
    THOR_STATE_PART_BIT(THOR_STATE_RAM) | THOR_STATE_PART_BIT(THOR_STATE_THREADS);

static int write_cpu(void *context, FILE *cpu, int (*save_parked)(void *), void *parked) {
    assert(fputc('c', cpu) == 'c');
    return context ? save_parked(parked) : 0;
}

static int write_part(void *context, ThorStatePart part, FILE *output) {
    assert(context && (part == THOR_STATE_RAM || part == THOR_STATE_THREADS));
    return fputs(part == THOR_STATE_RAM ? "ram" : "threads", output) == EOF ? -1 : 0;
}

static int read_part(void *context, ThorStatePart part, FILE *input) {
    unsigned *steps = context;
    switch (++*steps) {
    case 1:
        assert(part == THOR_STATE_RAM);
        /* The coordinator must reject a callback that leaves unread bytes. */
        return fgetc(input) == 'r' ? 0 : -1;
    case 11:
        assert(part == THOR_STATE_RAM);
        return fgetc(input) != 'r' || fgetc(input) != 'a' || fgetc(input) != 'm';
    case 12: {
        assert(part == THOR_STATE_THREADS);
        char contents[7];
        return fread(contents, 1, sizeof(contents), input) != sizeof(contents) ||
            memcmp(contents, "threads", sizeof(contents));
    }
    default:
        assert(0);
        return -1;
    }
}

static int resume_cpu(void *context, FILE *cpu) {
    unsigned *steps = context;
    assert(++*steps == 13);
    assert(fgetc(cpu) == 'c' && fgetc(cpu) == EOF && feof(cpu));
    return 0;
}

int main(void) {
    FILE *file = tmpfile();
    assert(file);
    const int fd = fileno(file);
    unsigned steps = 0;

    assert(thor_state_capture_session(fd, 256, parts, identity, write_cpu, write_part, NULL) != 0);
    assert(!thor_state_begin_read(fd, 256, parts, identity));
    assert(ftruncate(fd, 0) == 0);
    assert(thor_state_capture_session(fd, 100, parts, identity, write_cpu, write_part, &steps) != 0);
    assert(!thor_state_begin_read(fd, 256, parts, identity));
    assert(ftruncate(fd, 0) == 0);

    ThorStateBundle *writer = thor_state_begin_write(fd, 256, parts, identity);
    assert(writer && !thor_state_part_stream(writer, THOR_STATE_RAM));
    FILE *cpu = thor_state_part_stream(writer, THOR_STATE_CPU);
    assert(cpu && !thor_state_part_stream(writer, THOR_STATE_CPU));
    assert(thor_state_bundle_close(writer) != 0);
    assert(fputc('c', cpu) == 'c' && thor_state_part_finish(cpu) == 0);
    assert(thor_state_finish_write(writer) != 0);
    assert(thor_state_bundle_close(writer) == 0);
    assert(ftruncate(fd, 0) == 0);

    assert(thor_state_capture_session(fd, 256, parts, identity, write_cpu, write_part, &steps) == 0);
    assert(!thor_state_begin_write(fd, 256, parts, identity));
    assert(!thor_state_begin_read(fd, 106, parts, identity));
    assert(!thor_state_begin_read(fd, 256, parts | THOR_STATE_PART_BIT(THOR_STATE_PCM), identity));
    assert(thor_state_restore_session(fd, 256, parts, identity, read_part, resume_cpu, &steps) != 0);
    assert(steps == 1);
    steps = 10;
    assert(thor_state_restore_session(fd, 256, parts, identity, read_part, resume_cpu, &steps) == 0);
    assert(steps == 13);
    /* Positional I/O leaves the caller's file offset and descriptor untouched. */
    assert(lseek(fd, 0, SEEK_CUR) == 0);
    assert(fclose(file) == 0);
}
