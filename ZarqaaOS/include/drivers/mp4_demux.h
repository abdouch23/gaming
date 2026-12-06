#ifndef MP4_DEMUX_H
#define MP4_DEMUX_H

#include "zarqaa/types.h"

struct vfs_node;

typedef int (*mp4_read_at_fn)(void *context, uint64_t offset, void *buffer, size_t size);

typedef struct {
    uint64_t file_offset;
    uint32_t encoded_size;
    uint32_t timestamp_ms;        /* Presentation timestamp (DTS + ctts offset). */
    uint32_t decode_timestamp_ms; /* Decode order timestamp from stts. */
    bool is_keyframe;
    uint8_t nal_length_size; /* AVCDecoderConfigurationRecord: 1, 2 or 4 bytes. */
} mp4_sample_t;

typedef struct {
    uint64_t file_offset;
    uint32_t encoded_size;
    uint32_t timestamp_ms;
    uint32_t duration_ms;
} mp4_audio_sample_t;

typedef enum {
    MP4_AUDIO_CODEC_NONE = 0,
    MP4_AUDIO_CODEC_AAC = 1,
    MP4_AUDIO_CODEC_UNSUPPORTED = 255
} mp4_audio_codec_t;

typedef struct {
    bool track_detected;           /* A sound track exists in the MP4 container. */
    bool present;                  /* A supported AAC/mp4a track with valid ASC was parsed. */
    mp4_audio_codec_t codec;
    uint32_t sample_rate;
    uint8_t channels;
    uint8_t audio_object_type;
    uint32_t timescale;
    uint32_t duration_ms;
    uint32_t sample_count;
    mp4_audio_sample_t *samples;
    uint8_t audio_specific_config[64];
    uint8_t audio_specific_config_size;
} mp4_audio_track_t;

typedef struct {
    uint32_t width, height;
    uint32_t fps_num, fps_den;
    uint32_t sample_count;
    mp4_sample_t *samples;
    uint8_t *sps; uint32_t sps_size; /* Annex-B SPS list. */
    uint8_t *pps; uint32_t pps_size; /* Annex-B PPS list. */
    uint32_t duration_ms;
    uint64_t file_size;
    mp4_read_at_fn read_at;
    void *read_context;
    const uint8_t *memory_data; /* Borrowed buffer when mp4_demux() is used. */
    mp4_audio_track_t audio;
} mp4_demux_t;

/* Parses metadata from an in-memory ISO-BMFF/MP4 file. */
int mp4_demux(const void *data, size_t size, mp4_demux_t *out);
/* Reads only the MP4 moov metadata from VFS. Samples remain on the storage device. */
int mp4_demux_vfs(struct vfs_node *node, mp4_demux_t *out);
/* Reads a sample and converts AVCC length-prefixed NAL units to Annex-B. */
int mp4_sample_read_annexb(const mp4_demux_t *demux, uint32_t sample_index,
                           uint8_t *raw, size_t raw_capacity,
                           uint8_t *annexb, size_t annexb_capacity);
/* Reads one raw AAC access unit from the selected MP4 audio track. */
int mp4_audio_sample_read(const mp4_demux_t *demux, uint32_t sample_index,
                          uint8_t *buffer, size_t capacity);
void mp4_demux_free(mp4_demux_t *demux);

#endif
