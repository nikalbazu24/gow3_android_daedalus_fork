/* SPDX-License-Identifier: GPL-2.0-or-later */
#if defined(THOR_EXPERIMENTAL_STATE_BUNDLE) && !defined(_WIN32)
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include "thor_state_bundle.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const uint8_t state_magic[8] = {'T', 'H', 'O', 'R', 'S', 'T', 'A', '1'};

typedef struct {
    uint8_t magic[8];
    uint8_t identity[THOR_STATE_IDENTITY_BYTES];
    uint64_t sizes[THOR_STATE_PART_COUNT];
} StateHeader;

_Static_assert(sizeof(StateHeader) == 96, "state bundle header has no padding");
_Static_assert(sizeof(off_t) >= 8 && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__,
               "state bundles use 64-bit little-endian offsets");

struct ThorStateBundle {
    int fd;
    bool writing, failed, finished;
    uint32_t remaining;
    unsigned active;
    uint64_t used, budget;
    StateHeader header;
    uint64_t offsets[THOR_STATE_PART_COUNT];
};

typedef struct {
    ThorStateBundle *bundle;
    ThorStatePart part;
    uint64_t start, position, length;
} PartStream;

static int state_io(int fd, void *buffer, size_t size, uint64_t offset, bool writing) {
    unsigned char *bytes = buffer;
    while (size) {
        const size_t length = size > (size_t)SSIZE_MAX ? (size_t)SSIZE_MAX : size;
        const ssize_t count = writing ? pwrite(fd, bytes, length, (off_t)offset) :
                                        pread(fd, bytes, length, (off_t)offset);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) {
            if (!count) errno = EIO;
            return -1;
        }
        bytes += count;
        offset += (uint64_t)count;
        size -= (size_t)count;
    }
    return 0;
}

static ThorStateBundle *state_begin(int fd, uint64_t budget, uint32_t parts,
                                    const uint8_t *identity, bool writing) {
    struct stat info;
    const uint32_t supported = THOR_STATE_PART_BIT(THOR_STATE_PART_COUNT) - 1;
    const int flags = fcntl(fd, F_GETFL);
    if (flags < 0 || !identity || !parts || (parts & ~supported) ||
        budget < sizeof(StateHeader) || budget > INT64_MAX ||
        fstat(fd, &info) || !S_ISREG(info.st_mode) || info.st_size < 0 ||
        (writing ? (flags & O_ACCMODE) == O_RDONLY || (flags & O_APPEND) || info.st_size != 0 :
                   (flags & O_ACCMODE) == O_WRONLY || (uint64_t)info.st_size > budget)) return NULL;

    ThorStateBundle *bundle = calloc(1, sizeof(*bundle));
    if (!bundle) return NULL;
    bundle->fd = fd;
    bundle->budget = budget;
    bundle->used = sizeof(StateHeader);
    bundle->remaining = parts;
    bundle->writing = writing;
    if (writing) {
        memcpy(bundle->header.magic, state_magic, sizeof(state_magic));
        memcpy(bundle->header.identity, identity, sizeof(bundle->header.identity));
        return bundle;
    }

    if ((uint64_t)info.st_size < sizeof(StateHeader) ||
        state_io(fd, &bundle->header, sizeof(StateHeader), 0, false) ||
        memcmp(bundle->header.magic, state_magic, sizeof(state_magic)) ||
        memcmp(bundle->header.identity, identity, sizeof(bundle->header.identity))) goto invalid;
    for (unsigned i = 0; i < THOR_STATE_PART_COUNT; ++i) {
        const uint64_t size = bundle->header.sizes[i];
        if ((size != 0) != ((parts & THOR_STATE_PART_BIT(i)) != 0) ||
            size > (uint64_t)info.st_size - bundle->used) goto invalid;
        bundle->offsets[i] = bundle->used;
        bundle->used += size;
    }
    if (bundle->used == (uint64_t)info.st_size) return bundle;
invalid:
    free(bundle);
    return NULL;
}

