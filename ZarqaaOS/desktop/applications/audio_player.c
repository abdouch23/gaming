/* Zarqaa OS 0.1 - Z-Player (Unique Audio Player)
Features: Animated Spectrum Visualizer, Custom Shapes, Dark UI */

#include "desktop/window_manager.h"
#include "kernel/heap.h"
#include "gui/graphics.h"
#include "drivers/framebuffer.h"
#include "drivers/pit.h"
#include "filesystem/vfs.h"
#include "drivers/ac97.h"
#include "drivers/hda.h"
#include "drivers/mp3_decode.h"
#include "drivers/mp4_demux.h"
#include "drivers/intel_media_decode.h"
#include "h264bsd_decoder.h"
#include "net/url.h"
#include "net/http.h"
#include "zarqaa/string.h"

extern void audio_play_freq(uint32_t freq);
extern void audio_stop(void);

struct wav_header {
    char riff[4];
    uint32_t file_size;
    char wave[4];
    char fmt_chunk_marker[4];
    uint32_t length_of_fmt;
    uint16_t format_type;
    uint16_t channels;
    uint32_t sample_rate;
    uint32_t byterate;
    uint16_t block_align;
    uint16_t bits_per_sample;
    char data_chunk_header[4];
    uint32_t data_size;
} __attribute__((packed));

struct zv_header {
    char magic[4];       // "ZVID"
    uint16_t width;
    uint16_t height;
    uint8_t fps;
    uint8_t channels;
    uint16_t sample_rate;
    uint32_t total_frames;
} __attribute__((packed));

/* Z-Video v2: RGB24/32 native, A/V sync, seek table, audio metadata. */
struct zv2_header {
    char magic[4];       // "ZV2\0"
    uint16_t width;
    uint16_t height;
    uint8_t fps;
    uint8_t format;     // 0=RGB565, 1=RGB888, 2=RGBA8888 (native), 3=YUV420
    uint8_t channels;   // audio channels
    uint8_t bits;       // audio bits per sample
    uint32_t sample_rate;
    uint32_t total_frames;
    uint32_t keyframe_interval;
    uint32_t seek_table_offset; // bytes from file start; 0 if none
    uint32_t audio_offset;      // bytes from file start to audio PCM
    uint32_t audio_size;        // bytes of audio PCM
} __attribute__((packed));

#define ZVFMT_RGB565  0
#define ZVFMT_RGB888  1
#define ZVFMT_RGBA888 2
#define ZVFMT_YUV420  3

#define PLAYER_WIDTH 360
#define PLAYER_HEIGHT 480
#define NUM_BARS 32
#define FONT_WIDTH 8

// A simple pseudo-random number generator for the visualizer
// To avoid depending on <stdlib.h> in kernel space.

struct player_state {
    bool is_playing;
    bool was_playing;
    int current_track;
    int progress_sec;
    int duration_sec;
    int volume;
    int visualizer_bars[NUM_BARS];
    int target_bars[NUM_BARS];
    uint32_t last_tick;
    uint32_t last_sec_tick;
    char tracks[3][64];
    bool dragging_vol;
    
    // AC97/HDA WAV Playback state
    uint8_t *file_data; // Original allocated buffer
    uint8_t *wav_data;
    uint32_t wav_length;
    uint32_t wav_offset;
    uint8_t last_civ;
    
    // Z-Video Playback state
    bool is_video;
    uint16_t vid_width;
    uint16_t vid_height;
    uint8_t vid_fps;
    uint8_t vid_format;   // ZVFMT_*
    uint32_t vid_frames;
    uint32_t vid_frame_bytes;
    uint8_t *vid_data;
    uint32_t *vid_seek_table; // per-frame byte offsets (optional)
    bool vid_paused_frame;    // freeze frame index when paused
    uint32_t vid_current_frame;
    // Audio metadata for A/V sync
    uint32_t audio_sample_rate;
    uint8_t audio_channels;
    uint8_t audio_bits;
    uint32_t audio_offset;    // offset in file
    uint32_t audio_size;
    bool fullscreen;
    int quality; // 0=low (nearest), 1=med (bilinear), 2=high (bicubic+color), 3=ultra (bicubic+sharpen+color)
    // MP4 / H.264 state
    bool is_mp4;
    mp4_demux_t mp4;
    intel_media_decoder_info_t intel_media;
    storage_t h264_storage;
    bool h264_inited;
    uint32_t *decoded_rgba;
    int decoded_frame_idx;
    uint32_t decoded_w, decoded_h;
    uint32_t mp4_start_tick;
    struct vfs_node *mp4_node; /* Borrowed VFS node; sample data is read on demand. */
    uint8_t *mp4_raw_buffer;
    size_t mp4_raw_capacity;
    uint8_t *mp4_annexb_buffer;
    size_t mp4_annexb_capacity;
    uint32_t mp4_decode_index;
    uint32_t mp4_next_due_ms;
    uint32_t mp4_average_decode_ms;
    uint32_t mp4_average_render_ms;
    uint32_t mp4_seek_end_index;
    bool mp4_seek_active;
    bool mp4_flush_done;
    bool mp4_stereo_sbs;
    // Performance / adaptive
    uint32_t last_frame_tick;
    int frame_skip;          // number of frames to skip
    int perf_quality;        // adaptive quality override (-1 = use state->quality)
    bool power_saving;
    uint32_t frame_time_ms;  // last frame processing time
    int slow_frames;         // consecutive slow frames
    int fast_frames;         // consecutive fast frames
    // Playlist
    char playlist[16][128];
    int playlist_count;
    int playlist_idx;
    // Subtitles (SRT)
    struct { uint32_t start_ms, end_ms; char text[256]; } subs[128];
    int sub_count;
    int sub_current; // index of active subtitle or -1
    bool show_subs;
};

// Draws a filled circle (useful for progress bar thumb)
static void draw_filled_circle(int xc, int yc, int r, color_t color) {
    for (int y = -r; y <= r; y++) {
        for (int x = -r; x <= r; x++) {
            if (x * x + y * y <= r * r) {
                fb_fill_rect(xc + x, yc + y, 1, 1, color);
            }
        }
    }
}

// Draws a play button (Right-pointing triangle)
static void draw_play_icon(int x, int y, color_t color) {
    for (int row = 0; row < 16; row++) {
        // Create a triangle shape: wide in middle, narrow at ends
        int width = (row <= 8) ? (row * 1.5) : ((16 - row) * 1.5);
        fb_fill_rect(x, y + row, width, 1, color);
    }
}

// Draws a pause button (Two vertical bars)
static void draw_pause_icon(int x, int y, color_t color) {
    fb_fill_rect(x, y, 5, 16, color);
    fb_fill_rect(x + 9, y, 5, 16, color);
}

// Draws Next/Prev Track icon
static void draw_skip_icon(int x, int y, bool forward, color_t color) {
    if (forward) {
        draw_play_icon(x, y, color);
        fb_fill_rect(x + 12, y, 3, 16, color);
    } else {
        // Reverse triangle
        for (int row = 0; row < 16; row++) {
            int width = (row <= 8) ? (row * 1.5) : ((16 - row) * 1.5);
            fb_fill_rect(x + 12 - width, y + row, width, 1, color);
        }
        fb_fill_rect(x - 3, y, 3, 16, color);
    }
}

static void player_load_media(struct player_state *state, const char *path);
static void player_mp4_begin_seek(struct player_state *state, uint32_t target);

static bool player_path_has_ext(const char *path, const char *ext) {
    if (!path || !ext) return false;
    size_t plen = strlen(path), elen = strlen(ext);
    if (plen <= elen) return false;
    const char *p = path + plen - elen;
    for (size_t i = 0; i < elen; ++i) {
        char a = p[i], b = ext[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + ('a' - 'A'));
        if (b >= 'A' && b <= 'Z') b = (char)(b + ('a' - 'A'));
        if (a != b) return false;
    }
    return true;
}

static void player_release_media(struct player_state *state) {
    if (!state) return;
    if (state->file_data) { kfree(state->file_data); state->file_data = NULL; }
    if (state->decoded_rgba) { kfree(state->decoded_rgba); state->decoded_rgba = NULL; }
    if (state->h264_inited) {
        h264bsdShutdown(&state->h264_storage);
        state->h264_inited = false;
    }
    if (state->mp4.samples || state->mp4.sps || state->mp4.pps)
        mp4_demux_free(&state->mp4);
    if (state->mp4_raw_buffer) { kfree(state->mp4_raw_buffer); state->mp4_raw_buffer = NULL; }
    if (state->mp4_annexb_buffer) { kfree(state->mp4_annexb_buffer); state->mp4_annexb_buffer = NULL; }
    state->mp4_raw_capacity = 0;
    state->mp4_annexb_capacity = 0;
    state->mp4_node = NULL;
    state->is_mp4 = false;
    state->is_video = false;
    state->is_playing = false;
    state->wav_data = NULL;
    state->wav_length = state->wav_offset = 0;
    state->audio_sample_rate = 0;
    state->audio_channels = 0;
    state->audio_bits = 0;
    state->audio_offset = state->audio_size = 0;
    state->vid_data = NULL;
    state->vid_seek_table = NULL;
    state->vid_width = state->vid_height = 0;
    state->vid_fps = 0;
    state->vid_frames = 0;
    state->vid_frame_bytes = 0;
    state->decoded_frame_idx = -1;
    state->decoded_w = state->decoded_h = 0;
    state->was_playing = false;
    state->mp4_decode_index = 0;
    state->mp4_seek_active = false;
    state->mp4_flush_done = false;
    state->mp4_average_decode_ms = 0;
    state->mp4_average_render_ms = 0;
    state->mp4_stereo_sbs = false;
    state->sub_count = 0;
}

static void player_toggle_playback(struct player_state *state) {
    if (!state) return;
    if (state->is_mp4) {
        state->is_playing = !state->is_playing;
        if (state->is_playing) state->mp4_next_due_ms = pit_get_ms();
        return;
    }
    if (state->is_playing) {
        if (hda_has_output()) hda_stop(); else ac97_stop();
    } else {
        if (hda_has_output()) hda_start_ring(); else ac97_start_ring();
        state->last_civ = 0;
    }
    state->is_playing = !state->is_playing;
}

