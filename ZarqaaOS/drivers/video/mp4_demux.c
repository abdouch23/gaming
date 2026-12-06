#include "drivers/mp4_demux.h"
#include "filesystem/vfs.h"
#include "zarqaa/string.h"
#include "kernel/heap.h"

#define MP4_MAX_MOOV_BYTES (16u * 1024u * 1024u)
#define MP4_MAX_SAMPLES    500000u

typedef struct {
    size_t off;
    size_t size;
    size_t header;
    char type[4];
} mp4_box_t;

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}
static uint32_t rd32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
static uint64_t rd64(const uint8_t *p) {
    return ((uint64_t)rd32(p) << 32) | rd32(p + 4);
}
static bool range_ok(size_t begin, size_t bytes, size_t end) {
    return begin <= end && bytes <= end - begin;
}

static bool box_at(const uint8_t *data, size_t length, size_t offset, mp4_box_t *out) {
    if (!data || !out || !range_ok(offset, 8, length)) return false;
    uint32_t size32 = rd32(data + offset);
    uint64_t box_size = size32;
    size_t header = 8;
    if (size32 == 1) {
        if (!range_ok(offset, 16, length)) return false;
        box_size = rd64(data + offset + 8);
        header = 16;
    } else if (size32 == 0) {
        box_size = length - offset;
    }
    if (box_size < header || box_size > (uint64_t)(length - offset)) return false;
    out->off = offset;
    out->size = (size_t)box_size;
    out->header = header;
    memcpy(out->type, data + offset + 4, 4);
    return true;
}

static bool box_find_child(const uint8_t *data, size_t length,
                           const mp4_box_t *parent, const char type[4], mp4_box_t *out) {
    if (!data || !parent || !out || parent->off > length || parent->size > length - parent->off)
        return false;
    size_t pos = parent->off + parent->header;
    size_t end = parent->off + parent->size;
    while (range_ok(pos, 8, end)) {
        mp4_box_t child;
        if (!box_at(data, length, pos, &child) || child.size == 0) return false;
        if (memcmp(child.type, type, 4) == 0) { *out = child; return true; }
        if (!range_ok(pos, child.size, end)) return false;
        pos += child.size;
    }
    return false;
}

static bool box_find_range(const uint8_t *data, size_t length, size_t begin,
                           size_t end, const char type[4], mp4_box_t *out) {
    size_t pos = begin;
    if (end > length || begin > end) return false;
    while (range_ok(pos, 8, end)) {
        mp4_box_t child;
        if (!box_at(data, length, pos, &child) || child.size == 0) return false;
        if (memcmp(child.type, type, 4) == 0) { *out = child; return true; }
        if (!range_ok(pos, child.size, end)) return false;
        pos += child.size;
    }
    return false;
}

static bool append_parameter_sets(const uint8_t *data, size_t *cursor, size_t end,
                                  uint8_t count, uint8_t **out, uint32_t *out_size) {
    size_t total = 0;
    size_t p = *cursor;
    for (uint8_t i = 0; i < count; ++i) {
        if (!range_ok(p, 2, end)) return false;
        uint16_t n = rd16(data + p); p += 2;
        if (!n || !range_ok(p, n, end) || !range_ok(total, (size_t)n + 4u, (size_t)-1)) return false;
        if (total > 0xFFFFFFFFu - ((uint32_t)n + 4u)) return false;
        total += (size_t)n + 4u;
        p += n;
    }
    if (!total) return false;
    uint8_t *buffer = (uint8_t *)kmalloc(total);
    if (!buffer) return false;
    p = *cursor;
    size_t w = 0;
    for (uint8_t i = 0; i < count; ++i) {
        uint16_t n = rd16(data + p); p += 2;
        buffer[w++] = 0; buffer[w++] = 0; buffer[w++] = 0; buffer[w++] = 1;
        memcpy(buffer + w, data + p, n);
        w += n; p += n;
    }
    *cursor = p;
    *out = buffer;
    *out_size = (uint32_t)total;
    return true;
}

static bool parse_avcc(const uint8_t *data, size_t length, const mp4_box_t *box,
                       mp4_demux_t *out, uint8_t *nal_length_size) {
    size_t p = box->off + box->header;
    size_t end = box->off + box->size;
    if (!range_ok(p, 6, end) || data[p] != 1) return false;
    *nal_length_size = (uint8_t)((data[p + 4] & 3u) + 1u);
    if (*nal_length_size == 3) return false;
    uint8_t sps_count = data[p + 5] & 0x1Fu;
    p += 6;
    if (!append_parameter_sets(data, &p, end, sps_count, &out->sps, &out->sps_size)) return false;
    if (!range_ok(p, 1, end)) return false;
    uint8_t pps_count = data[p++];
    if (!append_parameter_sets(data, &p, end, pps_count, &out->pps, &out->pps_size)) return false;
    (void)length;
    return true;
}

#define MP4_MAX_AUDIO_SAMPLES 500000u
#define MP4_MAX_AAC_SAMPLE_BYTES (2u * 1024u * 1024u)

