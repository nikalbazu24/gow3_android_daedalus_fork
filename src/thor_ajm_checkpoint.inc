/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "thor_ajm_checkpoint.h"

/* Bound both live storage and restore work. A decoder whose history is lost
 * stays unsnapshotable until the guest resets or destroys it. */
#define AJM_HISTORY_LIMIT (2u * 1024u * 1024u)
#define AJM_HISTORY_TOTAL (16u * 1024u * 1024u)
#define AJM_AT9_SUPERFRAME_MAX 16384u
#define AJM_CHECKPOINT_INSTANCE_LIMIT 256u
static size_t history_allocated;
static const unsigned char ajm_checkpoint_magic[8] = {'T','H','O','R','A','J','M','1'};

static void ajm_history_reset(Instance *in) {
    free(in->history);
    history_allocated -= in->history_capacity;
    in->history = NULL;
    in->history_size = in->history_capacity = 0;
    in->history_failed = 0;
}

static void ajm_history_fail(Instance *in) {
    ajm_history_reset(in);
    in->history_failed = 1;
}

static int ajm_history_allocate(Instance *in, size_t capacity) {
    const size_t growth = capacity - in->history_capacity;
    if (growth > AJM_HISTORY_TOTAL - history_allocated) return -1;
    unsigned char *data = realloc(in->history, capacity);
    if (!data) return -1;
    in->history = data;
    in->history_capacity = capacity;
    history_allocated += growth;
    return 0;
}

static void ajm_history_append(Instance *in, const unsigned char *bytes, uint32_t size) {
    if (in->history_failed) return;
    if (!size || size > AJM_HISTORY_LIMIT - sizeof(size) ||
        in->history_size > AJM_HISTORY_LIMIT - sizeof(size) - size) {
        ajm_history_fail(in);
        return;
    }
    const size_t needed = in->history_size + sizeof(size) + size;
    if (needed > in->history_capacity) {
        size_t capacity = in->history_capacity ? in->history_capacity : 1024;
        while (capacity < needed) capacity *= 2;
        if (ajm_history_allocate(in, capacity) &&
            (capacity == needed || ajm_history_allocate(in, needed))) {
            ajm_history_fail(in);
            return;
        }
    }
    memcpy(in->history + in->history_size, &size, sizeof(size));
    memcpy(in->history + in->history_size + sizeof(size), bytes, size);
    in->history_size = needed;
}

typedef struct {
    uint32_t slot, codec, format, channels_hint, gapless_loop, codec_flags, initialized;
    uint32_t frames, superframe_remain, mp3_header, mp3_bitrate, history_size;
    uint64_t total_samples;
    uint32_t channels, channel_config, sample_rate, superframe_size, frames_per_superframe, frame_samples, word_length;
    unsigned char config[4];
    SidebandGapless gapless_init, gapless;
} AjmInstanceRecord;

_Static_assert(sizeof(AjmInstanceRecord) == 104 && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__,
               "AJM checkpoint record is little-endian and has no padding");

static AjmInstanceRecord ajm_record(unsigned slot, const Instance *in) {
    AjmInstanceRecord record = {
        .slot = slot, .codec = (uint32_t)in->codec, .format = (uint32_t)in->format,
        .channels_hint = (uint32_t)in->channels_hint, .gapless_loop = (uint32_t)in->gapless_loop,
        .codec_flags = in->codec_flags, .initialized = (uint32_t)in->initialized,
        .frames = in->frames, .superframe_remain = in->superframe_remain,
        .mp3_header = in->mp3_header, .mp3_bitrate = in->mp3_bitrate,
        .history_size = (uint32_t)in->history_size, .total_samples = in->total_samples,
        .channels = (uint32_t)in->info.channels, .channel_config = (uint32_t)in->info.channelConfigIndex,
        .sample_rate = (uint32_t)in->info.samplingRate, .superframe_size = (uint32_t)in->info.superframeSize,
        .frames_per_superframe = (uint32_t)in->info.framesInSuperframe, .frame_samples = (uint32_t)in->info.frameSamples,
        .word_length = (uint32_t)in->info.wlength,
        .gapless_init = in->gapless_init, .gapless = in->gapless,
    };
    memcpy(record.config, in->config, sizeof(record.config));
    return record;
}