static uint32_t player_mp4_find_sample_at_ms(const struct player_state *state, uint32_t ms) {
    if (!state || !state->mp4.samples || !state->mp4.sample_count) return 0;

    /* Samples are stored in decode order. With B-frames, ctts can make PTS
       non-monotonic, so binary-searching timestamp_ms is incorrect. Seeking
       is infrequent; a bounded linear nearest-PTS scan is deterministic. */
    uint32_t best = 0;
    uint64_t best_distance = UINT64_MAX;
    for (uint32_t i = 0; i < state->mp4.sample_count; ++i) {
        uint32_t pts = state->mp4.samples[i].timestamp_ms;
        uint64_t distance = (pts >= ms) ? (uint64_t)(pts - ms) : (uint64_t)(ms - pts);
        if (distance < best_distance) {
            best_distance = distance;
            best = i;
            if (distance == 0) break;
        }
    }
    return best;
}

static void player_mp4_seek_seconds(struct player_state *state, int seconds) {
    if (!state || !state->is_mp4) return;
    if (seconds < 0) seconds = 0;
    if ((uint64_t)seconds * 1000u > state->mp4.duration_ms)
        seconds = (int)(state->mp4.duration_ms / 1000u);
    uint32_t target = player_mp4_find_sample_at_ms(state, (uint32_t)seconds * 1000u);
    state->progress_sec = seconds;
    player_mp4_begin_seek(state, target);
}
static void player_load_playlist(struct player_state *state, const char *dir_path);
static void player_load_subtitles(struct player_state *state, const char *media_path);

static void update_visualizer(struct player_state *state) {
    if (!state->is_playing) {
        // Smoothly decay bars to zero if paused
        for (int i = 0; i < NUM_BARS; i++) {
            if (state->visualizer_bars[i] > 0) {
                state->visualizer_bars[i] -= 2;
                if (state->visualizer_bars[i] < 0) state->visualizer_bars[i] = 0;
            }
        }
        return;
    }

    // Generate new targets periodically (Real Audio Amplitude)
    if (pit_get_ticks() - state->last_tick > 2) { // Update ~50fps
        state->last_tick = pit_get_ticks();
        
        if (state->wav_data && state->wav_length > 0) {
            // Read from slightly behind wav_offset to match what is currently playing
            uint32_t play_offset = state->wav_offset;
            if (play_offset > 31 * 4096) play_offset -= 31 * 4096; // Offset DMA ahead time
            
            int16_t *pcm = (int16_t *)(state->wav_data + play_offset);
            uint32_t samples_left = (state->wav_length - play_offset) / 2;
            
            if (samples_left > 0) {
                int step = 20; // Spread across frequency/time
                for (int i = 0; i < NUM_BARS; i++) {
                    long sum = 0;
                    int count = 0;
                    int offset = i * step;
                    for (int j = 0; j < 10 && (uint32_t)(offset + j) < samples_left; j++) {
                        int16_t val = pcm[offset + j];
                        if (val < 0) val = -val;
                        sum += val;
                        count++;
                    }
                    if (count > 0) {
                        int avg = sum / count;
                        // Bass boost center bars
                        int center_bias = (NUM_BARS / 2) - i;
                        if (center_bias < 0) center_bias = -center_bias;
                        int boost = (16 - center_bias);
                        
                        int height = (avg * (60 + boost * 2)) / 8000;
                        if (height > 80) height = 80;
                        if (height < 2) height = 2;
                        state->target_bars[i] = height;
                    } else {
                        state->target_bars[i] = 2;
                    }
                }
            }
        }
    }
    
    // Advance time and update progress
    if (state->is_video) {
        if (state->is_playing && state->wav_length > 0) {
            uint32_t bps = state->audio_sample_rate * state->audio_channels * (state->audio_bits / 8);
            if (bps == 0) bps = 48000 * 2 * 2;
            uint32_t sec = (uint32_t)((uint64_t)state->wav_offset * 1ULL / bps);
            if (sec != (uint32_t)state->progress_sec) {
                state->progress_sec = (int)sec;
                if (state->progress_sec >= state->duration_sec && state->duration_sec > 0) {
                    state->progress_sec = state->duration_sec;
                }
            }
        }
    } else {
        uint32_t ticks_now = pit_get_ticks();
        if (ticks_now - state->last_sec_tick >= 100) { // Approx 1 second
            state->progress_sec++;
            state->last_sec_tick = ticks_now;
            if (state->progress_sec >= state->duration_sec) {
                state->progress_sec = 0;
                state->wav_offset = 0; // Loop audio
                state->current_track = (state->current_track + 1) % 3;
            }
        }
    }
    
    if (state->is_playing && !state->is_mp4) {
        if (!state->was_playing) {
            bool use_hda = hda_has_output();
            if (use_hda) {
                hda_start_ring();
            } else {
                ac97_start_ring();
            }
            state->was_playing = true;
        }
        
        // Ring Buffer polling
        if (state->wav_data) {
            uint8_t civ;
            uint8_t *ring_virt;
            bool use_hda = hda_has_output();
            
            if (use_hda) {
                civ = (hda_get_lpib() / 4096) % 32;
                ring_virt = hda_get_ring_buffer_virt();
            } else {
                civ = ac97_get_civ();
                ring_virt = ac97_get_ring_buffer_virt();
            }
            
            if (!ring_virt) return; // Prevent kernel panic if driver failed to init
            
            // Fill until we are 31 chunks ahead of civ
            while (((state->last_civ + 1) % 32) != civ) {
                uint8_t *chunk_dest = ring_virt + (state->last_civ * 4096);
                
                if (state->wav_offset < state->wav_length) {
                    uint32_t copy_len = 4096;
                    if (state->wav_offset + copy_len > state->wav_length) {
                        copy_len = state->wav_length - state->wav_offset;
                    }
                    memcpy(chunk_dest, state->wav_data + state->wav_offset, copy_len);
                    if (copy_len < 4096) {
                        memset(chunk_dest + copy_len, 0, 4096 - copy_len);
                    }
                    state->wav_offset += copy_len;
                } else {
                    memset(chunk_dest, 0, 4096); // Silence
                }
                
                // Flush the cache so DMA can see the new audio data!
                for (uint32_t f = 0; f < 4096; f += 64) {
                    __asm__ volatile("clflush (%0)" :: "r"(chunk_dest + f) : "memory");
                }
                
                // Set Last Valid Index for AC97. HDA loops automatically.
                if (!use_hda) {
                    ac97_set_lvi(state->last_civ);
                }
                state->last_civ = (state->last_civ + 1) % 32;
            }
        }
    }

    // Interpolate towards targets for smooth animation
    for (int i = 0; i < NUM_BARS; i++) {
        if (state->visualizer_bars[i] < state->target_bars[i]) {
            state->visualizer_bars[i] += 4;
        } else if (state->visualizer_bars[i] > state->target_bars[i]) {
            state->visualizer_bars[i] -= 3;
        }
    }
}

// Helper to format MM:SS
static uint32_t srt_time_to_ms(const char *s) {
    // HH:MM:SS,mmm
    int h = 0, m = 0, sec = 0, ms = 0;
    // parse
    const char *p = s;
    while (*p >= '0' && *p <= '9') { h = h*10 + (*p-'0'); p++; }
    if (*p == ':') p++;
    while (*p >= '0' && *p <= '9') { m = m*10 + (*p-'0'); p++; }
    if (*p == ':') p++;
    while (*p >= '0' && *p <= '9') { sec = sec*10 + (*p-'0'); p++; }
    if (*p == ',' || *p == '.') { p++; while (*p >= '0' && *p <= '9') { ms = ms*10 + (*p-'0'); p++; } }
    return (uint32_t)((h*3600 + m*60 + sec) * 1000 + ms);
}

static void player_load_subtitles(struct player_state *state, const char *media_path) {
    state->sub_count = 0;
    state->sub_current = -1;
    state->show_subs = true;
    if (!media_path) return;

    // Derive .srt path
    char srt_path[128];
    strncpy(srt_path, media_path, 127);
    srt_path[127] = '\0';
    int len = strlen(srt_path);
    // replace extension
    int dot = len;
    while (dot > 0 && srt_path[dot-1] != '.' && srt_path[dot-1] != '/') dot--;
    if (dot > 0 && srt_path[dot-1] == '.') {
        strcpy(&srt_path[dot], "srt");
    } else {
        strncat(srt_path, ".srt", 127 - strlen(srt_path));
    }

    struct vfs_node *f = vfs_open(srt_path);
    if (!f || f->type != VFS_FILE) return;

    size_t sz = f->size;
    if (sz == 0 || sz > 64*1024) return;
    char *buf = kmalloc(sz + 1);
    if (!buf) return;
    vfs_read(f, buf, sz, 0);
    buf[sz] = '\0';

    // Parse SRT
    char *p = buf;
    while (*p && state->sub_count < 128) {
        // skip blank lines
        while (*p == '\n' || *p == '\r') p++;
        if (!*p) break;
        // index line
        while (*p >= '0' && *p <= '9') p++;
        while (*p == '\n' || *p == '\r' || *p == ' ') p++;
        // time line: start --> end
        if (!(p[0] >= '0' && p[0] <= '9')) { // not a time line, skip
            while (*p && *p != '\n') p++;
            continue;
        }
        uint32_t start = srt_time_to_ms(p);
        while (*p && *p != '-') p++;
        while (*p == '-' || *p == ' ' || *p == '>') p++;
        uint32_t end = srt_time_to_ms(p);
        while (*p && *p != '\n') p++;
        if (*p == '\n') p++;
        // text until blank line
        int ti = 0;
        while (*p && !(*p == '\n' && (p[1] == '\n' || p[1] == '\r' || p[1] == '\0'))) {
            if (ti < 255) state->subs[state->sub_count].text[ti++] = *p;
            p++;
        }
        state->subs[state->sub_count].text[ti] = '\0';
        // collapse newlines to spaces for single-line overlay (keep \n as space)
        for (int i = 0; i < ti; i++) if (state->subs[state->sub_count].text[i] == '\n') state->subs[state->sub_count].text[i] = ' ';
        state->subs[state->sub_count].start_ms = start;
        state->subs[state->sub_count].end_ms = end;
        state->sub_count++;
        // skip trailing blank
        while (*p == '\n' || *p == '\r') p++;
    }
    kfree(buf);
    kprintf("Subtitles loaded: %d entries from %s\n", state->sub_count, srt_path);
}
static void format_time(int seconds, char* buffer) {
    int m = seconds / 60;
    int s = seconds % 60;
    buffer[0] = '0' + (m / 10);
    buffer[1] = '0' + (m % 10);
    buffer[2] = ':';
    buffer[3] = '0' + (s / 10);
    buffer[4] = '0' + (s % 10);
    buffer[5] = '\0';
}