static bool descriptor_header(const uint8_t *data, size_t end, size_t *cursor,
                              uint8_t *tag, size_t *payload_end) {
    if (!data || !cursor || !tag || !payload_end || !range_ok(*cursor, 2, end)) return false;
    *tag = data[(*cursor)++];
    size_t length = 0;
    bool done = false;
    for (unsigned i = 0; i < 4; ++i) {
        if (!range_ok(*cursor, 1, end)) return false;
        uint8_t b = data[(*cursor)++];
        if (length > (((size_t)-1) >> 7)) return false;
        length = (length << 7) | (size_t)(b & 0x7Fu);
        if (!(b & 0x80u)) { done = true; break; }
    }
    if (!done || length > end - *cursor) return false;
    *payload_end = *cursor + length;
    return true;
}

static bool esds_find_audio_specific_config(const uint8_t *data, size_t length,
                                            const mp4_box_t *esds,
                                            mp4_audio_track_t *audio) {
    size_t p = esds->off + esds->header;
    size_t end = esds->off + esds->size;
    if (!range_ok(p, 4, end)) return false; /* FullBox version/flags. */
    p += 4;
    uint8_t tag = 0;
    size_t desc_end = 0;
    if (!descriptor_header(data, end, &p, &tag, &desc_end) || tag != 0x03u) return false;
    if (!range_ok(p, 3, desc_end)) return false; /* ES_ID + flags. */
    p += 2;
    uint8_t flags = data[p++];
    if (flags & 0x80u) { if (!range_ok(p, 2, desc_end)) return false; p += 2; }
    if (flags & 0x40u) {
        if (!range_ok(p, 1, desc_end)) return false;
        uint8_t url_len = data[p++];
        if (!range_ok(p, url_len, desc_end)) return false;
        p += url_len;
    }
    if (flags & 0x20u) { if (!range_ok(p, 2, desc_end)) return false; p += 2; }

    while (p < desc_end) {
        uint8_t child_tag = 0;
        size_t child_end = 0;
        if (!descriptor_header(data, desc_end, &p, &child_tag, &child_end)) return false;
        if (child_tag == 0x04u) { /* DecoderConfigDescriptor */
            if (!range_ok(p, 13, child_end)) return false;
            uint8_t object_type = data[p];
            p += 13;
            while (p < child_end) {
                uint8_t nested_tag = 0;
                size_t nested_end = 0;
                if (!descriptor_header(data, child_end, &p, &nested_tag, &nested_end)) return false;
                if (nested_tag == 0x05u) { /* DecoderSpecificInfo / AudioSpecificConfig */
                    size_t asc_len = nested_end - p;
                    if (asc_len < 2 || asc_len > sizeof(audio->audio_specific_config)) return false;
                    memcpy(audio->audio_specific_config, data + p, asc_len);
                    audio->audio_specific_config_size = (uint8_t)asc_len;
                    /* Audio object type: support the common 5-bit form here; retain the full ASC. */
                    uint8_t aot = (uint8_t)((audio->audio_specific_config[0] >> 3) & 0x1Fu);
                    if (aot == 31u) {
                        if (asc_len < 3) return false;
                        aot = (uint8_t)(32u + (((audio->audio_specific_config[0] & 7u) << 3) |
                                               (audio->audio_specific_config[1] >> 5)));
                    }
                    audio->audio_object_type = aot;
                    if (object_type != 0x40u) return false; /* MPEG-4 Audio OTI. */
                    return true;
                }
                p = nested_end;
            }
        }
        p = child_end;
    }
    (void)length;
    return false;
}

static uint32_t aac_frequency_from_index(uint8_t index) {
    static const uint32_t rates[13] = {
        96000, 88200, 64000, 48000, 44100, 32000, 24000,
        22050, 16000, 12000, 11025, 8000, 7350
    };
    return index < 13u ? rates[index] : 0u;
}

static void parse_aac_config_fields(mp4_audio_track_t *audio) {
    if (!audio || audio->audio_specific_config_size < 2) return;
    const uint8_t *p = audio->audio_specific_config;
    uint8_t freq_index = (uint8_t)(((p[0] & 0x07u) << 1) | (p[1] >> 7));
    uint8_t channel_config = (uint8_t)((p[1] >> 3) & 0x0Fu);
    uint32_t rate = aac_frequency_from_index(freq_index);
    if (freq_index == 15u && audio->audio_specific_config_size >= 5) {
        rate = ((uint32_t)(p[1] & 0x7Fu) << 17) |
               ((uint32_t)p[2] << 9) | ((uint32_t)p[3] << 1) | (p[4] >> 7);
    }
    if (rate) audio->sample_rate = rate;
    /* Channel configuration 0 means a Program Config Element; retain the sample-entry value. */
    if (channel_config >= 1u && channel_config <= 7u) {
        static const uint8_t channel_counts[8] = {0, 1, 2, 3, 4, 5, 6, 8};
        audio->channels = channel_counts[channel_config];
    }
}