static int ajm_budget_take(uint64_t *budget, uint64_t size) {
    if (size > *budget) return -1;
    *budget -= size;
    return 0;
}

int thor_ajm_checkpoint_write(FILE *output, uint64_t budget) {
    uint32_t counts[MAX_CONTEXTS + 1] = {0};
    uint32_t header[2] = {0};
    unsigned instance_total = 0;
    if (!output || ajm_budget_take(&budget, sizeof(ajm_checkpoint_magic) + sizeof(header))) return -1;
    int result = -1;
    pthread_mutex_lock(&lock);
    for (unsigned id = 1; id <= MAX_CONTEXTS; ++id) {
        const Context *ctx = contexts[id];
        if (!ctx) continue;
        ++header[0];
        if (ajm_budget_take(&budget, 3 * sizeof(uint32_t))) goto done;
        for (unsigned slot = 1; slot <= MAX_INSTANCES; ++slot) {
            const Instance *in = &ctx->instances[slot];
            if (!in->used) continue;
            if (++instance_total > AJM_CHECKPOINT_INSTANCE_LIMIT || in->history_failed ||
                ajm_budget_take(&budget, sizeof(AjmInstanceRecord) + in->history_size)) goto done;
            ++counts[id];
        }
    }
    for (unsigned i = 0; i < MAX_BATCHES; ++i) if (batches[i].used) ++header[1];
    if (ajm_budget_take(&budget, header[1] * 3 * sizeof(uint32_t))) goto done;

    if (fwrite(ajm_checkpoint_magic, sizeof(ajm_checkpoint_magic), 1, output) != 1 ||
        fwrite(header, sizeof(header), 1, output) != 1) goto done;
    for (unsigned id = 1; id <= MAX_CONTEXTS; ++id) {
        const Context *ctx = contexts[id];
        if (!ctx) continue;
        uint32_t registered = 0;
        for (unsigned codec = 0; codec < 24; ++codec)
            if (ctx->registered[codec]) registered |= UINT32_C(1) << codec;
        const uint32_t fields[3] = {id, registered, counts[id]};
        if (fwrite(fields, sizeof(fields), 1, output) != 1) goto done;
        for (unsigned slot = 1; slot <= MAX_INSTANCES; ++slot) {
            const Instance *in = &ctx->instances[slot];
            if (!in->used) continue;
            const AjmInstanceRecord record = ajm_record(slot, in);
            if (fwrite(&record, sizeof(record), 1, output) != 1 ||
                (in->history_size && fwrite(in->history, 1, in->history_size, output) != in->history_size))
                goto done;
        }
    }
    for (unsigned i = 0; i < MAX_BATCHES; ++i) {
        if (!batches[i].used) continue;
        const uint32_t fields[3] = {i, (uint32_t)batches[i].context, (uint32_t)batches[i].canceled};
        if (fwrite(fields, sizeof(fields), 1, output) != 1) goto done;
    }
    result = fflush(output) ? -1 : 0;
done:
    pthread_mutex_unlock(&lock);
    return result;
}