ThorStateBundle *thor_state_begin_write(int fd, uint64_t budget, uint32_t parts,
                                         const uint8_t *identity) {
    return state_begin(fd, budget, parts, identity, true);
}

ThorStateBundle *thor_state_begin_read(int fd, uint64_t budget, uint32_t parts,
                                        const uint8_t *identity) {
    return state_begin(fd, budget, parts, identity, false);
}

static ssize_t part_read(void *opaque, char *buffer, size_t count) {
    PartStream *part = opaque;
    const uint64_t remaining = part->length - part->position;
    if (count > remaining) count = (size_t)remaining;
    if (state_io(part->bundle->fd, buffer, count, part->start + part->position, false)) {
        part->bundle->failed = true;
        return -1;
    }
    part->position += count;
    return (ssize_t)count;
}

static ssize_t part_write(void *opaque, const char *buffer, size_t count) {
    PartStream *part = opaque;
    ThorStateBundle *bundle = part->bundle;
    if (count > part->length - part->position) {
        errno = EFBIG;
        bundle->failed = true;
        return -1;
    }
    if (state_io(bundle->fd, (void *)buffer, count, part->start + part->position, true)) {
        bundle->failed = true;
        return -1;
    }
    part->position += count;
    return (ssize_t)count;
}

static int part_close(void *opaque) {
    PartStream *part = opaque;
    ThorStateBundle *bundle = part->bundle;
    if (bundle->writing) {
        if (!part->position) bundle->failed = true;
        bundle->header.sizes[part->part] = part->position;
        bundle->used += part->position;
        bundle->remaining &= ~THOR_STATE_PART_BIT(part->part);
    }
    --bundle->active;
    free(part);
    return bundle->failed ? -1 : 0;
}

#ifdef __BIONIC__
static int part_read_bionic(void *opaque, char *buffer, int count) {
    return (int)part_read(opaque, buffer, (size_t)count);
}

static int part_write_bionic(void *opaque, const char *buffer, int count) {
    return (int)part_write(opaque, buffer, (size_t)count);
}
#endif

FILE *thor_state_part_stream(ThorStateBundle *bundle, ThorStatePart part) {
    if (!bundle || bundle->failed || bundle->finished || (unsigned)part >= THOR_STATE_PART_COUNT ||
        !(bundle->remaining & THOR_STATE_PART_BIT(part))) return NULL;
    if (bundle->writing && (bundle->active || (bundle->remaining & (THOR_STATE_PART_BIT(part) - 1))))
        return NULL;
    PartStream *stream = malloc(sizeof(*stream));
    if (!stream) return NULL;
    *stream = (PartStream){bundle, part, bundle->writing ? bundle->used : bundle->offsets[part], 0,
                          bundle->writing ? bundle->budget - bundle->used : bundle->header.sizes[part]};
#ifdef __BIONIC__
    FILE *file = funopen(stream, bundle->writing ? NULL : part_read_bionic,
                         bundle->writing ? part_write_bionic : NULL, NULL, part_close);
#else
    const cookie_io_functions_t ops = {.read = bundle->writing ? NULL : part_read,
                                       .write = bundle->writing ? part_write : NULL,
                                       .close = part_close};
    FILE *file = fopencookie(stream, bundle->writing ? "wb" : "rb", ops);
#endif
    if (!file) free(stream);
    else ++bundle->active;
    return file;
}

int thor_state_part_finish(FILE *stream) {
    if (!stream) return -1;
    const int error = ferror(stream);
    return fclose(stream) || error ? -1 : 0;
}

int thor_state_finish_write(ThorStateBundle *bundle) {
    struct stat info;
    if (!bundle || !bundle->writing || bundle->failed || bundle->finished || bundle->active ||
        bundle->remaining || fstat(bundle->fd, &info) || (uint64_t)info.st_size != bundle->used) return -1;
    if (state_io(bundle->fd, &bundle->header, sizeof(bundle->header), 0, true)) {
        bundle->failed = true;
        return -1;
    }
    bundle->finished = true;
    return 0;
}