static int parse_audio_track(const uint8_t *data, size_t length, uint64_t file_size,
                             const mp4_box_t *moov, mp4_audio_track_t *audio) {
    size_t pos = moov->off + moov->header;
    size_t end = moov->off + moov->size;
    while (range_ok(pos, 8, end)) {
        mp4_box_t trak, mdia, hdlr;
        if (!box_at(data, length, pos, &trak) || trak.size == 0) return 0;
        if (memcmp(trak.type, "trak", 4) == 0 &&
            box_find_child(data, length, &trak, "mdia", &mdia) &&
            box_find_child(data, length, &mdia, "hdlr", &hdlr)) {
            size_t hp = hdlr.off + hdlr.header;
            if (range_ok(hp, 12, hdlr.off + hdlr.size) && memcmp(data + hp + 8, "soun", 4) == 0) {
                audio->track_detected = true;
                mp4_box_t mdhd, minf, stbl, stsd, stsz, stsc, stts, stco, entry, esds;
                if (!box_find_child(data, length, &mdia, "mdhd", &mdhd) ||
                    !box_find_child(data, length, &mdia, "minf", &minf) ||
                    !box_find_child(data, length, &minf, "stbl", &stbl) ||
                    !box_find_child(data, length, &stbl, "stsd", &stsd) ||
                    !box_find_child(data, length, &stbl, "stsz", &stsz) ||
                    !box_find_child(data, length, &stbl, "stsc", &stsc) ||
                    !box_find_child(data, length, &stbl, "stts", &stts) ||
                    (!box_find_child(data, length, &stbl, "stco", &stco) &&
                     !box_find_child(data, length, &stbl, "co64", &stco))) {
                    audio->codec = MP4_AUDIO_CODEC_UNSUPPORTED;
                    return 0;
                }
                size_t mdp = mdhd.off + mdhd.header;
                uint8_t mdhd_version = data[mdp];
                size_t mdhd_timescale_offset = mdhd_version == 1u ? 20u : 12u;
                if (mdhd_version > 1u ||
                    !range_ok(mdp, mdhd_timescale_offset + 4u, mdhd.off + mdhd.size)) return 0;
                uint32_t timescale = rd32(data + mdp + mdhd_timescale_offset);
                if (!timescale) return 0;
                audio->timescale = timescale;

                size_t sd = stsd.off + stsd.header;
                if (!range_ok(sd, 8, stsd.off + stsd.size) || rd32(data + sd + 4) == 0 ||
                    !box_at(data, length, sd + 8, &entry) || memcmp(entry.type, "mp4a", 4) != 0) {
                    audio->codec = MP4_AUDIO_CODEC_UNSUPPORTED;
                    return 0;
                }
                size_t body = entry.off + entry.header;
                size_t entry_end = entry.off + entry.size;
                if (!range_ok(body, 28, entry_end)) return 0;
                uint16_t version = rd16(data + body + 8);
                size_t child_begin = body + 28u;
                if (version == 1u) child_begin += 16u;
                else if (version == 2u) child_begin += 36u;
                else if (version != 0u) return 0;
                if (!range_ok(child_begin, 8, entry_end) ||
                    !box_find_range(data, length, child_begin, entry_end, "esds", &esds)) {
                    audio->codec = MP4_AUDIO_CODEC_UNSUPPORTED;
                    return 0;
                }
                audio->channels = (uint8_t)rd16(data + body + 16);
                audio->sample_rate = rd32(data + body + 24) >> 16;
                if (!esds_find_audio_specific_config(data, length, &esds, audio)) {
                    audio->codec = MP4_AUDIO_CODEC_UNSUPPORTED;
                    return 0;
                }
                parse_aac_config_fields(audio);
                if (!audio->sample_rate || !audio->channels || audio->channels > 8u) return 0;

                size_t szp = stsz.off + stsz.header;
                if (!range_ok(szp, 12, stsz.off + stsz.size)) return 0;
                uint32_t uniform_size = rd32(data + szp + 4);
                uint32_t sample_count = rd32(data + szp + 8);
                if (!sample_count || sample_count > MP4_MAX_AUDIO_SAMPLES ||
                    (!uniform_size && !range_ok(szp + 12, (size_t)sample_count * 4u, stsz.off + stsz.size))) return 0;

                size_t cop = stco.off + stco.header;
                if (!range_ok(cop, 8, stco.off + stco.size)) return 0;
                uint32_t chunk_count = rd32(data + cop + 4);
                uint32_t offset_width = memcmp(stco.type, "co64", 4) == 0 ? 8u : 4u;
                if (!chunk_count || chunk_count > sample_count ||
                    !range_ok(cop + 8, (size_t)chunk_count * offset_width, stco.off + stco.size)) return 0;

                size_t scp = stsc.off + stsc.header;
                if (!range_ok(scp, 8, stsc.off + stsc.size)) return 0;
                uint32_t stsc_count = rd32(data + scp + 4);
                if (!stsc_count || stsc_count > chunk_count ||
                    !range_ok(scp + 8, (size_t)stsc_count * 12u, stsc.off + stsc.size)) return 0;

                size_t ttp = stts.off + stts.header;
                if (!range_ok(ttp, 8, stts.off + stts.size)) return 0;
                uint32_t stts_count = rd32(data + ttp + 4);
                if (!stts_count || !range_ok(ttp + 8, (size_t)stts_count * 8u, stts.off + stts.size)) return 0;

                uint32_t *sizes = (uint32_t *)kmalloc((size_t)sample_count * sizeof(uint32_t));
                uint32_t *durations = (uint32_t *)kmalloc((size_t)sample_count * sizeof(uint32_t));
                uint64_t *chunks = (uint64_t *)kmalloc((size_t)chunk_count * sizeof(uint64_t));
                audio->samples = (mp4_audio_sample_t *)kcalloc(sample_count, sizeof(mp4_audio_sample_t));
                if (!sizes || !durations || !chunks || !audio->samples) {
                    if (sizes) kfree(sizes); if (durations) kfree(durations); if (chunks) kfree(chunks);
                    if (audio->samples) { kfree(audio->samples); audio->samples = NULL; }
                    return 0;
                }
                if (uniform_size) {
                    for (uint32_t i = 0; i < sample_count; ++i) sizes[i] = uniform_size;
                } else {
                    for (uint32_t i = 0; i < sample_count; ++i) sizes[i] = rd32(data + szp + 12 + (size_t)i * 4u);
                }
                for (uint32_t i = 0; i < chunk_count; ++i) {
                    const uint8_t *q = data + cop + 8 + (size_t)i * offset_width;
                    chunks[i] = offset_width == 8u ? rd64(q) : rd32(q);
                }
                uint32_t ti = 0;
                for (uint32_t i = 0; i < stts_count; ++i) {
                    uint32_t count = rd32(data + ttp + 8 + (size_t)i * 8u);
                    uint32_t delta = rd32(data + ttp + 12 + (size_t)i * 8u);
                    if (!count || !delta || count > sample_count - ti) goto audio_parse_fail;
                    for (uint32_t j = 0; j < count; ++j) durations[ti++] = delta;
                }
                if (ti != sample_count) goto audio_parse_fail;

                uint32_t stsc_index = 0;
                uint32_t first_chunk = rd32(data + scp + 8);
                uint32_t samples_per_chunk = rd32(data + scp + 12);
                if (first_chunk != 1u || !samples_per_chunk) goto audio_parse_fail;
                uint32_t previous_first = first_chunk;
                for (uint32_t i = 1; i < stsc_count; ++i) {
                    uint32_t f = rd32(data + scp + 8 + (size_t)i * 12u);
                    uint32_t spc = rd32(data + scp + 12 + (size_t)i * 12u);
                    if (f <= previous_first || f > chunk_count || !spc) goto audio_parse_fail;
                    previous_first = f;
                }
                uint32_t next_first = stsc_count > 1 ? rd32(data + scp + 20) : chunk_count + 1u;
                uint32_t si = 0;
                uint64_t time_units = 0;
                for (uint32_t c = 0; c < chunk_count && si < sample_count; ++c) {
                    uint32_t chunk_no = c + 1u;
                    while (stsc_index + 1u < stsc_count && chunk_no >= next_first) {
                        ++stsc_index;
                        first_chunk = rd32(data + scp + 8 + (size_t)stsc_index * 12u);
                        samples_per_chunk = rd32(data + scp + 12 + (size_t)stsc_index * 12u);
                        next_first = stsc_index + 1u < stsc_count
                            ? rd32(data + scp + 20 + (size_t)stsc_index * 12u) : chunk_count + 1u;
                        if (first_chunk != chunk_no || !samples_per_chunk) goto audio_parse_fail;
                    }
                    uint64_t sample_offset = chunks[c];
                    for (uint32_t j = 0; j < samples_per_chunk && si < sample_count; ++j) {
                        uint32_t n = sizes[si];
                        if (!n || n > MP4_MAX_AAC_SAMPLE_BYTES || sample_offset > file_size || n > file_size - sample_offset)
                            goto audio_parse_fail;
                        audio->samples[si].file_offset = sample_offset;
                        audio->samples[si].encoded_size = n;
                        uint64_t ts_ms = (time_units * 1000ULL) / timescale;
                        audio->samples[si].timestamp_ms = ts_ms > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)ts_ms;
                        uint64_t dur_ms = ((uint64_t)durations[si] * 1000ULL) / timescale;
                        audio->samples[si].duration_ms = dur_ms > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)dur_ms;
                        sample_offset += n;
                        time_units += durations[si];
                        ++si;
                    }
                }
                if (si != sample_count) goto audio_parse_fail;
                audio->sample_count = sample_count;
                uint64_t duration_ms = (time_units * 1000ULL) / timescale;
                audio->duration_ms = duration_ms > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)duration_ms;
                audio->codec = MP4_AUDIO_CODEC_AAC;
                audio->present = true;
                kfree(sizes); kfree(durations); kfree(chunks);
                return 0;

audio_parse_fail:
                kfree(sizes); kfree(durations); kfree(chunks);
                kfree(audio->samples); audio->samples = NULL;
                audio->sample_count = 0;
                audio->codec = MP4_AUDIO_CODEC_UNSUPPORTED;
                return 0;
            }
        }
        if (!range_ok(pos, trak.size, end)) return 0;
        pos += trak.size;
    }
    return 0;
}


