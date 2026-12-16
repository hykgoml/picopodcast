#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_SIMD
#include "decoder.h"
#include <string.h>

static void fill(decoder_t *d) {
    while (d->have < sizeof d->buffer && d->next < d->end) {
        size_t want = sizeof d->buffer - d->have;
        if (want > d->end - d->next) want = d->end - d->next;
        size_t got = d->read(d->context, d->next, d->buffer + d->have, want);
        if (got == 0) { // unreadable: treat what follows as missing
            d->end = d->next;
            return;
        }
        d->have += got;
        d->next += got;
    }
}

static void restart(decoder_t *d, uint32_t offset) {
    d->next = offset;
    d->have = 0;
    mp3dec_init(&d->mp3);
}

static int decode(decoder_t *d, int16_t *out, mp3dec_frame_info_t *info) {
    int16_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
    for (;;) {
        if (d->have < sizeof d->buffer / 2) fill(d);
        int samples = mp3dec_decode_frame(&d->mp3, d->buffer, (int)d->have, pcm, info);
        if (info->frame_bytes <= 0) return 0;
        d->have -= (size_t)info->frame_bytes;
        memmove(d->buffer, d->buffer + info->frame_bytes, d->have);
        if (samples == 0 || info->hz != SAMPLE_RATE) continue; // damaged data
        for (int i = 0; i < samples; i++)
            out[i] = info->channels == 1 ? pcm[i] : (int16_t)((pcm[2 * i] + pcm[2 * i + 1]) / 2);
        return samples;
    }
}

bool decoder_open(decoder_t *d, read_fn read, void *context, uint32_t size) {
    memset(d, 0, sizeof *d);
    d->read = read;
    d->context = context;
    d->end = size;
    uint8_t tag[10];
    if (size >= 10 && read(context, 0, tag, 10) == 10 && memcmp(tag, "ID3", 3) == 0) {
        d->start = 10 + ((uint32_t)(tag[6] & 127) << 21 | (uint32_t)(tag[7] & 127) << 14 |
                         (uint32_t)(tag[8] & 127) << 7 | (uint32_t)(tag[9] & 127));
        if (tag[5] & 0x10) d->start += 10;
    }
    if (size >= 128 && read(context, size - 128, tag, 3) == 3 && memcmp(tag, "TAG", 3) == 0)
        d->end -= 128;
    if (d->start >= d->end) return false;
    int16_t pcm[DECODER_MAX_SAMPLES];
    mp3dec_frame_info_t info;
    restart(d, d->start);
    if (decode(d, pcm, &info) == 0) return false;
    d->bytes_per_second = (uint32_t)info.bitrate_kbps * 125;
    restart(d, d->start);
    return true;
}

uint32_t decoder_duration_ms(const decoder_t *d) {
    return (uint32_t)((uint64_t)(d->end - d->start) * 1000 / d->bytes_per_second);
}

void decoder_seek(decoder_t *d, uint32_t ms) {
    uint64_t offset = d->start + (uint64_t)ms * d->bytes_per_second / 1000;
    restart(d, offset < d->end ? (uint32_t)offset : d->end);
}

int decoder_next(decoder_t *d, int16_t *out) {
    mp3dec_frame_info_t info;
    return decode(d, out, &info);
}
