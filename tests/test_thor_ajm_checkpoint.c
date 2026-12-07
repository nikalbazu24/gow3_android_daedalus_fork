/* SPDX-License-Identifier: GPL-2.0-or-later */
#undef NDEBUG
#include "../src/runtime_ajm.c"
#include <assert.h>

enum { CONTEXT = 1, MP3 = 1, AT9 = (CODEC_AT9 << 14) | 2, BUDGET = 512 * 1024 };
enum { AT9_FRAME_BYTES = 24, AT9_SAMPLES = 64 };
static unsigned char mp3[1 << 16];
static uint32_t mp3_size;
static unsigned char atrac[AT9_FRAME_BYTES * 2 + 8];

uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *name) {
    for (size_t i = 0; i < count; ++i) {
        if (!strcmp(table[i].name, name)) return (uintptr_t)table[i].function;
    }
    return 0;
}

static void put_bits(unsigned char *out, unsigned *cursor, unsigned value, unsigned width) {
    while (width) {
        unsigned bit = (*cursor)++;
        out[bit / 8] |= (unsigned char)(((value >> --width) & 1) << (7 - bit % 8));
    }
}

/* Generate a mono ATRAC9 superframe with one spectral impulse followed by
 * zero coefficients. The second frame depends on the decoder's overlap. */
static void make_at9_frame(unsigned char *out, unsigned second) {
    unsigned bit = 0;
    put_bits(out, &bit, second << 1, 2); /* first-in-superframe and band reuse */
    put_bits(out, &bit, 0, 5); /* minimum band count, no band extension */
    put_bits(out, &bit, 0, 29); /* flat gradient and no extension data */
    put_bits(out, &bit, 1, 2); /* fixed-length scale factors */
    put_bits(out, &bit, 3, 2); /* five bits per factor */
    for (unsigned i = 0; i < 4; ++i) put_bits(out, &bit, 15, 5);
    for (unsigned i = 0; i < 8; ++i) put_bits(out, &bit, !second && !i ? 28000 : 0, 16);
    assert((bit + 7) / 8 == AT9_FRAME_BYTES);
}

static void prepare_inputs(void) {
    FILE *file = fopen("tests/data/sine.mp3", "rb");
    assert(file);
    mp3_size = (uint32_t)fread(mp3, 1, sizeof(mp3), file);
    assert(mp3_size > 4000 && feof(file));
    assert(fclose(file) == 0);
    make_at9_frame(atrac, 0);
    make_at9_frame(atrac + AT9_FRAME_BYTES, 1);
}

typedef struct {
    int16_t pcm[1152 * 2];
    SidebandStream stream;
    SidebandGapless gapless;
} Decoded;

static Decoded decode(unsigned instance, void *source, size_t size, uint32_t *pending) {
    const uint64_t flags = (UINT64_C(1) << 47) | (UINT64_C(1) << 45);
    unsigned char batch[256], side[64] = {0};
    Decoded decoded = {0};
    unsigned char *end = job_run(batch, instance, flags, source, size, decoded.pcm, sizeof(decoded.pcm),
                                 side, sizeof(side), NULL);
    uint32_t id;
    assert(ajm_batch_start(CONTEXT, batch, (uint32_t)(end - batch), 0, NULL, &id) == 0);
    SidebandResult status;
    memcpy(&status, side, sizeof(status));
    assert(status.result == 0);
    memcpy(&decoded.stream, side + 8, sizeof(decoded.stream));
    memcpy(&decoded.gapless, side + 24, sizeof(decoded.gapless));
    if (pending) *pending = id;
    else assert(ajm_batch_wait(CONTEXT, id, 0, NULL) == 0);
    return decoded;
}

static unsigned mp3_checkpoint_offset(void) {
    unsigned offset = 0;
    for (unsigned f = 0; f < 5; ++f) {
        Mp3Frame parsed;
        assert(runtime_mp3_parse(mp3 + offset, mp3_size - offset, 0, 1, &parsed) == 0);
        offset += parsed.frame_size;
    }
    return offset;
}

static void create_ajm(void) {
    uint32_t id;
    assert(ajm_initialize(0, &id) == 0 && id == CONTEXT);
    assert(ajm_module_register(CONTEXT, CODEC_MP3, 0) == 0);
    assert(ajm_module_register(CONTEXT, CODEC_AT9, 0) == 0);
    assert(ajm_instance_create(CONTEXT, CODEC_MP3, 1, &id) == 0 && id == MP3);
    assert(ajm_instance_create(CONTEXT, CODEC_AT9, 1, &id) == 0 && id == AT9);
    unsigned char setup[8] = {0xfe, 0x80, 0x02, 0xe8};
    unsigned char batch[128], side[8];
    unsigned char *end = job_control(batch, AT9, UINT64_C(1) << 14,
                                     setup, sizeof(setup), side, sizeof(side), NULL);
    assert(ajm_batch_start(CONTEXT, batch, (uint32_t)(end - batch), 0, NULL, &id) == 0);
    assert(ajm_batch_wait(CONTEXT, id, 0, NULL) == 0);
}