static int parse_moov(const uint8_t *data, size_t length, uint64_t file_size, mp4_demux_t *out) {
    mp4_box_t moov;
    if (!box_at(data, length, 0, &moov) || memcmp(moov.type, "moov", 4) != 0 || moov.size != length)
        return -1;

    mp4_box_t video_trak = {0}, mdia = {0}, hdlr = {0};
    size_t pos = moov.off + moov.header;
    size_t moov_end = moov.off + moov.size;
    bool found_video = false;
    while (range_ok(pos, 8, moov_end)) {
        mp4_box_t trak;
        if (!box_at(data, length, pos, &trak)) return -1;
        if (memcmp(trak.type, "trak", 4) == 0 &&
            box_find_child(data, length, &trak, "mdia", &mdia) &&
            box_find_child(data, length, &mdia, "hdlr", &hdlr)) {
            size_t hp = hdlr.off + hdlr.header;
            if (range_ok(hp, 12, hdlr.off + hdlr.size) && memcmp(data + hp + 8, "vide", 4) == 0) {
                video_trak = trak;
                found_video = true;
                break;
            }
        }
        if (!range_ok(pos, trak.size, moov_end)) return -1;
        pos += trak.size;
    }
    if (!found_video) return -1;

    mp4_box_t box;
    if (!box_find_child(data, length, &video_trak, "tkhd", &box) || box.size < box.header + 8) return -1;
    size_t tkhd_end = box.off + box.size;
    out->width = rd32(data + tkhd_end - 8) >> 16;
    out->height = rd32(data + tkhd_end - 4) >> 16;
    if (!out->width || !out->height || out->width > 8192 || out->height > 8192) return -1;

    if (!box_find_child(data, length, &mdia, "mdhd", &box) || box.size < box.header + 16) return -1;
    size_t mdhd_p = box.off + box.header;
    uint8_t mdhd_version = data[mdhd_p];
    size_t timescale_offset = (mdhd_version == 1) ? 20u : 12u;
    if (!range_ok(mdhd_p, timescale_offset + 4, box.off + box.size)) return -1;
    uint32_t timescale = rd32(data + mdhd_p + timescale_offset);
    if (!timescale) return -1;

    mp4_box_t minf, stbl, stsd, stsz, stsc, stts, stco, stss, ctts;
    if (!box_find_child(data, length, &mdia, "minf", &minf) ||
        !box_find_child(data, length, &minf, "stbl", &stbl) ||
        !box_find_child(data, length, &stbl, "stsd", &stsd) ||
        !box_find_child(data, length, &stbl, "stsz", &stsz) ||
        !box_find_child(data, length, &stbl, "stsc", &stsc) ||
        !box_find_child(data, length, &stbl, "stts", &stts)) return -1;
    if (!box_find_child(data, length, &stbl, "stco", &stco) &&
        !box_find_child(data, length, &stbl, "co64", &stco)) return -1;
    bool has_stss = box_find_child(data, length, &stbl, "stss", &stss);
    bool has_ctts = box_find_child(data, length, &stbl, "ctts", &ctts);

    size_t stsd_p = stsd.off + stsd.header;
    if (!range_ok(stsd_p, 8, stsd.off + stsd.size) || rd32(data + stsd_p + 4) == 0) return -1;
    mp4_box_t entry;
    size_t entry_off = stsd_p + 8;
    if (!box_at(data, length, entry_off, &entry) ||
        (memcmp(entry.type, "avc1", 4) != 0 && memcmp(entry.type, "avc3", 4) != 0)) return -1;
    size_t child_begin = entry.off + entry.header + 78u;
    size_t entry_end = entry.off + entry.size;
    mp4_box_t avcc;
    if (!range_ok(child_begin, 8, entry_end) ||
        !box_find_range(data, length, child_begin, entry_end, "avcC", &avcc)) return -1;
    uint8_t nal_length_size = 4;
    if (!parse_avcc(data, length, &avcc, out, &nal_length_size)) return -1;

    size_t stsz_p = stsz.off + stsz.header;
    if (!range_ok(stsz_p, 12, stsz.off + stsz.size)) return -1;
    uint32_t uniform_size = rd32(data + stsz_p + 4);
    uint32_t sample_count = rd32(data + stsz_p + 8);
    if (!sample_count || sample_count > MP4_MAX_SAMPLES) return -1;
    if (uniform_size == 0 && !range_ok(stsz_p + 12, (size_t)sample_count * 4u, stsz.off + stsz.size)) return -1;

    size_t stco_p = stco.off + stco.header;
    if (!range_ok(stco_p, 8, stco.off + stco.size)) return -1;
    uint32_t chunk_count = rd32(data + stco_p + 4);
    uint32_t offset_width = (memcmp(stco.type, "co64", 4) == 0) ? 8u : 4u;
    if (!chunk_count || chunk_count > sample_count ||
        !range_ok(stco_p + 8, (size_t)chunk_count * offset_width, stco.off + stco.size)) return -1;

    size_t stsc_p = stsc.off + stsc.header;
    if (!range_ok(stsc_p, 8, stsc.off + stsc.size)) return -1;
    uint32_t stsc_count = rd32(data + stsc_p + 4);
    if (!stsc_count || stsc_count > chunk_count ||
        !range_ok(stsc_p + 8, (size_t)stsc_count * 12u, stsc.off + stsc.size)) return -1;

    size_t stts_p = stts.off + stts.header;
    if (!range_ok(stts_p, 8, stts.off + stts.size)) return -1;
    uint32_t stts_count = rd32(data + stts_p + 4);
    if (!stts_count || !range_ok(stts_p + 8, (size_t)stts_count * 8u, stts.off + stts.size)) return -1;

    uint32_t *sizes = (uint32_t *)kmalloc((size_t)sample_count * sizeof(uint32_t));
    uint32_t *deltas = (uint32_t *)kmalloc((size_t)sample_count * sizeof(uint32_t));
    int64_t *composition_offsets = (int64_t *)kcalloc(sample_count, sizeof(int64_t));
    uint64_t *chunks = (uint64_t *)kmalloc((size_t)chunk_count * sizeof(uint64_t));
    uint8_t *keys = (uint8_t *)kcalloc(sample_count, 1);
    out->samples = (mp4_sample_t *)kcalloc(sample_count, sizeof(mp4_sample_t));
    if (!sizes || !deltas || !composition_offsets || !chunks || !keys || !out->samples) {
        if (sizes) kfree(sizes); if (deltas) kfree(deltas); if (composition_offsets) kfree(composition_offsets);
        if (chunks) kfree(chunks); if (keys) kfree(keys);
        return -1;
    }

    if (uniform_size) {
        for (uint32_t i = 0; i < sample_count; ++i) sizes[i] = uniform_size;
    } else {
        for (uint32_t i = 0; i < sample_count; ++i) sizes[i] = rd32(data + stsz_p + 12 + (size_t)i * 4u);
    }
    for (uint32_t i = 0; i < chunk_count; ++i) {
        const uint8_t *p = data + stco_p + 8 + (size_t)i * offset_width;
        chunks[i] = (offset_width == 8) ? rd64(p) : rd32(p);
    }

    uint32_t ti = 0;
    for (uint32_t e = 0; e < stts_count; ++e) {
        uint32_t run_count = rd32(data + stts_p + 8 + (size_t)e * 8u);
        uint32_t delta = rd32(data + stts_p + 12 + (size_t)e * 8u);
        if (!run_count || !delta || run_count > sample_count - ti) goto parse_fail;
        for (uint32_t j = 0; j < run_count; ++j) deltas[ti++] = delta;
    }
    if (ti != sample_count) goto parse_fail;

    /* ctts maps decode-time order to presentation-time order. Version 1 offsets are signed. */
    if (has_ctts) {
        size_t ctts_p = ctts.off + ctts.header;
        size_t ctts_end = ctts.off + ctts.size;
        if (!range_ok(ctts_p, 8, ctts_end)) goto parse_fail;
        uint8_t ctts_version = data[ctts_p];
        if (ctts_version > 1) goto parse_fail;
        uint32_t ctts_count = rd32(data + ctts_p + 4);
        if (!ctts_count || !range_ok(ctts_p + 8, (size_t)ctts_count * 8u, ctts_end)) goto parse_fail;
        uint32_t ci = 0;
        for (uint32_t e = 0; e < ctts_count; ++e) {
            uint32_t run_count = rd32(data + ctts_p + 8 + (size_t)e * 8u);
            uint32_t raw_offset = rd32(data + ctts_p + 12 + (size_t)e * 8u);
            if (!run_count || run_count > sample_count - ci) goto parse_fail;
            int64_t offset_units = ctts_version == 1 ? (int64_t)(int32_t)raw_offset : (int64_t)raw_offset;
            for (uint32_t j = 0; j < run_count; ++j) composition_offsets[ci++] = offset_units;
        }
        if (ci != sample_count) goto parse_fail;
    }

    if (has_stss) {
        size_t stss_p = stss.off + stss.header;
        if (!range_ok(stss_p, 8, stss.off + stss.size)) goto parse_fail;
        uint32_t key_count = rd32(data + stss_p + 4);
        if (!range_ok(stss_p + 8, (size_t)key_count * 4u, stss.off + stss.size)) goto parse_fail;
        for (uint32_t i = 0; i < key_count; ++i) {
            uint32_t sample_no = rd32(data + stss_p + 8 + (size_t)i * 4u);
            if (!sample_no || sample_no > sample_count) goto parse_fail;
            keys[sample_no - 1] = 1;
        }
    } else {
        memset(keys, 1, sample_count);
    }

    uint32_t stsc_index = 0;
    uint32_t first_chunk = rd32(data + stsc_p + 8);
    uint32_t samples_per_chunk = rd32(data + stsc_p + 12);
    if (first_chunk != 1 || samples_per_chunk == 0) goto parse_fail;
    uint32_t previous_first = first_chunk;
    for (uint32_t e = 1; e < stsc_count; ++e) {
        uint32_t f = rd32(data + stsc_p + 8 + (size_t)e * 12u);
        uint32_t spc = rd32(data + stsc_p + 12 + (size_t)e * 12u);
        if (f <= previous_first || f > chunk_count || spc == 0) goto parse_fail;
        previous_first = f;
    }

    uint32_t sample_index = 0;
    uint64_t timestamp_units = 0;
    uint64_t presentation_end_units = 0;
    uint32_t next_first = (stsc_count > 1) ? rd32(data + stsc_p + 20) : (chunk_count + 1u);
    for (uint32_t c = 0; c < chunk_count && sample_index < sample_count; ++c) {
        uint32_t chunk_no = c + 1;
        while (stsc_index + 1 < stsc_count && chunk_no >= next_first) {
            ++stsc_index;
            first_chunk = rd32(data + stsc_p + 8 + (size_t)stsc_index * 12u);
            samples_per_chunk = rd32(data + stsc_p + 12 + (size_t)stsc_index * 12u);
            next_first = (stsc_index + 1 < stsc_count)
                ? rd32(data + stsc_p + 20 + (size_t)stsc_index * 12u) : (chunk_count + 1u);
            if (first_chunk != chunk_no || samples_per_chunk == 0) goto parse_fail;
        }
        uint64_t sample_offset = chunks[c];
        for (uint32_t j = 0; j < samples_per_chunk && sample_index < sample_count; ++j) {
            uint32_t sample_size = sizes[sample_index];
            if (!sample_size || sample_offset > file_size || sample_size > file_size - sample_offset) goto parse_fail;
            mp4_sample_t *sample = &out->samples[sample_index];
            sample->file_offset = sample_offset;
            sample->encoded_size = sample_size;
            uint64_t dts_ms = (timestamp_units * 1000ULL) / timescale;
            sample->decode_timestamp_ms = (dts_ms > 0xFFFFFFFFu) ? 0xFFFFFFFFu : (uint32_t)dts_ms;
            int64_t pts_units = (int64_t)timestamp_units + composition_offsets[sample_index];
            uint64_t pts_ms = pts_units <= 0 ? 0u : ((uint64_t)pts_units * 1000ULL) / timescale;
            sample->timestamp_ms = (pts_ms > 0xFFFFFFFFu) ? 0xFFFFFFFFu : (uint32_t)pts_ms;
            int64_t presentation_end = pts_units + (int64_t)deltas[sample_index];
            if (presentation_end > 0 && (uint64_t)presentation_end > presentation_end_units)
                presentation_end_units = (uint64_t)presentation_end;
            sample->is_keyframe = keys[sample_index] != 0;
            sample->nal_length_size = nal_length_size;
            sample_offset += sample_size;
            timestamp_units += deltas[sample_index];
            ++sample_index;
        }
    }
    if (sample_index != sample_count) goto parse_fail;

    out->sample_count = sample_count;
    if (presentation_end_units < timestamp_units) presentation_end_units = timestamp_units;
    uint64_t duration = (presentation_end_units * 1000ULL) / timescale;
    out->duration_ms = (duration > 0xFFFFFFFFu) ? 0xFFFFFFFFu : (uint32_t)duration;
    out->fps_num = timescale;
    out->fps_den = deltas[0] ? deltas[0] : 1;
    if ((uint64_t)out->fps_num > (uint64_t)240 * out->fps_den) {
        out->fps_num = 30; out->fps_den = 1;
    }
    kfree(sizes); kfree(deltas); kfree(composition_offsets); kfree(chunks); kfree(keys);
    /* Audio is optional: preserve video playback if the file has no supported AAC track. */
    (void)parse_audio_track(data, length, file_size, &moov, &out->audio);
    return 0;

parse_fail:
    kfree(sizes); kfree(deltas); kfree(composition_offsets); kfree(chunks); kfree(keys);
    return -1;
}