int thor_state_bundle_close(ThorStateBundle *bundle) {
    if (!bundle || bundle->active) return -1;
    free(bundle);
    return 0;
}

typedef struct {
    ThorStateBundle *bundle;
    FILE *cpu;
    ThorStatePartIo capture;
    void *context;
    bool complete;
} SessionCapture;

static int save_parked(void *opaque) {
    SessionCapture *session = opaque;
    FILE *cpu = session->cpu;
    session->cpu = NULL;
    session->complete = false;
    if (thor_state_part_finish(cpu)) return -1;
    for (unsigned i = THOR_STATE_RAM; i < THOR_STATE_PART_COUNT; ++i) {
        if (!(session->bundle->remaining & THOR_STATE_PART_BIT(i))) continue;
        FILE *part = thor_state_part_stream(session->bundle, (ThorStatePart)i);
        if (!part) return -1;
        const int saved = session->capture(session->context, (ThorStatePart)i, part);
        if (thor_state_part_finish(part) || saved) return -1;
    }
    session->complete = true;
    return 0;
}

static bool state_session_parts(uint32_t parts) {
    const uint32_t core = THOR_STATE_PART_BIT(THOR_STATE_CPU) | THOR_STATE_PART_BIT(THOR_STATE_RAM) |
                          THOR_STATE_PART_BIT(THOR_STATE_THREADS);
    return (parts & core) == core;
}

int thor_state_capture_session(int fd, uint64_t budget, uint32_t parts, const uint8_t *identity,
                                ThorStateCaptureCpu capture_cpu, ThorStatePartIo capture_part,
                                void *context) {
    if (!capture_cpu || !capture_part || !state_session_parts(parts)) return -1;
    ThorStateBundle *bundle = thor_state_begin_write(fd, budget, parts, identity);
    if (!bundle) return -1;
    SessionCapture session = {bundle, thor_state_part_stream(bundle, THOR_STATE_CPU), capture_part,
                              context, false};
    int result = session.cpu ? capture_cpu(context, session.cpu, save_parked, &session) : -1;
    if (session.cpu) thor_state_part_finish(session.cpu);
    if (!result && (!session.complete || thor_state_finish_write(bundle))) result = -1;
    thor_state_bundle_close(bundle);
    return result;
}

int thor_state_restore_session(int fd, uint64_t budget, uint32_t parts, const uint8_t *identity,
                                ThorStatePartIo restore_part, ThorStateResumeCpu resume_cpu,
                                void *context) {
    if (!restore_part || !resume_cpu || !state_session_parts(parts)) return -1;
    ThorStateBundle *bundle = thor_state_begin_read(fd, budget, parts, identity);
    if (!bundle) return -1;
    int result = -1;
    // Validate assets before creating mappings. Prepare the remaining native
    // components before the CPU callback can release the activation barrier.
    const ThorStatePart order[] = {THOR_STATE_FILES, THOR_STATE_RAM, THOR_STATE_THREADS,
                                   THOR_STATE_PCM, THOR_STATE_AJM, THOR_STATE_GPU};
    for (size_t i = 0; i < sizeof(order) / sizeof(order[0]); ++i) {
        const ThorStatePart part = order[i];
        if (!(parts & THOR_STATE_PART_BIT(part))) continue;
        FILE *stream = thor_state_part_stream(bundle, part);
        if (!stream) goto done;
        const int status = restore_part(context, part, stream);
        const bool unread = !status && fgetc(stream) != EOF;
        if (thor_state_part_finish(stream) || status || unread) goto done;
    }
    FILE *cpu = thor_state_part_stream(bundle, THOR_STATE_CPU);
    if (cpu) {
        result = resume_cpu(context, cpu);
        if (thor_state_part_finish(cpu) && !result) result = -1;
    }
done:
    thor_state_bundle_close(bundle);
    return result;
}
#endif