static int ajm_replay_history(Instance *in) {
    if (!in->history_size) return in->codec == CODEC_AT9 && in->frames ? -1 : 0;
    size_t cursor = 0;
    uint32_t phase = 0;
    uint32_t remaining = (uint32_t)in->info.superframeSize;
    unsigned char at9_frame_data[2 * AJM_AT9_SUPERFRAME_MAX] = {0};
    while (cursor < in->history_size) {
        uint32_t size;
        if (in->history_size - cursor < sizeof(size)) return -1;
        memcpy(&size, in->history + cursor, sizeof(size));
        cursor += sizeof(size);
        if (!size || size > in->history_size - cursor) return -1;
        const unsigned char *data = in->history + cursor;
        if (in->codec == CODEC_MP3) {
            Mp3Frame info;
            float discarded[1152 * 2];
            if (runtime_mp3_parse(data, size, 0, 1, &info) || info.frame_size != size) return -1;
            int channels = (int)info.num_channels;
            if (runtime_mp3_decode(in->mp3, data, (int)size, discarded, 1152, &channels) < 0 ||
                channels != (int)info.num_channels) return -1;
        } else {
            int16_t discarded[256 * 8];
            int used = 0;
            if (size > remaining) return -1;
            memcpy(at9_frame_data, data, size);
            if (Atrac9Decode(in->handle, at9_frame_data, discarded, &used) || used != (int)size) return -1;
            memset(at9_frame_data, 0, size);
            remaining -= size;
            if (++phase == (uint32_t)in->info.framesInSuperframe) {
                phase = 0;
                remaining = (uint32_t)in->info.superframeSize;
            }
        }
        cursor += size;
    }
    return in->codec == CODEC_AT9 && (in->frames != phase || in->superframe_remain != remaining) ? -1 : 0;
}

static int ajm_restore_instance(Instance *in, const AjmInstanceRecord *r, FILE *input) {
    if (r->codec > CODEC_AT9 || r->format > FORMAT_FLOAT || r->channels_hint > 15 ||
        r->gapless_loop > 1 || r->initialized > 1 || r->history_size > AJM_HISTORY_LIMIT ||
        (!r->initialized && r->history_size) || r->channels > 8 || r->channel_config >= 6 ||
        r->sample_rate > 192000 || r->superframe_size > AJM_AT9_SUPERFRAME_MAX ||
        r->superframe_remain > r->superframe_size || r->frames_per_superframe > 8 ||
        (r->frames && r->frames >= r->frames_per_superframe) ||
        r->frame_samples > 1152 || r->word_length > 32) return -1;
    in->used = 1;
    in->codec = (int)r->codec;
    in->format = (int)r->format;
    in->channels_hint = (int)r->channels_hint;
    in->gapless_loop = (int)r->gapless_loop;
    in->codec_flags = r->codec_flags;
    in->initialized = (int)r->initialized;
    in->frames = r->frames;
    in->superframe_remain = r->superframe_remain;
    in->mp3_header = r->mp3_header;
    in->mp3_bitrate = r->mp3_bitrate;
    in->total_samples = r->total_samples;
    in->gapless_init = r->gapless_init;
    in->gapless = r->gapless;
    memcpy(in->config, r->config, sizeof(in->config));
    if (in->codec == CODEC_MP3) {
        if (!in->initialized || r->channels > 2 || r->frames || r->frames_per_superframe > 1) return -1;
        in->mp3 = runtime_mp3_open();
        if (!in->mp3) return -1;
        in->info.channels = (int)r->channels;
        in->info.samplingRate = (int)r->sample_rate;
        in->info.frameSamples = (int)r->frame_samples;
        in->info.framesInSuperframe = (int)r->frames_per_superframe;
        in->info.superframeSize = (int)r->superframe_size;
    } else if (in->initialized) {
        in->handle = at9_open(in->config, &in->info);
        if (!in->handle || in->info.frameSamples > 256 ||
            (uint32_t)in->info.channels != r->channels ||
            (uint32_t)in->info.channelConfigIndex != r->channel_config ||
            (uint32_t)in->info.samplingRate != r->sample_rate ||
            (uint32_t)in->info.superframeSize != r->superframe_size ||
            (uint32_t)in->info.framesInSuperframe != r->frames_per_superframe ||
            (uint32_t)in->info.frameSamples != r->frame_samples ||
            (uint32_t)in->info.wlength != r->word_length) return -1;
    } else if (r->channels || r->sample_rate || r->frame_samples || r->superframe_size ||
               r->frames_per_superframe || r->channel_config || r->word_length) return -1;
    if (r->history_size) {
        if (ajm_history_allocate(in, r->history_size) ||
            fread(in->history, 1, r->history_size, input) != r->history_size) return -1;
        in->history_size = r->history_size;
    }
    return ajm_replay_history(in);
}