static int parse_moov_and_commit(const uint8_t *moov, size_t moov_size,
                                 uint64_t file_size, mp4_demux_t *out) {
    if (parse_moov(moov, moov_size, file_size, out) != 0) {
        mp4_demux_free(out);
        return -1;
    }
    out->file_size = file_size;
    return 0;
}

int mp4_demux(const void *data, size_t size, mp4_demux_t *out) {
    if (!data || !size || !out) return -1;
    memset(out, 0, sizeof(*out));
    const uint8_t *bytes = (const uint8_t *)data;
    size_t pos = 0;
    while (range_ok(pos, 8, size)) {
        mp4_box_t box;
        if (!box_at(bytes, size, pos, &box) || !box.size) return -1;
        if (memcmp(box.type, "moov", 4) == 0) {
            out->memory_data = bytes;
            if (parse_moov_and_commit(bytes + pos, box.size, size, out) != 0) {
                out->memory_data = NULL;
                return -1;
            }
            out->memory_data = bytes;
            return 0;
        }
        pos += box.size;
    }
    return -1;
}

static int vfs_read_at(void *context, uint64_t offset, void *buffer, size_t size) {
    struct vfs_node *node = (struct vfs_node *)context;
    if (!node || !buffer || offset > node->size || size > node->size - (size_t)offset) return -1;
    return vfs_read(node, buffer, size, (size_t)offset);
}