#define MP4_MAX_SAMPLE_BYTES (8u * 1024u * 1024u)
#define MP4_MAX_FRAME_PIXELS (3840u * 2160u)

static bool player_reserve_buffer(uint8_t **buffer, size_t *capacity, size_t needed) {
    if (!buffer || !capacity || needed == 0 || needed > 32u * 1024u * 1024u) return false;
    if (*buffer && *capacity >= needed) return true;
    uint8_t *next = (uint8_t *)kmalloc(needed);
    if (!next) return false;
    if (*buffer) kfree(*buffer);
    *buffer = next;
    *capacity = needed;
    return true;
}

static bool player_mp4_store_picture(struct player_state *state) {
    uint32_t pic_id = 0, is_idr = 0, errors = 0;
    uint32_t *rgba = h264bsdNextOutputPictureRGBA(&state->h264_storage, &pic_id, &is_idr, &errors);
    if (!rgba) return true; /* Decoder may have completed an access unit without a display picture. */
    uint32_t width = h264bsdPicWidth(&state->h264_storage);
    uint32_t height = h264bsdPicHeight(&state->h264_storage);
    if (!width || !height || width > 3840 || height > 2160 ||
        (uint64_t)width * height > MP4_MAX_FRAME_PIXELS) return false;
    size_t bytes = (size_t)width * height * sizeof(uint32_t);
    uint32_t *copy = (uint32_t *)kmalloc(bytes);
    if (!copy) return false;
    memcpy(copy, rgba, bytes);
    if (state->decoded_rgba) kfree(state->decoded_rgba);
    state->decoded_rgba = copy;
    state->decoded_w = width;
    state->decoded_h = height;
    state->decoded_frame_idx = (pic_id < state->mp4.sample_count) ? (int)pic_id : (int)state->mp4_decode_index;
    state->vid_current_frame = (uint32_t)state->decoded_frame_idx;
    if (state->decoded_frame_idx >= 0 && (uint32_t)state->decoded_frame_idx < state->mp4.sample_count)
        state->progress_sec = (int)(state->mp4.samples[state->decoded_frame_idx].timestamp_ms / 1000u);
    return true;
}

static bool player_mp4_feed_annexb(struct player_state *state, uint8_t *data,
                                   size_t size, uint32_t pic_id) {
    if (!state || !data || !size || size > 0x7FFFFFFFu || !state->h264_inited) return false;
    size_t offset = 0;
    uint32_t no_progress = 0;
    uint32_t guard = 0;
    while (offset < size && guard++ < 4096u) {
        uint32_t consumed = 0;
        uint32_t result = h264bsdDecode(&state->h264_storage, data + offset,
                                        (uint32_t)(size - offset), pic_id, &consumed);
        if (result > H264BSD_HDRS_RDY) return false;
        if (result == H264BSD_PIC_RDY) {
            if (!player_mp4_store_picture(state)) return false;
        }
        if (consumed > size - offset) return false;
        if (consumed) {
            offset += consumed;
            no_progress = 0;
        } else {
            /* H264BSD returns zero bytes when it must reprocess the same NAL after a header transition. */
            if (result != H264BSD_HDRS_RDY && result != H264BSD_PIC_RDY) return false;
            if (++no_progress > 4u) return false;
        }
    }
    return offset == size;
}

static bool player_mp4_reset_decoder(struct player_state *state) {
    if (!state || !state->is_mp4 || !state->mp4.sps || !state->mp4.pps) return false;
    if (state->h264_inited) {
        h264bsdShutdown(&state->h264_storage);
        state->h264_inited = false;
    }
    memset(&state->h264_storage, 0, sizeof(state->h264_storage));
    if (h264bsdInit(&state->h264_storage, 0) != 0) return false;
    state->h264_inited = true;

    size_t params_size = (size_t)state->mp4.sps_size + state->mp4.pps_size;
    if (!params_size || params_size > 1024u * 1024u) return false;
    uint8_t *params = (uint8_t *)kmalloc(params_size);
    if (!params) return false;
    memcpy(params, state->mp4.sps, state->mp4.sps_size);
    memcpy(params + state->mp4.sps_size, state->mp4.pps, state->mp4.pps_size);
    bool ok = player_mp4_feed_annexb(state, params, params_size, 0);
    kfree(params);
    return ok;
}

static void player_mp4_begin_seek(struct player_state *state, uint32_t target) {
    if (!state || !state->mp4.sample_count) return;
    if (target >= state->mp4.sample_count) target = state->mp4.sample_count - 1;
    uint32_t key = target;
    while (key > 0 && !state->mp4.samples[key].is_keyframe) --key;
    if (!player_mp4_reset_decoder(state)) {
        state->is_playing = false;
        state->mp4_seek_active = false;
        return;
    }
    state->mp4_decode_index = key;
    state->mp4_seek_end_index = (target + 1u < state->mp4.sample_count) ? target + 2u : target + 1u;
    state->mp4_seek_active = true;
    state->mp4_flush_done = false;
    state->mp4_next_due_ms = pit_get_ms();
}

static void player_mp4_decode_step(struct player_state *state, struct window *win) {
    if (!state || !state->is_mp4 || !state->h264_inited || !state->mp4_node) return;
    if (!state->is_playing && !state->mp4_seek_active) return;
    uint32_t now = pit_get_ms();
    if ((int32_t)(now - state->mp4_next_due_ms) < 0) return;

    if (state->mp4_decode_index >= state->mp4.sample_count) {
        if (!state->mp4_flush_done) {
            h264bsdFlushBuffer(&state->h264_storage);
            player_mp4_store_picture(state);
            state->mp4_flush_done = true;
        }
        state->is_playing = false;
        state->mp4_seek_active = false;
        win->needs_redraw = true;
        return;
    }

    uint32_t index = state->mp4_decode_index;
    const mp4_sample_t *sample = &state->mp4.samples[index];
    if (!sample->encoded_size || sample->encoded_size > MP4_MAX_SAMPLE_BYTES) {
        state->is_playing = false;
        state->mp4_seek_active = false;
        kprintf("[MP4] Sample %u too large or invalid (%u bytes).\n", index, sample->encoded_size);
        return;
    }
    uint8_t nls = sample->nal_length_size;
    if (nls != 1 && nls != 2 && nls != 4) {
        state->is_playing = false;
        state->mp4_seek_active = false;
        return;
    }
    size_t raw_need = sample->encoded_size;
    size_t nal_count_max = raw_need / ((size_t)nls + 1u);
    size_t annexb_need = raw_need + nal_count_max * (4u - nls);
    if (annexb_need < raw_need || annexb_need > 20u * 1024u * 1024u ||
        !player_reserve_buffer(&state->mp4_raw_buffer, &state->mp4_raw_capacity, raw_need) ||
        !player_reserve_buffer(&state->mp4_annexb_buffer, &state->mp4_annexb_capacity, annexb_need)) {
        state->is_playing = false;
        state->mp4_seek_active = false;
        kprintf("[MP4] Not enough memory for sample %u (%u bytes).\n", index, sample->encoded_size);
        return;
    }

    uint32_t t0 = pit_get_ms();
    int annexb_size = mp4_sample_read_annexb(&state->mp4, index,
        state->mp4_raw_buffer, state->mp4_raw_capacity,
        state->mp4_annexb_buffer, state->mp4_annexb_capacity);
    bool ok = annexb_size > 0 && player_mp4_feed_annexb(state,
        state->mp4_annexb_buffer, (size_t)annexb_size, index);
    uint32_t t1 = pit_get_ms();
    uint32_t decode_ms = t1 - t0;
    if (decode_ms == 0) decode_ms = 1;
    state->frame_time_ms = decode_ms;
    state->mp4_average_decode_ms = state->mp4_average_decode_ms
        ? ((state->mp4_average_decode_ms * 7u + decode_ms) / 8u) : decode_ms;

    ++state->mp4_decode_index; /* Decode every H.264 sample in order; never drop reference frames. */
    /* Decode order is not presentation order when the stream has B-frames.
       UI time is updated only when the decoder emits the corresponding picture. */

    uint32_t source_interval = 33;
    if (state->mp4.fps_num && state->mp4.fps_den) {
        uint64_t frame_ms = ((uint64_t)state->mp4.fps_den * 1000u) / state->mp4.fps_num;
        if (frame_ms < 1) frame_ms = 1;
        if (frame_ms > 1000) frame_ms = 1000;
        source_interval = (uint32_t)frame_ms;
    }
    uint32_t adaptive_interval = state->mp4_average_decode_ms + state->mp4_average_render_ms + 2u;
    if (adaptive_interval < source_interval) adaptive_interval = source_interval;
    if (adaptive_interval < 10u) adaptive_interval = 10u;
    /* Schedule from sample start to avoid double-counting decode latency. */
    state->mp4_next_due_ms = state->mp4_seek_active ? t1 : (t0 + adaptive_interval);

    if (!ok) {
        state->is_playing = false;
        state->mp4_seek_active = false;
        kprintf("[MP4] H.264 decode failed at sample %u.\n", index);
    }
    if (state->mp4_seek_active && state->mp4_decode_index >= state->mp4_seek_end_index) {
        h264bsdFlushBuffer(&state->h264_storage);
        player_mp4_store_picture(state);
        state->mp4_seek_active = false;
        state->mp4_flush_done = true;
    }
    if (state->mp4_decode_index >= state->mp4.sample_count && !state->mp4_seek_active) {
        state->mp4_next_due_ms = t1;
    }
    win->needs_redraw = true;
}