static int ajm_restore_contexts(Context **staged, FILE *input, unsigned count, uint64_t *budget) {
    uint32_t last_id = 0;
    unsigned instance_total = 0;
    for (unsigned i = 0; i < count; ++i) {
        uint32_t fields[3];
        if (ajm_budget_take(budget, sizeof(fields)) || fread(fields, sizeof(fields), 1, input) != 1 ||
            fields[0] <= last_id || fields[0] > MAX_CONTEXTS || fields[1] >> 24 ||
            fields[2] > AJM_CHECKPOINT_INSTANCE_LIMIT - instance_total) return -1;
        instance_total += fields[2];
        last_id = fields[0];
        Context *ctx = calloc(1, sizeof(*ctx));
        if (!ctx) return -1;
        staged[last_id] = ctx;
        for (unsigned codec = 0; codec < 24; ++codec)
            ctx->registered[codec] = (int)((fields[1] >> codec) & 1);
        uint32_t last_slot = 0;
        for (unsigned k = 0; k < fields[2]; ++k) {
            AjmInstanceRecord record;
            if (ajm_budget_take(budget, sizeof(record)) || fread(&record, sizeof(record), 1, input) != 1 ||
                record.slot <= last_slot || record.slot > MAX_INSTANCES ||
                ajm_budget_take(budget, record.history_size) ||
                ajm_restore_instance(&ctx->instances[record.slot], &record, input)) return -1;
            last_slot = record.slot;
        }
    }
    return 0;
}

static int ajm_restore_batches(Batch *staged, FILE *input, unsigned count, uint64_t *budget) {
    uint32_t next = 0;
    for (unsigned i = 0; i < count; ++i) {
        uint32_t fields[3];
        if (ajm_budget_take(budget, sizeof(fields)) || fread(fields, sizeof(fields), 1, input) != 1 ||
            fields[0] < next || fields[0] >= MAX_BATCHES || !fields[1] ||
            fields[1] > MAX_CONTEXTS || fields[2] > 1) return -1;
        next = fields[0] + 1;
        staged[fields[0]] = (Batch){1, (int)fields[1], (int)fields[2]};
    }
    return 0;
}

int thor_ajm_checkpoint_restore(FILE *input, uint64_t budget) {
    unsigned char magic[sizeof(ajm_checkpoint_magic)];
    uint32_t header[2];
    if (!input || ajm_budget_take(&budget, sizeof(magic) + sizeof(header)) ||
        fread(magic, sizeof(magic), 1, input) != 1 || memcmp(magic, ajm_checkpoint_magic, sizeof(magic)) ||
        fread(header, sizeof(header), 1, input) != 1 || header[0] > MAX_CONTEXTS ||
        header[1] > MAX_BATCHES) return -1;
    Context *staged[MAX_CONTEXTS + 1] = {0};
    Batch staged_batches[MAX_BATCHES] = {0};
    int result = -1;
    pthread_mutex_lock(&lock);
    for (unsigned i = 1; i <= MAX_CONTEXTS; ++i) if (contexts[i]) goto done;
    for (unsigned i = 0; i < MAX_BATCHES; ++i) if (batches[i].used) goto done;
    if (ajm_restore_contexts(staged, input, header[0], &budget) ||
        ajm_restore_batches(staged_batches, input, header[1], &budget) ||
        fgetc(input) != EOF || ferror(input)) goto done;
    memcpy(contexts, staged, sizeof(contexts));
    memcpy(batches, staged_batches, sizeof(batches));
    result = 0;
done:
    if (result) {
        for (unsigned i = 1; i <= MAX_CONTEXTS; ++i) {
            if (!staged[i]) continue;
            for (unsigned slot = 1; slot <= MAX_INSTANCES; ++slot) instance_release(&staged[i]->instances[slot]);
            free(staged[i]);
        }
    }
    pthread_mutex_unlock(&lock);
    return result;
}