int mp4_demux_vfs(struct vfs_node *node, mp4_demux_t *out) {
    if (!node || node->type != VFS_FILE || !out || node->size < 16) return -1;
    memset(out, 0, sizeof(*out));
    uint64_t file_size = node->size;
    uint64_t pos = 0;
    while (pos + 8u <= file_size) {
        uint8_t header[16];
        if (vfs_read(node, header, 8, (size_t)pos) != 8) return -1;
        uint32_t size32 = rd32(header);
        uint64_t box_size = size32;
        uint32_t header_size = 8;
        if (size32 == 1) {
            if (pos + 16u > file_size || vfs_read(node, header, 16, (size_t)pos) != 16) return -1;
            box_size = rd64(header + 8); header_size = 16;
        } else if (size32 == 0) {
            box_size = file_size - pos;
        }
        if (box_size < header_size || box_size > file_size - pos) return -1;
        if (memcmp(header + 4, "moov", 4) == 0) {
            if (box_size > MP4_MAX_MOOV_BYTES || box_size > (uint64_t)(size_t)-1) return -1;
            uint8_t *moov = (uint8_t *)kmalloc((size_t)box_size);
            if (!moov) return -1;
            int got = vfs_read(node, moov, (size_t)box_size, (size_t)pos);
            if (got != (int)box_size) { kfree(moov); return -1; }
            int result = parse_moov_and_commit(moov, (size_t)box_size, file_size, out);
            kfree(moov);
            if (result != 0) return -1;
            out->read_at = vfs_read_at;
            out->read_context = node;
            return 0;
        }
        pos += box_size;
    }
    return -1;
}