static uint32_t mp4_lerp_channel(uint32_t a, uint32_t b, uint32_t fraction) {
    return (a * (65536u - fraction) + b * fraction + 32768u) >> 16;
}

static uint32_t mp4_bilinear_pixel(const uint32_t *src, uint32_t width, uint32_t height,
                                   uint32_t x_fp, uint32_t y_fp, uint32_t min_x, uint32_t max_x) {
    uint32_t x0 = x_fp >> 16, y0 = y_fp >> 16;
    uint32_t fx = x_fp & 0xFFFFu, fy = y_fp & 0xFFFFu;
    uint32_t x1 = (x0 + 1u < width && x0 + 1u < max_x) ? x0 + 1u : x0;
    if (x0 < min_x) x0 = min_x;
    if (x1 < min_x) x1 = min_x;
    uint32_t y1 = (y0 + 1u < height) ? y0 + 1u : y0;
    const uint32_t p00 = src[(size_t)y0 * width + x0];
    const uint32_t p10 = src[(size_t)y0 * width + x1];
    const uint32_t p01 = src[(size_t)y1 * width + x0];
    const uint32_t p11 = src[(size_t)y1 * width + x1];
    uint32_t out = 0xFF000000u;
    for (uint32_t shift = 0; shift <= 16; shift += 8) {
        uint32_t a = mp4_lerp_channel((p00 >> shift) & 255u, (p10 >> shift) & 255u, fx);
        uint32_t b = mp4_lerp_channel((p01 >> shift) & 255u, (p11 >> shift) & 255u, fx);
        uint32_t v = mp4_lerp_channel(a, b, fy);
        out |= v << shift;
    }
    return out;
}

static void player_mp4_blit_eye(struct window *win, struct player_state *state,
                                int area_x, int area_y, int area_w, int area_h,
                                uint32_t src_x, uint32_t src_w, bool bilinear) {
    if (!state->decoded_rgba || !src_w || !state->decoded_h || !area_w || !area_h) return;
    uint32_t src_h = state->decoded_h;
    uint64_t fit_w_h = (uint64_t)area_w * src_h;
    uint64_t fit_h_w = (uint64_t)area_h * src_w;
    int dst_w, dst_h;
    if (fit_w_h <= fit_h_w) {
        dst_w = area_w;
        dst_h = (int)((uint64_t)area_w * src_h / src_w);
    } else {
        dst_h = area_h;
        dst_w = (int)((uint64_t)area_h * src_w / src_h);
    }
    if (dst_w < 1 || dst_h < 1) return;
    int ox = area_x + (area_w - dst_w) / 2;
    int oy = area_y + (area_h - dst_h) / 2;
    for (int y = 0; y < dst_h; ++y) {
        uint32_t sy_fp = (uint32_t)(((uint64_t)y * src_h << 16) / (uint32_t)dst_h);
        if (sy_fp >> 16 >= src_h) sy_fp = (src_h - 1u) << 16;
        uint32_t *dest = win->content_buffer + (size_t)(oy + y) * win->width + ox;
        for (int x = 0; x < dst_w; ++x) {
            uint32_t sx_fp = (uint32_t)(((uint64_t)x * src_w << 16) / (uint32_t)dst_w);
            uint32_t sx = src_x + (sx_fp >> 16);
            if (sx >= src_x + src_w) sx = src_x + src_w - 1u;
            uint32_t sy = sy_fp >> 16;
            if (sy >= src_h) sy = src_h - 1u;
            if (!bilinear) {
                dest[x] = state->decoded_rgba[(size_t)sy * state->decoded_w + sx] | 0xFF000000u;
            } else {
                dest[x] = mp4_bilinear_pixel(state->decoded_rgba, state->decoded_w, state->decoded_h,
                    (sx << 16) | (sx_fp & 0xFFFFu), sy_fp, src_x, src_x + src_w);
            }
        }
    }
}