static void compare_continuation(FILE *expected, int writing) {
    const unsigned offset = mp3_checkpoint_offset();
    Decoded audio[2] = {
        decode(MP3, mp3 + offset, mp3_size - offset, NULL),
        decode(AT9, atrac + AT9_FRAME_BYTES, AT9_FRAME_BYTES, NULL),
    };
    assert(audio[0].stream.output_written > 0 && audio[0].stream.total_decoded_samples > 1152);
    assert(audio[1].stream.input_consumed == AT9_FRAME_BYTES &&
           audio[1].stream.output_written == 2 * AT9_SAMPLES &&
           audio[1].stream.total_decoded_samples == 2 * AT9_SAMPLES);
    int nonzero = 0;
    for (unsigned i = 0; i < AT9_SAMPLES; ++i) nonzero |= audio[1].pcm[i] != 0;
    assert(nonzero);
    if (writing) {
        assert(fwrite(audio, sizeof(audio), 1, expected) == 1);
    } else {
        Decoded baseline[2];
        assert(fread(baseline, sizeof(baseline), 1, expected) == 1);
        for (unsigned i = 0; i < 2; ++i) {
            assert(memcmp(audio[i].pcm, baseline[i].pcm, sizeof(audio[i].pcm)) == 0);
            assert(memcmp(&audio[i].stream, &baseline[i].stream, sizeof(SidebandStream)) == 0);
            assert(memcmp(&audio[i].gapless, &baseline[i].gapless, sizeof(SidebandGapless)) == 0);
        }
    }
}

static void capture(FILE *snapshot, FILE *expected) {
    create_ajm();
    unsigned offset = 0;
    uint32_t batch = 0;
    while (offset < mp3_checkpoint_offset()) {
        Decoded decoded = decode(MP3, mp3 + offset, mp3_size - offset, NULL);
        offset += (unsigned)decoded.stream.input_consumed;
    }
    const Decoded first = decode(AT9, atrac, 2 * AT9_FRAME_BYTES, &batch);
    assert(first.stream.input_consumed == AT9_FRAME_BYTES && batch == 1);
    assert(thor_ajm_checkpoint_write(snapshot, 64) != 0 && ftell(snapshot) == 0);
    assert(thor_ajm_checkpoint_write(snapshot, BUDGET) == 0);
    assert(ajm_batch_wait(CONTEXT, batch, 0, NULL) == 0);
    compare_continuation(expected, 1);
    Instance *decoder = &context(CONTEXT)->instances[MP3];
    ajm_history_append(decoder, mp3, AJM_HISTORY_LIMIT);
    assert(decoder->history_failed && decoder->mp3 && !decoder->history_size);
    const long before = ftell(snapshot);
    assert(thor_ajm_checkpoint_write(snapshot, BUDGET) != 0 && ftell(snapshot) == before);
    mp3_reset(decoder);
    assert(!decoder->history_failed && decoder->mp3 && !decoder->history_size);
    assert(ajm_finalize(CONTEXT) == 0 && history_allocated == 0);
}

static void restore(FILE *snapshot, FILE *expected) {
    assert(thor_ajm_checkpoint_restore(snapshot, BUDGET) == 0);
    assert(ajm_module_register(CONTEXT, CODEC_AT9, 0) == ERR_ALREADY_REGISTERED);
    assert(ajm_batch_wait(CONTEXT, 1, 0, NULL) == 0);
    assert(ajm_batch_wait(CONTEXT, 1, 0, NULL) == ERR_INVALID_BATCH);
    compare_continuation(expected, 0);
    assert(ajm_finalize(CONTEXT) == 0 && history_allocated == 0);
}

int main(int argc, char **argv) {
    assert(argc >= 4);
    prepare_inputs();
    const int writing = strcmp(argv[1], "capture") == 0;
    FILE *snapshot = fopen(argv[2], writing ? "wb" : "rb");
    FILE *expected = fopen(argv[3], writing ? "wb" : "rb");
    assert(snapshot && expected);
    if (writing) capture(snapshot, expected);
    else {
        if (!strcmp(argv[1], "reject")) {
            assert(argc == 5);
            assert(thor_ajm_checkpoint_restore(snapshot, BUDGET) != 0);
            assert(!context(CONTEXT) && !batches[0].used && history_allocated == 0);
            assert(fclose(snapshot) == 0);
            snapshot = fopen(argv[4], "rb");
            assert(snapshot);
        } else assert(!strcmp(argv[1], "restore"));
        restore(snapshot, expected);
    }
    assert(fclose(snapshot) == 0 && fclose(expected) == 0);
}
