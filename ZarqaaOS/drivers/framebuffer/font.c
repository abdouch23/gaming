/*
 * Zarqaa OS - Unified Retina-Grade Font Engine
 * Creator: Abdelhak Chabbi & AI
 *
 * Single font source (TTF atlas, 16px) for the whole OS.
 * - Coverage is re-sampled into a stable 8x16 cell.
 * - "Strong contrast": gamma + S-curve sharpening of coverage.
 * - "Smooth bevel": directional edge lighting from the coverage gradient.
 * - Gamma-correct compositing in linear light (no dark fringes).
 */

#include "drivers/font.h"
#include "drivers/framebuffer.h"
#include "drivers/font_atlas.h"

#define GLYPH_CACHE_CHARS 128
static uint8_t g_glyph_aa_cache[GLYPH_CACHE_CHARS][FONT_HEIGHT][FONT_WIDTH];
static uint8_t g_glyph_mono_cache[GLYPH_CACHE_CHARS][FONT_HEIGHT];
static bool g_glyph_aa_ready = false;

/* gamma 0.70 sampled at 1/16 steps, then a gentle contrast S-curve */
static const uint8_t g_gamma82[17] = {
      0,  37,  60,  80,  97, 113, 129, 144, 157,
    171, 184, 197, 209, 221, 233, 245, 255
};

static inline uint8_t enhance_contrast(uint8_t a) {
    int idx = a >> 4;
    int frc = a & 15;
    int g0 = g_gamma82[idx];
    int g1 = g_gamma82[idx + 1];
    int g = g0 + ((g1 - g0) * frc + 8) / 16;
    int c = 128 + ((g - 128) * 108) / 100; /* gentle contrast 1.08 */
    if (c < 0) c = 0;
    if (c > 255) c = 255;
    return (uint8_t)c;
}

static inline uint8_t atlas_px(int ax, int ay) {
    if (ax < 0 || ay < 0 || ax >= FONT_ATLAS_WIDTH || ay >= FONT_ATLAS_HEIGHT) return 0;
    return font_bitmap[ay * FONT_ATLAS_WIDTH + ax];
}

/* Sample one output cell pixel from the TTF atlas with area-averaged horizontal downsample */
static uint8_t sample_cell(const baked_char_t *b, int ox, int oy) {
    int w = b->x1 - b->x0;
    if (w <= 0) return 0;
    int top = 12 + b->yoff;             /* baseline at row 12 */
    int ay = b->y0 + (oy - top);        /* 1:1 vertical, padded rows are zero */
    int sx0 = b->x0 + (ox * w) / FONT_WIDTH;
    int sx1 = b->x0 + ((ox + 1) * w) / FONT_WIDTH;
    if (sx1 <= sx0) sx1 = sx0 + 1;
    int sum = 0, n = 0;
    for (int x = sx0; x < sx1 && x < b->x1; x++) {
        sum += atlas_px(x, ay);
        n++;
    }
    return n ? (uint8_t)(sum / n) : 0;
}

/* Unified glyph source for every text renderer in the OS */
const uint8_t *font_get_glyph(char c) {
    if (!g_glyph_aa_ready) font_build_glyph_aa_cache();
    return &g_glyph_mono_cache[(uint8_t)c][0];
}