static void player_draw(struct window *win) {
    struct player_state *state = (struct player_state *)win->user_data;

    // Update logic
    update_visualizer(state);
    if (state->is_playing || state->mp4_seek_active || state->visualizer_bars[0] > 0) {
        win->needs_redraw = true; // Trigger continuous animation
    }

    // 1. Dark Modern Background
    fb_fill_rect(0, 0, win->width, win->height, 0xFF0F172A); // Slate 900

    // 2. Album Art / Visualizer / Video Area
    int art_x = 40, art_y = 60;
    int art_w = 280, art_h = 220;

    // Glowing border & Glass background
    gfx_draw_rounded_rect_filled(art_x, art_y, art_w, art_h, 15, 0xFF1E293B);
    gfx_draw_rounded_rect(art_x, art_y, art_w, art_h, 15, 0xFF38BDF8); // Blue glow

    if (state->is_mp4) {
        player_mp4_decode_step(state, win);
        int eff_quality = state->quality;
        uint32_t source_interval_ms = (state->mp4.fps_num && state->mp4.fps_den)
            ? (uint32_t)(((uint64_t)state->mp4.fps_den * 1000u) / state->mp4.fps_num) : 33u;
        if (source_interval_ms < 1u) source_interval_ms = 1u;
        uint32_t total_processing_ms = state->mp4_average_decode_ms + state->mp4_average_render_ms;
        if (state->power_saving || total_processing_ms > source_interval_ms) eff_quality = 0;
        else if (eff_quality > 1) eff_quality = 1;
        bool bilinear = (eff_quality >= 1);

        uint32_t render_start_ms = pit_get_ms();
        if (state->decoded_rgba && win->content_buffer) {
            if (state->mp4_stereo_sbs && state->decoded_w >= 2 && !(state->decoded_w & 1u)) {
                uint32_t eye_w = state->decoded_w / 2u;
                int half_w = art_w / 2;
                player_mp4_blit_eye(win, state, art_x, art_y, half_w, art_h, 0, eye_w, bilinear);
                player_mp4_blit_eye(win, state, art_x + half_w, art_y, art_w - half_w, art_h,
                                    eye_w, eye_w, bilinear);
                fb_draw_line(art_x + half_w, art_y + 8, art_x + half_w, art_y + art_h - 8, 0xFF334155);
            } else {
                player_mp4_blit_eye(win, state, art_x, art_y, art_w, art_h,
                                    0, state->decoded_w, bilinear);
            }
        }
        uint32_t render_end_ms = pit_get_ms();
        if (state->decoded_rgba && render_end_ms != render_start_ms) {
            uint32_t render_ms = render_end_ms - render_start_ms;
            state->mp4_average_render_ms = state->mp4_average_render_ms
                ? ((state->mp4_average_render_ms * 7u + render_ms) / 8u) : render_ms;
        }
        total_processing_ms = state->mp4_average_decode_ms + state->mp4_average_render_ms;

        char perf_str[128];
        uint32_t source_fps = (state->mp4.fps_num && state->mp4.fps_den)
            ? state->mp4.fps_num / state->mp4.fps_den : 0;
        uint32_t paced_interval = total_processing_ms + 2u;
        if (paced_interval < source_interval_ms) paced_interval = source_interval_ms;
        uint32_t effective_fps = paced_interval ? 1000u / paced_interval : source_fps;
        if (source_fps && effective_fps > source_fps) effective_fps = source_fps;
        snprintf(perf_str, sizeof(perf_str), "%ux%u %u/%u FPS %ums D%u/R%u %s %s",
                 state->vid_width, state->vid_height, effective_fps, source_fps,
                 total_processing_ms, state->mp4_average_decode_ms, state->mp4_average_render_ms,
                 bilinear ? "SMOOTH" : "FAST", state->mp4_stereo_sbs ? "SBS 3D" : "2D");
        fb_draw_string_transparent(art_x + 4, art_y + 4, perf_str, 0xFFE2E8F0);
        if (state->mp4_seek_active) {
            fb_draw_string_transparent(art_x + 4, art_y + art_h - 18, "SEEKING FROM KEYFRAME...", 0xFF93C5FD);
        } else if (state->is_playing && total_processing_ms > 0 && source_fps && effective_fps < source_fps) {
            fb_draw_string_transparent(art_x + 4, art_y + art_h - 18,
                "ADAPTIVE PACING - DECODER LIMITED", 0xFFFBBF24);
        } else if (state->is_playing) {
            fb_draw_string_transparent(art_x + 4, art_y + art_h - 18,
                "ADAPTIVE PACING - NO REFERENCE SKIP", 0xFF93C5FD);
        }
    } else if (state->is_video && state->vid_data) {
        // ---- A/V sync: master clock = audio playback position ----
        uint32_t frame_idx = state->vid_current_frame;
        if (state->is_playing) {
            if (state->wav_length > 0 && state->vid_fps > 0) {
                uint32_t bps = state->audio_sample_rate * state->audio_channels * (state->audio_bits / 8);
                if (bps == 0) bps = 48000 * 2 * 2;
                uint32_t ms = (uint32_t)((uint64_t)state->wav_offset * 1000ULL / bps);
                uint32_t fi = (ms * state->vid_fps) / 1000;
                if (fi >= state->vid_frames) fi = state->vid_frames - 1;
                frame_idx = fi;
                state->vid_current_frame = frame_idx;
            }
        }

        // ---- Resolve frame pointer + bytes per pixel ----
        uint8_t *frame_pixels = state->vid_data + (uint64_t)frame_idx * state->vid_frame_bytes;
        // ---- Smart scaling ----
        int dst_w = art_w, dst_h = art_h;
        if (state->vid_width < dst_w) dst_w = state->vid_width;
        if (state->vid_height < dst_h) dst_h = state->vid_height;

        int off_x = art_x + (art_w - dst_w) / 2;
        int off_y = art_y + (art_h - dst_h) / 2;

        int q = state->quality; // 0=nearest,1=bilinear,2=bicubic+color,3=bicubic+sharpen+color
        bool do_color = (q >= 2);
        bool do_sharpen = (q >= 3);
        float brightness = 0.05f, contrast = 1.10f, saturation = 1.15f;

        float xr = (float)state->vid_width / (float)(dst_w ? dst_w : 1);
        float yr = (float)state->vid_height / (float)(dst_h ? dst_h : 1);

        // Sample source RGB at (sx,sy) clamped
        #define SAMPLE(sx, sy, R, G, B) do { \
            int _sx = (sx); int _sy = (sy); \
            if (_sx < 0) _sx = 0; if (_sx >= (int)state->vid_width) _sx = state->vid_width - 1; \
            if (_sy < 0) _sy = 0; if (_sy >= (int)state->vid_height) _sy = state->vid_height - 1; \
            if (state->vid_format == ZVFMT_RGB565) { \
                uint16_t _v = *(uint16_t *)(frame_pixels + (_sy * state->vid_width + _sx) * 2); \
                (R) = (float)((_v >> 11) & 0x1F) * (255.0f/31.0f); \
                (G) = (float)((_v >> 5) & 0x3F) * (255.0f/63.0f); \
                (B) = (float)(_v & 0x1F) * (255.0f/31.0f); \
            } else if (state->vid_format == ZVFMT_RGB888) { \
                uint8_t *_p = frame_pixels + (_sy * state->vid_width + _sx) * 3; \
                (R) = _p[0]; (G) = _p[1]; (B) = _p[2]; \
            } else if (state->vid_format == ZVFMT_YUV420) { \
                uint8_t *_yp = frame_pixels; \
                uint8_t *_up = _yp + state->vid_width * state->vid_height; \
                uint8_t *_vp = _up + (state->vid_width/2)*(state->vid_height/2); \
                int _yi = _sy * state->vid_width + _sx; \
                int _ui = (_sy/2)*(state->vid_width/2) + (_sx/2); \
                int _yv = _yp[_yi]; int _u = _up[_ui]-128; int _vv = _vp[_ui]-128; \
                (R) = (float)(_yv + ((_vv*1436)>>10)); \
                (G) = (float)(_yv - ((_u*352)>>10) - ((_vv*731)>>10)); \
                (B) = (float)(_yv + ((_u*1814)>>10)); \
                if ((R)<0)(R)=0; if((R)>255)(R)=255; \
                if ((G)<0)(G)=0; if((G)>255)(G)=255; \
                if ((B)<0)(B)=0; if((B)>255)(B)=255; \
            } else { \
                uint32_t *_p = (uint32_t *)(frame_pixels + (_sy * state->vid_width + _sx) * 4); \
                (R) = (float)((*_p >> 16) & 0xFF); (G) = (float)((*_p >> 8) & 0xFF); (B) = (float)(*_p & 0xFF); \
            } \
        } while(0)

        for (int dy = 0; dy < dst_h; dy++) {
            if (off_y + dy >= art_y + art_h) break;
            float src_yf = (dy + 0.5f) * yr - 0.5f;
            uint32_t *dest_row = win->content_buffer + ((off_y + dy) * win->width) + off_x;
            for (int dx = 0; dx < dst_w; dx++) {
                if (off_x + dx >= art_x + art_w) break;
                float src_xf = (dx + 0.5f) * xr - 0.5f;

                float r = 0, g = 0, b = 0;
                if (q <= 0) {
                    int sx = (int)(src_xf + 0.5f);
                    int sy = (int)(src_yf + 0.5f);
                    float fr, fg_, fb_;
                    SAMPLE(sx, sy, fr, fg_, fb_);
                    r = fr; g = fg_; b = fb_;
                } else if (q == 1) {
                    int x0 = (int)(src_xf >= 0 ? src_xf : src_xf - 1.0f);
                    int y0 = (int)(src_yf >= 0 ? src_yf : src_yf - 1.0f);
                    float fx = src_xf - x0;
                    float fy = src_yf - y0;
                    int x1 = x0 + 1, y1 = y0 + 1;
                    if (x0 < 0) x0 = 0; if (x1 >= (int)state->vid_width) x1 = state->vid_width - 1;
                    if (y0 < 0) y0 = 0; if (y1 >= (int)state->vid_height) y1 = state->vid_height - 1;
                    if (x0 >= (int)state->vid_width) x0 = state->vid_width - 1;
                    if (y0 >= (int)state->vid_height) y0 = state->vid_height - 1;
                    float r00,g00,b00,r10,g10,b10,r01,g01,b01,r11,g11,b11;
                    SAMPLE(x0,y0,r00,g00,b00);
                    SAMPLE(x1,y0,r10,g10,b10);
                    SAMPLE(x0,y1,r01,g01,b01);
                    SAMPLE(x1,y1,r11,g11,b11);
                    r = r00*(1-fx)*(1-fy) + r10*fx*(1-fy) + r01*(1-fx)*fy + r11*fx*fy;
                    g = g00*(1-fx)*(1-fy) + g10*fx*(1-fy) + g01*(1-fx)*fy + g11*fx*fy;
                    b = b00*(1-fx)*(1-fy) + b10*fx*(1-fy) + b01*(1-fx)*fy + b11*fx*fy;
                } else {
                    // Bicubic (Catmull-Rom)
                    int x0 = (int)(src_xf >= 0 ? src_xf : src_xf - 1.0f);
                    int y0 = (int)(src_yf >= 0 ? src_yf : src_yf - 1.0f);
                    float fr = src_xf - x0;
                    float fg_ = src_yf - y0;
                    float wx[4], wy[4];
                    for (int i = 0; i < 4; i++) {
                        float t = (i==0) ? fr+1 : (i==1) ? fr : (i==2) ? 1-fr : 2-fr;
                        float at = t < 0 ? -t : t;
                        if (at <= 1) wx[i] = 1.5f*at*at*at - 2.5f*at*at + 1.0f;
                        else if (at <= 2) wx[i] = -0.5f*at*at*at + 2.5f*at*at - 4.0f*at + 2.0f;
                        else wx[i] = 0.0f;
                    }
                    for (int i = 0; i < 4; i++) {
                        float t = (i==0) ? fg_+1 : (i==1) ? fg_ : (i==2) ? 1-fg_ : 2-fg_;
                        float at = t < 0 ? -t : t;
                        if (at <= 1) wy[i] = 1.5f*at*at*at - 2.5f*at*at + 1.0f;
                        else if (at <= 2) wy[i] = -0.5f*at*at*at + 2.5f*at*at - 4.0f*at + 2.0f;
                        else wy[i] = 0.0f;
                    }
                    r = g = b = 0; float wsum = 0;
                    for (int j = 0; j < 4; j++) {
                        for (int i = 0; i < 4; i++) {
                            int sx = x0 + i - 1;
                            int sy = y0 + j - 1;
                            float sr, sg, sb;
                            // fetch via SAMPLE macro into temp vars
                            // use a small inline fetch
                            int _sx = sx, _sy = sy;
                            if (_sx < 0) _sx = 0; if (_sx >= (int)state->vid_width) _sx = state->vid_width - 1;
                            if (_sy < 0) _sy = 0; if (_sy >= (int)state->vid_height) _sy = state->vid_height - 1;
                            if (state->vid_format == ZVFMT_RGB565) {
                                uint16_t _v = *(uint16_t *)(frame_pixels + (_sy * state->vid_width + _sx) * 2);
                                sr = (float)((_v >> 11) & 0x1F) * (255.0f/31.0f);
                                sg = (float)((_v >> 5) & 0x3F) * (255.0f/63.0f);
                                sb = (float)(_v & 0x1F) * (255.0f/31.0f);
                            } else if (state->vid_format == ZVFMT_RGB888) {
                                uint8_t *_p = frame_pixels + (_sy * state->vid_width + _sx) * 3;
                                sr = _p[0]; sg = _p[1]; sb = _p[2];
                            } else if (state->vid_format == ZVFMT_YUV420) {
                                uint8_t *_yp = frame_pixels;
                                uint8_t *_up = _yp + state->vid_width * state->vid_height;
                                uint8_t *_vp = _up + (state->vid_width/2)*(state->vid_height/2);
                                int _yi = _sy * state->vid_width + _sx;
                                int _ui = (_sy/2)*(state->vid_width/2) + (_sx/2);
                                int _yv = _yp[_yi]; int _u = _up[_ui]-128; int _vv = _vp[_ui]-128;
                                sr = (float)(_yv + ((_vv*1436)>>10));
                                sg = (float)(_yv - ((_u*352)>>10) - ((_vv*731)>>10));
                                sb = (float)(_yv + ((_u*1814)>>10));
                                if (sr<0) sr=0; if (sr>255) sr=255;
                                if (sg<0) sg=0; if (sg>255) sg=255;
                                if (sb<0) sb=0; if (sb>255) sb=255;
                            } else {
                                uint32_t *_p = (uint32_t *)(frame_pixels + (_sy * state->vid_width + _sx) * 4);
                                sr = (float)((*_p >> 16) & 0xFF);
                                sg = (float)((*_p >> 8) & 0xFF);
                                sb = (float)(*_p & 0xFF);
                            }
                            float w = wx[i] * wy[j];
                            r += sr * w; g += sg * w; b += sb * w;
                            wsum += w;
                        }
                    }
                    if (wsum > 0.001f) { r /= wsum; g /= wsum; b /= wsum; }
                }

                // Color enhancement
                if (do_color) {
                    r = (r - 128.0f) * contrast + 128.0f + brightness * 255.0f;
                    g = (g - 128.0f) * contrast + 128.0f + brightness * 255.0f;
                    b = (b - 128.0f) * contrast + 128.0f + brightness * 255.0f;
                    float gray = r * 0.299f + g * 0.587f + b * 0.114f;
                    r = gray + (r - gray) * saturation;
                    g = gray + (g - gray) * saturation;
                    b = gray + (b - gray) * saturation;
                }
                if (r < 0) r = 0; if (r > 255) r = 255;
                if (g < 0) g = 0; if (g > 255) g = 255;
                if (b < 0) b = 0; if (b > 255) b = 255;
                dest_row[dx] = 0xFF000000 | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
            }
        }

        // Sharpening pass (ultra)
        if (do_sharpen && dst_w > 2 && dst_h > 2) {
            uint32_t *orig = kmalloc(dst_w * dst_h * 4);
            if (orig) {
                for (int y = 0; y < dst_h; y++)
                    memcpy(orig + y * dst_w, win->content_buffer + (off_y + y) * win->width + off_x, dst_w * 4);
                const float shk[9] = { 0, -1, 0, -1, 5, -1, 0, -1, 0 };
                for (int y = 1; y < dst_h - 1; y++) {
                    for (int x = 1; x < dst_w - 1; x++) {
                        float sr = 0, sg = 0, sb = 0;
                        for (int ky = -1; ky <= 1; ky++)
                            for (int kx = -1; kx <= 1; kx++) {
                                uint32_t c = orig[(y+ky)*dst_w + (x+kx)];
                                float w = shk[(ky+1)*3 + (kx+1)];
                                sr += ((c >> 16) & 0xFF) * w;
                                sg += ((c >> 8) & 0xFF) * w;
                                sb += (c & 0xFF) * w;
                            }
                        uint32_t oc = orig[y*dst_w + x];
                        int fr = (int)(((oc >> 16) & 0xFF) * 0.5f + sr * 0.5f);
                        int fg = (int)(((oc >> 8) & 0xFF) * 0.5f + sg * 0.5f);
                        int fb = (int)((oc & 0xFF) * 0.5f + sb * 0.5f);
                        if (fr < 0) fr = 0; if (fr > 255) fr = 255;
                        if (fg < 0) fg = 0; if (fg > 255) fg = 255;
                        if (fb < 0) fb = 0; if (fb > 255) fb = 255;
                        win->content_buffer[(off_y + y) * win->width + off_x + x] = 0xFF000000 | (fr << 16) | (fg << 8) | fb;
                    }
                }
                kfree(orig);
            }
        }

        // ---- Subtitle overlay ----
        // ---- Subtitle overlay ----
        if (state->show_subs && state->sub_count > 0) {
            uint32_t now_ms = 0;
            if (state->is_mp4) {
                if (state->decoded_frame_idx >= 0 &&
                    (uint32_t)state->decoded_frame_idx < state->mp4.sample_count)
                    now_ms = state->mp4.samples[state->decoded_frame_idx].timestamp_ms;
                else
                    now_ms = (uint32_t)state->progress_sec * 1000u;
            } else if (state->wav_length > 0) {
                uint32_t bps = state->audio_sample_rate * state->audio_channels * (state->audio_bits / 8);
                if (bps == 0) bps = 48000 * 2 * 2;
                now_ms = (uint32_t)((uint64_t)state->wav_offset * 1000ULL / bps);
            }
            int active = -1;
            for (int i = 0; i < state->sub_count; i++) {
                if (now_ms >= state->subs[i].start_ms && now_ms <= state->subs[i].end_ms) { active = i; break; }
            }
            if (active >= 0) {
                // Render text lines (split on spaces? keep as single centered line for simplicity)
                char *txt = state->subs[active].text;
                // measure
                int tlen = 0; while (txt[tlen]) tlen++;
                int tx = art_x + (art_w - tlen * 8) / 2;
                if (tx < art_x + 4) tx = art_x + 4;
                int ty = art_y + art_h - 24;
                // background box
                int box_w = tlen * 8 + 8;
                if (box_w > art_w) box_w = art_w;
                fb_fill_rect(tx - 4, ty - 2, box_w, 16, 0xA0000000);
                fb_draw_string_transparent(tx, ty, txt, 0xFFFFFFFF);
            }
        }
    } else {
        // Draw Visualizer Bars inside the box
        int bar_width = 6;
        int bar_gap = 2;
        int total_bars_w = NUM_BARS * (bar_width + bar_gap);
        int start_x = art_x + (art_w - total_bars_w) / 2;
        int start_y = art_y + art_h - 20;

        for (int i = 0; i < NUM_BARS; i++) {
            int h = state->visualizer_bars[i];
            if (h < 2) h = 2;
            
            int color = 0xFF38BDF8; // Blue
            if (h > 60) color = 0xFFF43F5E; // Red if high
            else if (h > 40) color = 0xFFFBBF24; // Yellow if medium
            
            fb_fill_rect(start_x + i * (bar_width + bar_gap), start_y - h, bar_width, h, color);
        }
    }

    // 3. Track Info
    const char* current_song = state->tracks[state->current_track];
    // Center text roughly (assuming 8px font width)
    int text_len = 0;
    while(current_song[text_len]) text_len++;
    int text_x = (win->width - (text_len * FONT_WIDTH)) / 2;

    fb_draw_string_transparent(text_x, 310, current_song, 0xFFF8FAFC);
    fb_draw_string_transparent((win->width - (14 * FONT_WIDTH)) / 2, 330, "Zarqaa Records", 0xFF94A3B8);

    // 4. Progress Bar
    int prog_x = 40, prog_y = 380, prog_w = 280, prog_h = 4;
    fb_fill_rect(prog_x, prog_y, prog_w, prog_h, 0xFF475569); // Slate 600
    if (state->duration_sec > 0) {
        int fill = (state->progress_sec * prog_w) / state->duration_sec;
        fb_fill_rect(prog_x, prog_y, fill, prog_h, 0xFF38BDF8); // Blue
        gfx_draw_circle_filled(prog_x + fill, prog_y + 2, 6, 0xFFFFFFFF); // Thumb
    }

    // 5. Volume / MP4 audio status
    if (state->is_mp4) {
        const char *audio_status = state->mp4.audio.present
            ? "AAC DETECTED - DECODER NOT LINKED"
            : (state->mp4.audio.track_detected ? "MP4 AUDIO FORMAT UNSUPPORTED" : "MP4 VIDEO - NO AAC TRACK");
        fb_draw_string_transparent(36, 452, audio_status, 0xFFFBBF24);
        if (state->intel_media.h264_fixed_function_capable && !state->intel_media.command_submission_ready) {
            fb_draw_string_transparent(36, 468, "INTEL H.264 HW PENDING / CPU ACTIVE", 0xFF93C5FD);
        } else {
            fb_draw_string_transparent(36, 468, "H.264 SOFTWARE DECODER ACTIVE", 0xFF93C5FD);
        }
    } else {
        int vol_x = 100, vol_y = 455, vol_w = 160, vol_h = 4;
        fb_fill_rect(vol_x, vol_y, vol_w, vol_h, 0xFF475569);
        int vol_fill = (state->volume * vol_w) / 100;
        fb_fill_rect(vol_x, vol_y, vol_fill, vol_h, 0xFF38BDF8);
        gfx_draw_circle_filled(vol_x + vol_fill, vol_y + 2, 6, 0xFFFFFFFF);
        gfx_draw_circle_filled(80, 457, 4, 0xFF94A3B8);
    }

    // Timestamps
    char time_str[8];
    format_time(state->progress_sec, time_str);
    fb_draw_string_transparent(prog_x, prog_y + 10, time_str, 0xFF94A3B8);

    format_time(state->duration_sec, time_str);
    fb_draw_string_transparent(prog_x + prog_w - 40, prog_y + 10, time_str, 0xFF94A3B8);

    // 5. Controls (Prev, Play/Pause, Next)
    int ctrl_y = 415;
    draw_skip_icon(100, ctrl_y, false, 0xFFF8FAFC);

    // Play/Pause circular button
    draw_filled_circle(180, ctrl_y + 8, 20, 0xFF38BDF8);
    if (state->is_playing) {
        draw_pause_icon(175, ctrl_y, 0xFF0F172A);
    } else {
        draw_play_icon(175, ctrl_y, 0xFF0F172A);
    }

    draw_skip_icon(245, ctrl_y, true, 0xFFF8FAFC);
}