int mp4_sample_read_annexb(const mp4_demux_t *demux, uint32_t sample_index,
                           uint8_t *raw, size_t raw_capacity,
                           uint8_t *annexb, size_t annexb_capacity) {
    if (!demux || !raw || sample_index >= demux->sample_count) return -1;
    const mp4_sample_t *sample = &demux->samples[sample_index];
    if (!sample->encoded_size || sample->encoded_size > raw_capacity ||
        sample->file_offset > demux->file_size || sample->encoded_size > demux->file_size - sample->file_offset)
        return -1;
    int got;
    if (demux->read_at) {
        got = demux->read_at(demux->read_context, sample->file_offset, raw, sample->encoded_size);
    } else if (demux->memory_data) {
        memcpy(raw, demux->memory_data + sample->file_offset, sample->encoded_size);
        got = (int)sample->encoded_size;
    } else return -1;
    if (got != (int)sample->encoded_size) return -1;

    uint8_t nls = sample->nal_length_size;
    if (nls != 1 && nls != 2 && nls != 4) return -1;
    size_t in = 0, out_size = 0;
    while (in < sample->encoded_size) {
        if (sample->encoded_size - in < nls) return -1;
        uint32_t nal_size = 0;
        for (uint8_t i = 0; i < nls; ++i) nal_size = (nal_size << 8) | raw[in + i];
        in += nls;
        if (!nal_size || nal_size > sample->encoded_size - in) return -1;
        if (out_size > (size_t)-1 - 4u - nal_size) return -1;
        if (annexb && !range_ok(out_size, (size_t)4u + nal_size, annexb_capacity)) return -1;
        if (annexb) {
            annexb[out_size] = 0; annexb[out_size + 1] = 0;
            annexb[out_size + 2] = 0; annexb[out_size + 3] = 1;
            memcpy(annexb + out_size + 4, raw + in, nal_size);
        }
        out_size += 4u + nal_size;
        in += nal_size;
    }
    return out_size <= 0x7FFFFFFFu ? (int)out_size : -1;
}

