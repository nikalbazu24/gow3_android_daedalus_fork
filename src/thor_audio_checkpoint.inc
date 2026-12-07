/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Included by the experimental Bionic FIFO backend. */
#include "thor_audio_checkpoint.h"

static const unsigned char audio_checkpoint_magic[8] = {'T','H','O','R','A','U','D','1'};

typedef struct {
    uint32_t id, type, frames, format, sink, queued;
    uint32_t volume[8];
    uint64_t last_output_age_us;
} AudioCheckpointPort;

_Static_assert(sizeof(AudioCheckpointPort) == 64 && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__,
               "AudioOut checkpoint record is little-endian and has no padding");

typedef struct {
    AudioCheckpointPort port;
    unsigned char *ring;
    size_t capacity;
} AudioCheckpointSlot;

static uint64_t checkpoint_audio_age[PORTS];

static int audio_checkpoint_ring_write(FILE *output, const Port *port, size_t written) {
    if (!written) return 0;
    size_t before_wrap = port->ring_cap - port->ring_head;
    if (before_wrap > written) before_wrap = written;
    size_t after_wrap = written - before_wrap;
    return fwrite(port->ring + port->ring_head, 1, before_wrap, output) == before_wrap &&
           fwrite(port->ring, 1, after_wrap, output) == after_wrap ? 0 : -1;
}

int thor_audio_checkpoint_write(FILE *output, uint64_t budget) {
    AudioCheckpointPort records[PORTS];
    uint32_t count = 0;
    const size_t overhead = sizeof(audio_checkpoint_magic) + 2 * sizeof(uint32_t);
    if (!output || budget < overhead) return -1;
    budget -= overhead;

    int result = -1;
    pthread_mutex_lock(&table_lock);
    if (checkpoint_held) goto done;
    const uint64_t now = now_ns() / 1000;
    for (unsigned id = 0; id < PORTS; ++id) {
        Port *port = &ports[id];
        if (!port->used) continue;
        const size_t bytes = port->sink ? port->ring_len : 0;
        if (port->dump || budget < sizeof(AudioCheckpointPort) ||
            bytes > budget - sizeof(AudioCheckpointPort)) goto done;
        budget -= sizeof(AudioCheckpointPort) + bytes;
        AudioCheckpointPort *record = &records[count++];
        *record = (AudioCheckpointPort){
            .id = id, .type = (uint32_t)port->type, .frames = (uint32_t)port->frames,
            .format = (uint32_t)port->format, .sink = (uint32_t)port->sink, .queued = (uint32_t)bytes,
            .last_output_age_us = port->last_output_us ? now - port->last_output_us : UINT64_MAX,
        };
        for (int c = 0; c < 8; ++c) record->volume[c] = (uint32_t)port->volume[c];
    }
    const uint32_t header[2] = {(uint32_t)initialized, count};
    if (fwrite(audio_checkpoint_magic, sizeof(audio_checkpoint_magic), 1, output) != 1 ||
        fwrite(header, sizeof(header), 1, output) != 1) goto done;
    for (size_t i = 0; i < count; ++i) {
        const AudioCheckpointPort *record = &records[i];
        if (fwrite(record, sizeof(*record), 1, output) != 1 ||
            audio_checkpoint_ring_write(output, &ports[record->id], record->queued)) goto done;
    }
    result = fflush(output) ? -1 : 0;
done:
    pthread_mutex_unlock(&table_lock);
    return result;
}

static int audio_checkpoint_port_read(FILE *input, AudioCheckpointSlot *slot, uint64_t *budget) {
    AudioCheckpointPort *record = &slot->port;
    if (*budget < sizeof(*record) || fread(record, sizeof(*record), 1, input) != 1) return -1;
    *budget -= sizeof(*record);
    int first, last;
    if (record->type > 127 || !port_range((int)record->type, &first, &last) ||
        record->id < (unsigned)first || record->id > (unsigned)last ||
        !record->frames || record->frames > 2048 || (record->frames & 0xff) ||
        record->format > 7 || record->sink > 1 || (!record->sink && record->queued) ||
        record->queued > *budget) return -1;
    for (int c = 0; c < 8; ++c) if (record->volume[c] > VOLUME_0DB) return -1;
    if (!record->sink) return 0;

    Port layout = {0};
    configure_port(&layout, (int)record->type, record->frames, record->format);
    const size_t frame_bytes = (size_t)layout.channels * (size_t)layout.sample_bytes;
    slot->capacity = record->frames * frame_bytes * 16;
    if (record->queued > slot->capacity || record->queued % frame_bytes != 0) return -1;
    *budget -= record->queued;
    slot->ring = malloc(slot->capacity);
    return slot->ring && fread(slot->ring, 1, record->queued, input) == record->queued ? 0 : -1;
}