static void player_on_mouse(struct window *win, int mx, int my, bool left, bool right) {
    (void)right;
    struct player_state *state = (struct player_state *)win->user_data;
    if (!state) return;
    if (!left) {
        state->dragging_vol = false;
        return;
    }

    /* Play/Pause */
    int dx = mx - 180, dy = my - 428;
    if (dx * dx + dy * dy <= 400) {
        player_toggle_playback(state);
        win->needs_redraw = true;
        return;
    }

    /* Previous / Next media */
    if (my >= 415 && my <= 440 && mx >= 90 && mx <= 120) {
        if (state->playlist_count > 0) {
            state->playlist_idx = (state->playlist_idx - 1 + state->playlist_count) % state->playlist_count;
            player_load_media(state, state->playlist[state->playlist_idx]);
        } else if (state->is_mp4) {
            player_mp4_seek_seconds(state, 0);
        } else {
            state->current_track = (state->current_track - 1);
            if (state->current_track < 0) state->current_track = 2;
            state->progress_sec = 0;
            state->wav_offset = 0;
            state->vid_current_frame = 0;
            state->last_civ = 0;
            state->was_playing = false;
        }
        win->needs_redraw = true;
        return;
    }
    if (my >= 415 && my <= 440 && mx >= 240 && mx <= 270) {
        if (state->playlist_count > 0) {
            state->playlist_idx = (state->playlist_idx + 1) % state->playlist_count;
            player_load_media(state, state->playlist[state->playlist_idx]);
        } else if (!state->is_mp4) {
            state->current_track = (state->current_track + 1) % 3;
            state->progress_sec = 0;
            state->wav_offset = 0;
            state->vid_current_frame = 0;
            state->last_civ = 0;
            state->was_playing = false;
        }
        win->needs_redraw = true;
        return;
    }

    /* Seek bar */
    if (my >= 370 && my <= 395 && mx >= 40 && mx <= 320 && state->duration_sec > 0) {
        int fill = mx - 40;
        int target = (fill * state->duration_sec) / 280;
        if (target < 0) target = 0;
        if (target > state->duration_sec) target = state->duration_sec;
        if (state->is_mp4) {
            player_mp4_seek_seconds(state, target);
        } else {
            state->progress_sec = target;
            if (state->wav_length > 0) {
                state->wav_offset = (uint32_t)((uint64_t)target * state->wav_length / state->duration_sec);
                state->wav_offset &= ~3u;
            }
            if (state->vid_frames > 0 && state->vid_fps > 0) {
                state->vid_current_frame = (uint32_t)target * state->vid_fps;
                if (state->vid_current_frame >= state->vid_frames) state->vid_current_frame = state->vid_frames - 1u;
            }
            state->last_civ = 0;
            state->was_playing = false;
        }
        win->needs_redraw = true;
        return;
    }

    /* Volume slider: MP4 currently has no AAC audio decoder, so keep it disabled for MP4. */
    if (!state->is_mp4 && my >= 445 && my <= 465 && mx >= 90 && mx <= 270) {
        state->dragging_vol = true;
        int new_vol = ((mx - 100) * 100) / 160;
        if (new_vol < 0) new_vol = 0;
        if (new_vol > 100) new_vol = 100;
        if (state->volume != new_vol) {
            state->volume = new_vol;
            extern void audio_set_volume(int vol);
            audio_set_volume(state->volume);
        }
        win->needs_redraw = true;
        return;
    }
}