void font_build_glyph_aa_cache(void) {
    if (g_glyph_aa_ready) return;

    for (int c = 0; c < GLYPH_CACHE_CHARS; c++) {
        int ci;
        if (c >= 32 && c <= 126) ci = c - 32;
        else if (c == 0) ci = 0;        /* space */
        else ci = 63 - 32;              /* '?' fallback */
        const baked_char_t *b = &font_cdata[ci];

        /* Pass 1: resample coverage + contrast */
        for (int y = 0; y < FONT_HEIGHT; y++) {
            for (int x = 0; x < FONT_WIDTH; x++) {
                uint8_t a = sample_cell(b, x, y);
                g_glyph_aa_cache[c][y][x] = enhance_contrast(a);
            }
        }

        /* Pass 2: smooth bevel from coverage gradient (top-left light, bottom-right shade) */
        for (int y = 0; y < FONT_HEIGHT; y++) {
            uint8_t rowmask = 0;
            for (int x = 0; x < FONT_WIDTH; x++) {
                int a = g_glyph_aa_cache[c][y][x];
                int tl = (x > 0 && y > 0) ? g_glyph_aa_cache[c][y-1][x-1] : a;
                int br = (x < FONT_WIDTH-1 && y < FONT_HEIGHT-1) ? g_glyph_aa_cache[c][y+1][x+1] : a;
                int bevel = ((tl - br) * 12) / 100;   /* subtle, no halos */
                int v = a + bevel;
                if (v < 0) v = 0;
                if (v > 255) v = 255;
                g_glyph_aa_cache[c][y][x] = (uint8_t)v;
                if (v >= 96) rowmask |= (1 << (FONT_WIDTH - 1 - x));
            }
            g_glyph_mono_cache[c][y] = (uint8_t)rowmask;
        }
    }
    g_glyph_aa_ready = true;
}

const uint8_t *font_get_glyph_alpha_row(char c, int y) {
    if (!g_glyph_aa_ready) font_build_glyph_aa_cache();
    if ((uint8_t)c >= GLYPH_CACHE_CHARS || y < 0 || y >= FONT_HEIGHT) return NULL;
    return &g_glyph_aa_cache[(uint8_t)c][y][0];
}

/* ---- Gamma-correct blending in linear light ---- */
static uint8_t g_s2l[256], g_l2s[256];
static bool g_gamma_ready = false;

static inline uint8_t isqrt8(int v) {
    if (v <= 0) return 0;
    int r = 0;
    for (int bit = 1 << 14; bit; bit >>= 2) {
        if (v - r - bit >= 0) { v -= r + bit; r = (r >> 1) + bit; }
        else r >>= 1;
    }
    return (uint8_t)r;
}

static void build_gamma_luts(void) {
    if (g_gamma_ready) return;
    for (int i = 0; i < 256; i++) {
        g_s2l[i] = (uint8_t)((i * i + 127) / 255); /* gamma 2.0 */
        g_l2s[i] = isqrt8(i * 255);
    }
    g_gamma_ready = true;
}

static inline uint8_t lin_blend(uint8_t fg, uint8_t bg, uint8_t a) {
    int fl = g_s2l[fg];
    int bl = g_s2l[bg];
    int out = (fl * a + bl * (255 - a) + 127) / 255;
    return g_l2s[out];
}

/* Linear-light text pixel writer (works on the current render target) */
static void fb_blend_text_pixel(int x, int y, color_t fg, uint8_t a, const rect_t *clip) {
    if (clip) {
        if (x < clip->x || y < clip->y || x >= clip->x + clip->width || y >= clip->y + clip->height) return;
    }
    color_t dst = fb_getpixel(x, y);
    uint8_t r = lin_blend((fg >> 16) & 0xFF, (dst >> 16) & 0xFF, a);
    uint8_t g = lin_blend((fg >> 8)  & 0xFF, (dst >> 8)  & 0xFF, a);
    uint8_t b = lin_blend( fg        & 0xFF,  dst        & 0xFF, a);
    fb_putpixel(x, y, 0xFF000000 | (r << 16) | (g << 8) | b);
}

/* Gamma-correct blend between two opaque colors (public for other renderers) */
color_t font_blend_pixels(color_t fg, color_t bg, uint8_t a) {
    if (!g_gamma_ready) build_gamma_luts();
    if (a == 0) return bg;
    if (a == 255) return fg | 0xFF000000;
    uint8_t r = lin_blend((fg >> 16) & 0xFF, (bg >> 16) & 0xFF, a);
    uint8_t g = lin_blend((fg >> 8)  & 0xFF, (bg >> 8)  & 0xFF, a);
    uint8_t b = lin_blend( fg        & 0xFF,  bg        & 0xFF, a);
    return 0xFF000000 | (r << 16) | (g << 8) | b;
}

