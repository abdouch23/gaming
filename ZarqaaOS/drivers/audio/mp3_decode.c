/*
 * MP3 decode wrapper around minimp3 (single-header, public domain).
 * Ported to ZarqaaOS freestanding environment.
 */
#include "zarqaa/types.h"
#include "zarqaa/string.h"
#include "kernel/heap.h"

#define MINIMP3_NO_SIMD
#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"

#include "drivers/mp3_decode.h"

int mp3_decode_file(const void *data, size_t size, mp3_pcm_t *out) {
    if (!data || !size || !out) return -1;
    memset(out, 0, sizeof(*out));

    mp3dec_t dec;
    mp3dec_init(&dec);

    size_t capacity = 65536; /* samples */
    mp3d_sample_t *pcm = kmalloc(capacity * sizeof(mp3d_sample_t));
    if (!pcm) return -1;

    size_t total = 0;
    int offset = 0;
    int channels = 0, sample_rate = 0;
    int frames = 0;

    while (offset < (int)size) {
        mp3dec_frame_info_t info;
        int samples = mp3dec_decode_frame(&dec, (const uint8_t *)data + offset,
                                         (int)size - offset, pcm + total, &info);
        if (info.frame_bytes <= 0) {
            offset++;
            continue;
        }
        if (samples > 0) {
            if (channels == 0) { channels = info.channels; sample_rate = info.hz; }
            size_t need = total + (size_t)samples * info.channels;
            if (need > capacity) {
                size_t new_cap = capacity * 2;
                while (new_cap < need) new_cap *= 2;
                mp3d_sample_t *np = krealloc(pcm, new_cap * sizeof(mp3d_sample_t));
                if (!np) { kfree(pcm); return -1; }
                pcm = np;
                capacity = new_cap;
            }
            total += (size_t)samples * info.channels;
        }
        offset += info.frame_bytes;
        frames++;
        if (frames > 100000) break; /* safety */
    }

    if (total == 0 || channels == 0) {
        kfree(pcm);
        return -1;
    }

    out->pcm = (int16_t *)pcm;
    out->samples = (int)total;
    out->channels = channels;
    out->sample_rate = sample_rate;
    return 0;
}

void mp3_pcm_free(mp3_pcm_t *p) {
    if (p && p->pcm) { kfree(p->pcm); p->pcm = NULL; p->samples = 0; }
}