static void player_on_key(struct window *win, char key, uint8_t scancode) {
    struct player_state *state = (struct player_state *)win->user_data;
    if (!state) return;

    if (key == ' ') {
        player_toggle_playback(state);
        win->needs_redraw = true;
        return;
    }
    /* Toggle presentation of an existing side-by-side stereo source. */
    if (state->is_mp4 && (key == '3' || key == 'd' || key == 'D')) {
        state->mp4_stereo_sbs = !state->mp4_stereo_sbs;
        win->needs_redraw = true;
        return;
    }

    if (key == 'l' || key == 'L' || scancode == 0x4D) {
        int target = state->progress_sec + 5;
        if (target > state->duration_sec) target = state->duration_sec;
        if (state->is_mp4) player_mp4_seek_seconds(state, target);
        else {
            state->progress_sec = target;
            if (state->wav_length) {
                state->wav_offset = (uint32_t)((uint64_t)target * state->wav_length /
                    (state->duration_sec ? state->duration_sec : 1));
                state->wav_offset &= ~3u;
            }
            state->vid_current_frame = state->vid_fps ? (uint32_t)target * state->vid_fps : 0;
            if (state->vid_frames && state->vid_current_frame >= state->vid_frames)
                state->vid_current_frame = state->vid_frames - 1u;
            state->last_civ = 0;
            state->was_playing = false;
        }
        win->needs_redraw = true;
        return;
    }
    if (key == 'j' || key == 'J' || scancode == 0x4B) {
        int target = state->progress_sec - 5;
        if (target < 0) target = 0;
        if (state->is_mp4) player_mp4_seek_seconds(state, target);
        else {
            state->progress_sec = target;
            if (state->wav_length) {
                state->wav_offset = (uint32_t)((uint64_t)target * state->wav_length /
                    (state->duration_sec ? state->duration_sec : 1));
                state->wav_offset &= ~3u;
            }
            state->vid_current_frame = state->vid_fps ? (uint32_t)target * state->vid_fps : 0;
            state->last_civ = 0;
            state->was_playing = false;
        }
        win->needs_redraw = true;
        return;
    }

    if (key == '+' || key == '=') { state->volume += 5; if (state->volume > 100) state->volume = 100; win->needs_redraw = true; return; }
    if (key == '-' || key == '_') { state->volume -= 5; if (state->volume < 0) state->volume = 0; win->needs_redraw = true; return; }

    /* Frame step re-decodes from the nearest IDR/keyframe to preserve H.264 references. */
    if (key == '.' || key == '>') {
        if (!state->is_playing && state->vid_frames) {
            if (state->is_mp4) {
                uint32_t next = state->decoded_frame_idx < 0 ? 0u : (uint32_t)state->decoded_frame_idx + 1u;
                player_mp4_begin_seek(state, next);
            } else if (state->vid_current_frame + 1u < state->vid_frames) state->vid_current_frame++;
            win->needs_redraw = true;
        }
        return;
    }
    if (key == ',' || key == '<') {
        if (!state->is_playing && state->vid_frames) {
            if (state->is_mp4) {
                uint32_t previous = state->decoded_frame_idx > 0 ? (uint32_t)state->decoded_frame_idx - 1u : 0u;
                player_mp4_begin_seek(state, previous);
            } else if (state->vid_current_frame > 0) state->vid_current_frame--;
            win->needs_redraw = true;
        }
        return;
    }

    if (key == 's' || key == 'S') { state->show_subs = !state->show_subs; win->needs_redraw = true; return; }
    if (key == 'q' || key == 'Q') {
        state->quality = state->is_mp4 ? (state->quality + 1) % 2 : (state->quality + 1) % 4;
        win->needs_redraw = true; return;
    }
    if (key == 'p' || key == 'P') { state->power_saving = !state->power_saving; win->needs_redraw = true; return; }
}

static void player_on_close(struct window *win) {
    if (!win || !win->user_data) return;
    struct player_state *state = (struct player_state *)win->user_data;
    if (!state->is_mp4) {
        if (hda_has_output()) hda_stop(); else ac97_stop();
    }
    player_release_media(state);
    kfree(state);
    win->user_data = NULL;
}

static void player_load_media(struct player_state *state, const char *path) {
    if (!state || !path) return;
    if (!state->is_mp4 && (state->wav_data || state->file_data)) {
        if (hda_has_output()) hda_stop(); else ac97_stop();
    }
    player_release_media(state);
    state->duration_sec = 0;
    state->progress_sec = 0;
    state->last_civ = 0;
    state->last_tick = pit_get_ticks();
    state->last_sec_tick = pit_get_ticks();
    state->quality = 1; /* Bilinear is the default for legacy video; MP4 auto-downgrades when decode-bound. */
    state->perf_quality = -1;
    state->frame_skip = 0;
    state->power_saving = false;
    state->slow_frames = 0;
    state->fast_frames = 0;
    state->frame_time_ms = 0;

    struct vfs_node *file_node = vfs_open(path);
    if (!file_node || file_node->type != VFS_FILE) {
        kprintf("[Player] File not found: %s\n", path);
        return;
    }

    /* MP4: parse only the moov index and read compressed samples from VFS on demand. */
    if (player_path_has_ext(path, ".mp4")) {
        if (mp4_demux_vfs(file_node, &state->mp4) != 0) {
            kprintf("[MP4] Unsupported or invalid MP4 (requires H.264/AVC): %s\n", path);
            player_release_media(state);
            return;
        }
        state->mp4_node = file_node; /* VFS owns this node. */
        state->is_mp4 = true;
        state->is_video = true;
        state->vid_width = (uint16_t)state->mp4.width;
        state->vid_height = (uint16_t)state->mp4.height;
        uint32_t fps = (state->mp4.fps_den && state->mp4.fps_num)
            ? state->mp4.fps_num / state->mp4.fps_den : 30u;
        if (fps < 1u) fps = 1u;
        if (fps > 120u) fps = 120u;
        state->vid_fps = (uint8_t)fps;
        state->vid_frames = state->mp4.sample_count;
        state->duration_sec = (int)(state->mp4.duration_ms / 1000u);
        if (state->duration_sec == 0 && state->mp4.sample_count && fps)
            state->duration_sec = (int)(state->mp4.sample_count / fps);
        state->mp4_decode_index = 0;
        state->decoded_frame_idx = -1;
        state->mp4_next_due_ms = pit_get_ms();
        state->mp4_stereo_sbs = false;
        intel_media_decoder_query(7, &state->intel_media);
        if (state->mp4.audio.present) {
            kprintf("[MP4] AAC track detected: %u Hz, %u ch, %u access units, ASC=%u bytes; decode backend is not linked yet.\n",
                    state->mp4.audio.sample_rate, state->mp4.audio.channels,
                    state->mp4.audio.sample_count, state->mp4.audio.audio_specific_config_size);
        } else if (state->mp4.audio.track_detected) {
            kprintf("[MP4] Audio track exists but its codec/configuration is not supported.\n");
        } else {
            kprintf("[MP4] No audio track found.\n");
        }
        if (state->intel_media.h264_fixed_function_capable) {
            kprintf("[MP4] %s (PCI %04x:%04x); H.264 fixed-function hardware is present, but native command submission is pending; using H.264 software decoder.\n",
                    state->intel_media.device_name, state->intel_media.vendor_id, state->intel_media.device_id);
        }
        if (!player_mp4_reset_decoder(state)) {
            kprintf("[MP4] H.264 decoder initialization failed: %s\n", path);
            player_release_media(state);
            return;
        }
        state->is_playing = true;
        player_load_subtitles(state, path);
        kprintf("[MP4] On-demand playback: %ux%u, %u samples, %d sec; compressed frames are not retained in RAM.\n",
                state->mp4.width, state->mp4.height, state->mp4.sample_count, state->duration_sec);
    } else {
        /* Legacy formats are small/simple raw payloads and still use an in-memory buffer. */
        size_t file_size = file_node->size;
        if (!file_size || file_size > 64u * 1024u * 1024u) {
            kprintf("[Player] Legacy media exceeds 64 MiB limit; MP4 is streamed on demand.\n");
            return;
        }
        state->file_data = (uint8_t *)kmalloc(file_size);
        if (!state->file_data) {
            kprintf("[Player] Could not allocate %u bytes for media.\n", (uint32_t)file_size);
            return;
        }
        int got = vfs_read(file_node, state->file_data, file_size, 0);
        if (got != (int)file_size) {
            kprintf("[Player] Short read: got %d of %u bytes.\n", got, (uint32_t)file_size);
            player_release_media(state);
            return;
        }

        bool is_mp3 = player_path_has_ext(path, ".mp3");
        if (is_mp3) {
            mp3_pcm_t pcm;
            if (mp3_decode_file(state->file_data, file_size, &pcm) == 0) {
                kfree(state->file_data);
                state->file_data = (uint8_t *)pcm.pcm;
                file_size = (size_t)pcm.samples * pcm.channels * 2u;
                state->wav_data = state->file_data;
                state->wav_length = (uint32_t)file_size;
                state->audio_sample_rate = pcm.sample_rate;
                state->audio_channels = (uint8_t)pcm.channels;
                state->audio_bits = 16;
                state->duration_sec = (pcm.sample_rate && pcm.channels)
                    ? (int)(pcm.samples / (pcm.sample_rate * pcm.channels)) : 0;
                state->is_playing = true;
                kprintf("[MP3] Decoded PCM: %u Hz, %u ch, %u sec.\n",
                        pcm.sample_rate, pcm.channels, (uint32_t)state->duration_sec);
            } else {
                kprintf("[MP3] Decode failed: %s\n", path);
                player_release_media(state);
            }
        } else if (file_size >= 16 && memcmp(state->file_data, "ZVID", 4) == 0) {
            struct zv_header *zv = (struct zv_header *)state->file_data;
            if (!zv->width || !zv->height || !zv->fps ||
                (uint64_t)zv->width * zv->height * 2u * zv->total_frames > file_size - 16u) {
                player_release_media(state);
                return;
            }
            state->is_video = true;
            state->vid_width = zv->width; state->vid_height = zv->height; state->vid_fps = zv->fps;
            state->vid_format = ZVFMT_RGB565; state->vid_frames = zv->total_frames;
            state->audio_channels = zv->channels; state->audio_sample_rate = zv->sample_rate; state->audio_bits = 16;
            state->vid_frame_bytes = (uint32_t)zv->width * zv->height * 2u;
            state->vid_data = state->file_data + 16;
            state->wav_data = state->vid_data + (state->vid_frames * state->vid_frame_bytes);
            state->wav_length = (uint32_t)(file_size - 16u - (size_t)state->vid_frames * state->vid_frame_bytes);
            state->audio_offset = 16u + state->vid_frames * state->vid_frame_bytes;
            state->audio_size = state->wav_length;
            state->duration_sec = state->vid_frames / state->vid_fps;
            state->is_playing = true;
            player_load_subtitles(state, path);
        } else if (file_size >= sizeof(struct zv2_header) && memcmp(state->file_data, "ZV2", 3) == 0) {
            struct zv2_header *zv = (struct zv2_header *)state->file_data;
            if (!zv->width || !zv->height || !zv->fps || !zv->total_frames) {
                player_release_media(state);
                return;
            }
            state->is_video = true;
            state->vid_width = zv->width; state->vid_height = zv->height; state->vid_fps = zv->fps;
            state->vid_format = zv->format; state->vid_frames = zv->total_frames;
            state->audio_channels = zv->channels; state->audio_sample_rate = zv->sample_rate;
            state->audio_bits = zv->bits ? zv->bits : 16;
            state->vid_frame_bytes = state->vid_width * state->vid_height *
                ((state->vid_format == ZVFMT_RGB565) ? 2u :
                 (state->vid_format == ZVFMT_RGB888) ? 3u :
                 (state->vid_format == ZVFMT_RGBA888) ? 4u : 0u);
            if (!state->vid_frame_bytes && state->vid_format == ZVFMT_YUV420)
                state->vid_frame_bytes = state->vid_width * state->vid_height * 3u / 2u;
            if (!state->vid_frame_bytes || (uint64_t)state->vid_frame_bytes * state->vid_frames > file_size - sizeof(*zv)) {
                player_release_media(state);
                return;
            }
            state->vid_data = state->file_data + sizeof(*zv);
            if (zv->seek_table_offset && zv->seek_table_offset < file_size)
                state->vid_seek_table = (uint32_t *)(state->file_data + zv->seek_table_offset);
            if (zv->audio_offset && zv->audio_offset < file_size) {
                state->wav_data = state->file_data + zv->audio_offset;
                state->wav_length = (zv->audio_size && zv->audio_size <= file_size - zv->audio_offset)
                    ? zv->audio_size : (uint32_t)(file_size - zv->audio_offset);
            } else {
                size_t audio_off = sizeof(*zv) + (size_t)state->vid_frame_bytes * state->vid_frames;
                state->wav_data = state->file_data + audio_off;
                state->wav_length = (uint32_t)(file_size - audio_off);
            }
            state->audio_offset = (uint32_t)(state->wav_data - state->file_data);
            state->audio_size = state->wav_length;
            state->duration_sec = state->vid_frames / state->vid_fps;
            state->is_playing = true;
            player_load_subtitles(state, path);
        } else if (file_size > sizeof(struct wav_header)) {
            struct wav_header *wav = (struct wav_header *)state->file_data;
            if (memcmp(wav->riff, "RIFF", 4) == 0 && memcmp(wav->wave, "WAVE", 4) == 0) {
                size_t pos = 12;
                uint32_t data_offset = 0, data_length = 0;
                while (pos + 8u <= file_size) {
                    uint32_t chunk_size;
                    memcpy(&chunk_size, state->file_data + pos + 4u, sizeof(chunk_size));
                    if (memcmp(state->file_data + pos, "data", 4) == 0) {
                        data_offset = (uint32_t)(pos + 8u);
                        data_length = chunk_size;
                        break;
                    }
                    if ((uint64_t)pos + 8u + chunk_size > file_size) break;
                    pos += 8u + chunk_size + (chunk_size & 1u);
                }
                if (data_offset && data_offset <= file_size) {
                    state->wav_data = state->file_data + data_offset;
                    state->wav_length = data_length < file_size - data_offset ? data_length : (uint32_t)(file_size - data_offset);
                    state->duration_sec = wav->byterate ? (int)(state->wav_length / wav->byterate) : 0;
                    state->audio_sample_rate = wav->sample_rate;
                    state->audio_channels = (uint8_t)wav->channels;
                    state->audio_bits = (uint8_t)wav->bits_per_sample;
                    state->is_playing = true;
                } else {
                    player_release_media(state);
                }
            } else {
                kprintf("[Player] Unsupported media type: %s\n", path);
                player_release_media(state);
            }
        } else {
            player_release_media(state);
        }
    }

    state->progress_sec = 0;
    state->wav_offset = 0;
    state->last_civ = 0;
    state->vid_current_frame = 0;
    state->last_tick = pit_get_ticks();
    state->last_sec_tick = pit_get_ticks();
    if (state->duration_sec < 0) state->duration_sec = 0;

    const char *filename = strrchr(path, '/');
    filename = filename ? filename + 1 : path;
    strncpy(state->tracks[0], filename, sizeof(state->tracks[0]) - 1u);
    state->tracks[0][sizeof(state->tracks[0]) - 1u] = '\0';
}

