#ifndef MP3_DECODE_H
#define MP3_DECODE_H

#include "zarqaa/types.h"

typedef struct {
    int16_t *pcm;        /* interleaved PCM samples (16-bit) */
    int samples;         /* total sample count (all channels) */
    int channels;
    int sample_rate;
} mp3_pcm_t;

/* Decode an MP3 buffer into 16-bit PCM. Returns 0 on success, -1 on error. */
int mp3_decode_file(const void *data, size_t size, mp3_pcm_t *out);

/* Free decoded PCM. */
void mp3_pcm_free(mp3_pcm_t *p);

#endif /* MP3_DECODE_H */