static int audio_checkpoint_install(AudioCheckpointSlot *slots, unsigned count, int audio_initialized,
                                    int needs_fifo) {
    int fd = -1, result = -1;
    pthread_mutex_lock(&table_lock);
    if (initialized || mixer_started || sdl_ready >= 0 || checkpoint_held) goto done;
    if (needs_fifo) {
        const char *mode = getenv("GOW3_AUDIO");
        const char *path = getenv("GOW3_AUDIO_FIFO");
        if ((mode && !strcmp(mode, "none")) || !path || !*path) goto done;
        fd = open_playback_fifo(path);
        if (fd < 0) goto done;
        struct pollfd readable = {.fd = fd, .events = POLLIN};
        if (poll(&readable, 1, 0) != 0) goto done;
    }

    unsigned prepared = 0;
    for (; prepared < count; ++prepared) {
        const AudioCheckpointPort *record = &slots[prepared].port;
        Port *port = &ports[record->id];
        if (pthread_mutex_init(&port->lock, NULL) != 0) break;
        if (record->sink && pthread_mutex_init(&port->ring_lock, NULL) != 0) {
            pthread_mutex_destroy(&port->lock);
            break;
        }
    }
    if (prepared != count) {
        while (prepared) {
            const AudioCheckpointPort *record = &slots[--prepared].port;
            if (record->sink) pthread_mutex_destroy(&ports[record->id].ring_lock);
            pthread_mutex_destroy(&ports[record->id].lock);
        }
        goto done;
    }
    for (unsigned i = 0; i < count; ++i) {
        AudioCheckpointSlot *slot = &slots[i];
        const AudioCheckpointPort *record = &slot->port;
        Port *port = &ports[record->id];
        configure_port(port, (int)record->type, record->frames, record->format);
        for (int c = 0; c < 8; ++c) port->volume[c] = (int32_t)record->volume[c];
        port->sink = (int)record->sink;
        port->ring = slot->ring;
        slot->ring = NULL;
        port->ring_cap = slot->capacity;
        port->ring_len = record->queued;
        port->stats = getenv("GOW3_AUDIO_STATS") != NULL;
        checkpoint_audio_age[record->id] = record->last_output_age_us;
    }
    initialized = audio_initialized;
    checkpoint_held = 1;
    ports_opened = count;
    if (fd >= 0) {
        fifo_fd = fd;
        sdl_ready = 1;
        fd = -1;
    }
    result = 0;
done:
    if (fd >= 0) close(fd);
    pthread_mutex_unlock(&table_lock);
    return result;
}

int thor_audio_checkpoint_restore(FILE *input, uint64_t budget) {
    const size_t overhead = sizeof(audio_checkpoint_magic) + 2 * sizeof(uint32_t);
    if (!input || budget < overhead) return -1;
    budget -= overhead;

    unsigned char magic[sizeof(audio_checkpoint_magic)];
    uint32_t header[2];
    if (fread(magic, sizeof(magic), 1, input) != 1 ||
        memcmp(magic, audio_checkpoint_magic, sizeof(magic)) ||
        fread(header, sizeof(header), 1, input) != 1 ||
        header[0] > 1 || header[1] > PORTS || (!header[0] && header[1])) return -1;
    const unsigned count = header[1];
    int result = -1, needs_fifo = 0;
    AudioCheckpointSlot slots[PORTS] = {0};
    for (unsigned i = 0; i < count; ++i) {
        if (audio_checkpoint_port_read(input, &slots[i], &budget) ||
            (i && slots[i - 1].port.id >= slots[i].port.id)) goto done;
        needs_fifo |= (int)slots[i].port.sink;
    }
    if (fgetc(input) != EOF || ferror(input)) goto done;
    result = audio_checkpoint_install(slots, count, (int)header[0], needs_fifo);
done:
    for (unsigned i = 0; i < count; ++i) free(slots[i].ring);
    return result;
}

int thor_audio_checkpoint_activate(void) {
    pthread_mutex_lock(&table_lock);
    int result = -1;
    if (checkpoint_held && (fifo_fd < 0 || start_mixer())) {
        const uint64_t now = now_ns() / 1000;
        for (unsigned id = 0; id < PORTS; ++id) {
            if (!ports[id].used) continue;
            const uint64_t age = checkpoint_audio_age[id];
            ports[id].last_output_us = age == UINT64_MAX ? 0 : age >= now ? 1 : now - age;
        }
        checkpoint_held = 0;
        result = 0;
    }
    pthread_mutex_unlock(&table_lock);
    return result;
}