static void player_load_playlist(struct player_state *state, const char *dir_path) {
    state->playlist_count = 0;
    state->playlist_idx = 0;
    if (!dir_path) return;
    struct vfs_node *dir = vfs_resolve_path(dir_path);
    if (!dir || dir->type != VFS_DIRECTORY) return;
    struct vfs_dirent entries[64];
    int n = vfs_readdir(dir, entries, 64);
    for (int i = 0; i < n && state->playlist_count < 16; i++) {
        if (entries[i].type != VFS_FILE) continue;
        int l = strlen(entries[i].name);
        bool media = false;
        if (l > 4) {
            const char *e = &entries[i].name[l-4];
            if (strcmp(e, ".zv2") == 0 || strcmp(e, ".zvid") == 0 ||
                strcmp(e, ".wav") == 0 || strcmp(e, ".mp4") == 0 ||
                strcmp(e, ".mp3") == 0) media = true;
        }
        if (!media) continue;
        int dl = strlen(dir_path);
        if (dl + 1 + l < 127) {
            strcpy(state->playlist[state->playlist_count], dir_path);
            if (dir_path[dl-1] != '/') strcat(state->playlist[state->playlist_count], "/");
            strcat(state->playlist[state->playlist_count], entries[i].name);
            state->playlist_count++;
        }
    }
    kprintf("Playlist loaded: %d entries from %s\n", state->playlist_count, dir_path);
}

struct window *audio_player_open_file(const char *path) {
    struct window *win = wm_create_window("MP4 & 3D Player Pro", 150, 80, PLAYER_WIDTH, PLAYER_HEIGHT);
    if (!win) return NULL;
    
    struct player_state *state = kcalloc(1, sizeof(struct player_state));
    if (!state) { wm_destroy_window(win); return NULL; }

    state->volume = 80;
    state->show_subs = true;
    state->quality = 2;

    if (path) {
        player_load_media(state, path);
        // Try loading playlist from the file's directory
        char dir[128];
        strncpy(dir, path, 127);
        dir[127] = '\0';
        int len = strlen(dir);
        int last_slash = len;
        while (last_slash > 0 && dir[last_slash-1] != '/') last_slash--;
        if (last_slash > 0) {
            dir[last_slash] = '\0';
            if (last_slash > 1) dir[last_slash-1] = '\0';
            player_load_playlist(state, dir);
            for (int i = 0; i < state->playlist_count; i++) {
                if (strcmp(state->playlist[i], path) == 0) { state->playlist_idx = i; break; }
            }
        }
    } else {
        state->duration_sec = 214;
        strcpy(state->tracks[0], "1. Zarqaa Kernel Boot Tune");
    }
    strcpy(state->tracks[1], "2. Memory Leak Blues");
    strcpy(state->tracks[2], "3. Page Fault in Nonpaged Area");

    win->user_data = state;
    win->on_draw = player_draw;
    win->on_mouse = player_on_mouse;
    win->on_key = player_on_key;
    win->on_close = player_on_close;

    return win;
}

static void stream_download_cb(const char *body, int body_len, int status_code, void *arg) {
    (void)arg;
    if (status_code != 200 || !body || body_len <= 0) {
        kprintf("Stream download failed: status=%d len=%d\n", status_code, body_len);
        return;
    }
    // Save to ramfs
    struct vfs_node *root = vfs_get_root();
    struct vfs_node *f = vfs_create_file(root, "stream_media", body_len);
    if (f) {
        vfs_write(f, body, body_len);
        kprintf("Stream saved: %d bytes to /stream_media\n", body_len);
        audio_player_open_file("/stream_media");
    } else {
        kprintf("Failed to create stream file\n");
    }
}

struct window *video_player_open_file(const char *path) {
    struct window *win = audio_player_open_file(path);
    if (win) {
        strncpy(win->title, "MP4 & 3D Player Pro", 63);
        win->title[63] = '\0';
        win->needs_redraw = true;
    }
    return win;
}

struct window *audio_player_open(void) {
    return audio_player_open_file(NULL);
}

/* Video-first entry point: same unified media engine, video-oriented title. */
struct window *video_player_open(void) {
    struct window *win = audio_player_open_file(NULL);
    if (win) {
        strncpy(win->title, "MP4 & 3D Player Pro", 63);
        win->title[63] = '\0';
        win->needs_redraw = true;
    }
    return win;
}

void audio_player_open_url(const char *url_str) {
    parsed_url_t url;
    if (url_parse(url_str, &url) != 0) {
        kprintf("Invalid URL: %s\n", url_str);
        return;
    }
    kprintf("Streaming: %s\n", url_str);
    http_get(&url, stream_download_cb, NULL);
}
