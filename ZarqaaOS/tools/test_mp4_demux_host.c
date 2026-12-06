/* Host-side regression test for Zarqaa's freestanding MP4 demuxer. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <limits.h>
#include "drivers/mp4_demux.h"
#include "filesystem/vfs.h"

void *kmalloc(size_t n) { return malloc(n ? n : 1); }
void *kcalloc(size_t n, size_t s) {
    if (s && n > SIZE_MAX / s) return NULL;
    return calloc(n ? n : 1, s ? s : 1);
}
void kfree(void *p) { free(p); }
int vfs_read(struct vfs_node *node, void *buffer, size_t size, size_t offset) {
    if (!node || !buffer || !node->data || offset > node->size || size > node->size - offset)
        return -1;
    memcpy(buffer, (const uint8_t *)node->data + offset, size);
    return (int)size;
}

static uint8_t *read_file(const char *path, size_t *size_out) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long n = ftell(f);
    if (n <= 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    uint8_t *data = (uint8_t *)malloc((size_t)n);
    if (!data) { fclose(f); return NULL; }
    if (fread(data, 1, (size_t)n, f) != (size_t)n) {
        free(data); fclose(f); return NULL;
    }
    fclose(f);
    *size_out = (size_t)n;
    return data;
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s <file.mp4> <expect-pts-reorder:0|1> [expect-aac:0|1]\n", argv[0]);
        return 2;
    }
    int expect_reorder = atoi(argv[2]) != 0;
    int expect_aac = argc >= 4 ? atoi(argv[3]) != 0 : 0;
    size_t size = 0;
    uint8_t *data = read_file(argv[1], &size);
    if (!data) { fprintf(stderr, "FAIL: cannot read fixture\n"); return 1; }

    mp4_demux_t mem = {0};
    if (mp4_demux(data, size, &mem) != 0) {
        fprintf(stderr, "FAIL: memory demux rejected %s\n", argv[1]);
        free(data); return 1;
    }
    if (!mem.sample_count || !mem.width || !mem.height || !mem.sps_size || !mem.pps_size) {
        fprintf(stderr, "FAIL: metadata incomplete\n");
        mp4_demux_free(&mem); free(data); return 1;
    }
    if (expect_aac) {
        if (!mem.audio.track_detected || !mem.audio.present || mem.audio.codec != MP4_AUDIO_CODEC_AAC ||
            !mem.audio.sample_count || mem.audio.audio_specific_config_size < 2 ||
            !mem.audio.sample_rate || !mem.audio.channels) {
            fprintf(stderr, "FAIL: AAC track/config/sample table missing\n");
            mp4_demux_free(&mem); free(data); return 1;
        }
        uint32_t ai = mem.audio.sample_count > 1 ? 1u : 0u;
        const mp4_audio_sample_t *as = &mem.audio.samples[ai];
        uint8_t *aac = (uint8_t *)malloc(as->encoded_size);
        if (!aac || mp4_audio_sample_read(&mem, ai, aac, as->encoded_size) != (int)as->encoded_size) {
            fprintf(stderr, "FAIL: memory AAC access-unit read\n");
            free(aac); mp4_demux_free(&mem); free(data); return 1;
        }
        free(aac);
    } else if (mem.audio.present) {
        fprintf(stderr, "FAIL: unexpected AAC track\n");
        mp4_demux_free(&mem); free(data); return 1;
    }

    uint32_t reorder_count = 0;
    for (uint32_t i = 1; i < mem.sample_count; ++i)
        if (mem.samples[i].timestamp_ms < mem.samples[i - 1].timestamp_ms) ++reorder_count;
    if (expect_reorder && reorder_count == 0) {
        fprintf(stderr, "FAIL: fixture expected B-frame PTS reordering but none found\n");
        mp4_demux_free(&mem); free(data); return 1;
    }
    if (!expect_reorder && reorder_count != 0) {
        fprintf(stderr, "FAIL: fixture expected monotonic PTS but found reordering\n");
        mp4_demux_free(&mem); free(data); return 1;
    }

    uint32_t sample_index = mem.sample_count > 2 ? 2 : 0;
    const mp4_sample_t *sample = &mem.samples[sample_index];
    uint8_t *raw = (uint8_t *)malloc(sample->encoded_size);
    size_t annex_cap = (size_t)sample->encoded_size * 5u + 16u;
    uint8_t *annexb = (uint8_t *)malloc(annex_cap);
    if (!raw || !annexb || mp4_sample_read_annexb(&mem, sample_index, raw,
            sample->encoded_size, annexb, annex_cap) <= 4 ||
            annexb[0] != 0 || annexb[1] != 0 || annexb[2] != 0 || annexb[3] != 1) {
        fprintf(stderr, "FAIL: memory sample read / AVCC to Annex-B conversion\n");
        free(raw); free(annexb); mp4_demux_free(&mem); free(data); return 1;
    }
    free(raw); free(annexb);
    mp4_demux_free(&mem);

    struct vfs_node node = {0};
    node.type = VFS_FILE;
    node.size = size;
    node.data = data;
    mp4_demux_t vfs = {0};
    if (mp4_demux_vfs(&node, &vfs) != 0 || !vfs.read_at ||
        vfs.sample_count == 0 || vfs.width == 0 || vfs.height == 0 ||
        vfs.duration_ms < 1900u || vfs.duration_ms > 2100u ||
        (expect_aac && (!vfs.audio.present || !vfs.audio.sample_count ||
                        vfs.audio.audio_specific_config_size < 2))) {
        fprintf(stderr, "FAIL: VFS on-demand demux\n");
        mp4_demux_free(&vfs); free(data); return 1;
    }
    sample_index = vfs.sample_count > 2 ? 2 : 0;
    sample = &vfs.samples[sample_index];
    raw = (uint8_t *)malloc(sample->encoded_size);
    annex_cap = (size_t)sample->encoded_size * 5u + 16u;
    annexb = (uint8_t *)malloc(annex_cap);
    int converted = (raw && annexb) ? mp4_sample_read_annexb(&vfs, sample_index,
        raw, sample->encoded_size, annexb, annex_cap) : -1;
    if (converted <= 4 || annexb[0] != 0 || annexb[1] != 0 ||
        annexb[2] != 0 || annexb[3] != 1) {
        fprintf(stderr, "FAIL: VFS sample read / AVCC to Annex-B conversion\n");
        free(raw); free(annexb); mp4_demux_free(&vfs); free(data); return 1;
    }

    if (expect_aac) {
        const mp4_audio_sample_t *as = &vfs.audio.samples[0];
        uint8_t *aac = (uint8_t *)malloc(as->encoded_size);
        int aac_read = aac ? mp4_audio_sample_read(&vfs, 0, aac, as->encoded_size) : -1;
        if (aac_read != (int)as->encoded_size) {
            fprintf(stderr, "FAIL: VFS AAC access-unit read\n");
            free(aac); free(raw); free(annexb); mp4_demux_free(&vfs); free(data); return 1;
        }
        printf("AAC: %u Hz, %u ch, %u packets, ASC=%u bytes, first AU=%d bytes\n",
            vfs.audio.sample_rate, vfs.audio.channels, vfs.audio.sample_count,
            vfs.audio.audio_specific_config_size, aac_read);
        free(aac);
    }
    printf("PASS: %s: %ux%u, %u video samples, duration=%ums, PTS reorders=%u, VFS video read=%d bytes\n",
        argv[1], vfs.width, vfs.height, vfs.sample_count, vfs.duration_ms,
        reorder_count, converted);
    free(raw); free(annexb); mp4_demux_free(&vfs); free(data);
    return 0;
}