/* Draw one glyph with enhanced AA, gamma-correct blending, zoom and style */
void font_draw_glyph(int x, int y, char c, color_t fg, int zoom, bool bold, bool italic) {
    if (!g_gamma_ready) build_gamma_luts();
    if (zoom < 1) zoom = 1;
    if (c < 32 || c >= 127) c = '?';
    const baked_char_t *b = &font_cdata[(int)c - 32];

    /* Grid callers (editor, terminal) advance a fixed FONT_WIDTH cell, so
     * centre the proportional glyph's ink in that cell. */
    int px = x + ((FONT_WIDTH - (b->x1 - b->x0)) * zoom) / 2;
    int py = y + (FONT_SIZE + b->yoff) * zoom; /* baseline-aligned */

    for (int dy = 0; dy < (b->y1 - b->y0); dy++) {
        for (int dx = 0; dx < (b->x1 - b->x0); dx++) {
            int a = atlas_px(b->x0 + dx, b->y0 + dy);
            if (!a) continue;
            a = enhance_contrast((uint8_t)a);
            if (bold) a = 255 - ((255 - a) * (255 - a) + 127) / 255;
            if (a == 0) continue;
            int ix = italic ? (dy / 4) : 0;
            for (int sy = 0; sy < zoom; sy++) {
                for (int sx = 0; sx < zoom; sx++) {
                    int tx = px + dx * zoom + ix + sx;
                    int ty = py + dy * zoom + sy;
                    color_t dst = fb_getpixel(tx, ty);
                    fb_putpixel(tx, ty, font_blend_pixels(fg, dst, (uint8_t)a));
                }
            }
        }
    }
}

void fb_draw_string_aa_clipped(int x, int y, const char *s, color_t fg, const rect_t *clip) {
    if (!s) return;
    if (!g_gamma_ready) build_gamma_luts();

    int cx = x;
    int cy = y + FONT_SIZE; /* TTF baseline (matches baked atlas metrics) */

    while (*s) {
        char c = *s++;
        if (c == '\n') {
            cy += FONT_SIZE;
            cx = x;
            continue;
        }
        if (c < 32 || c >= 127) c = '?';
        const baked_char_t *b = &font_cdata[(int)c - 32];

        int px = cx + b->xoff;
        int py = cy + b->yoff;
        for (int dy = 0; dy < (b->y1 - b->y0); dy++) {
            for (int dx = 0; dx < (b->x1 - b->x0); dx++) {
                uint8_t a = atlas_px(b->x0 + dx, b->y0 + dy);
                if (!a) continue;
                a = enhance_contrast(a);          /* strong contrast + gamma */
                fb_blend_text_pixel(px + dx, py + dy, fg, a, clip); /* linear-light blend */
            }
        }
        cx += b->xadvance;
    }
}

int fb_text_width(const char *s) {
    int w = 0;
    for (; s && *s && *s != '\n'; s++) {
        char c = (*s < 32 || *s >= 127) ? '?' : *s;
        w += font_cdata[(int)c - 32].xadvance;
    }
    return w;
}

void fb_text_fit(const char *s, int max_px, char *out, int out_size) {
    if (!out || out_size <= 0) return;
    out[0] = '\0';
    if (!s) return;
    int n = 0;
    while (s[n] && n < out_size - 1) { out[n] = s[n]; n++; }
    out[n] = '\0';
    if (fb_text_width(out) <= max_px && !s[n]) return;

    int dots = fb_text_width("...");
    int w = 0, keep = 0;
    for (; keep < n; keep++) {
        int adv = font_cdata[(int)((s[keep] < 32 || s[keep] >= 127) ? '?' : s[keep]) - 32].xadvance;
        if (w + adv + dots > max_px) break;
        w += adv;
    }
    while (keep > 0 && out[keep - 1] == ' ') keep--;   /* no "word ..." */
    if (keep + 4 > out_size) keep = out_size - 4;
    if (keep < 0) keep = 0;
    out[keep] = '.'; out[keep + 1] = '.'; out[keep + 2] = '.'; out[keep + 3] = '\0';
}