int mp4_audio_sample_read(const mp4_demux_t *demux, uint32_t sample_index,
                          uint8_t *buffer, size_t capacity) {
    if (!demux || !demux->audio.present || !buffer || sample_index >= demux->audio.sample_count)
        return -1;
    const mp4_audio_sample_t *sample = &demux->audio.samples[sample_index];
    if (!sample->encoded_size || sample->encoded_size > capacity ||
        sample->encoded_size > MP4_MAX_AAC_SAMPLE_BYTES || sample->file_offset > demux->file_size ||
        sample->encoded_size > demux->file_size - sample->file_offset) return -1;
    int got = -1;
    if (demux->read_at) {
        got = demux->read_at(demux->read_context, sample->file_offset, buffer, sample->encoded_size);
    } else if (demux->memory_data) {
        memcpy(buffer, demux->memory_data + sample->file_offset, sample->encoded_size);
        got = (int)sample->encoded_size;
    }
    return got == (int)sample->encoded_size ? got : -1;
}

void mp4_demux_free(mp4_demux_t *d) {
    if (!d) return;
    if (d->samples) kfree(d->samples);
    if (d->sps) kfree(d->sps);
    if (d->pps) kfree(d->pps);
    if (d->audio.samples) kfree(d->audio.samples);
    memset(d, 0, sizeof(*d));
}
