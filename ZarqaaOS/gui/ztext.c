#include <stddef.h>
#include "gui/ztext.h"
#include "gui/ztext_fonts.h"

#define ZT_QMARK 31 /* glyph index of '?' */

static int zt_decode(const char **sp)
{
    const unsigned char *s = (const unsigned char *)*sp;
    int cp = s[0], n = 1;
    if (cp >= 0xE0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80 && cp < 0xF0) {
        cp = ((cp & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F); n = 3;
    } else if (cp >= 0xC0 && cp < 0xE0 && (s[1] & 0xC0) == 0x80) {
        cp = ((cp & 0x1F) << 6) | (s[1] & 0x3F); n = 2;
    }
    *sp += n;
    return cp;
}

static int zt_glyph_index(int cp)
{
    if (cp >= 32 && cp <= 126) return cp - 32;
    if (cp == 0xB7) return 95;
    if (cp == 0x2026) return 96;
    return ZT_QMARK;
}

static const ztext_fontdata_t *zt_font(ztext_font_t f)
{
    return &ztext_fontdata[(unsigned)f < ZTEXT_FONT_COUNT ? f : 0];
}

static int zt_kern(const ztext_fontdata_t *fd, int a, int b)
{
    unsigned key = (unsigned)(a << 8 | b);
    int lo = 0, hi = fd->nkern - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        unsigned k = fd->kern[mid].key;
        if (k == key) return fd->kern[mid].v;
        if (k < key) lo = mid + 1; else hi = mid - 1;
    }
    return 0;
}

int ztext_measure_x256(ztext_font_t font, const char *str, int ls)
{
    const ztext_fontdata_t *fd = zt_font(font);
    int w = 0, prev = -1;
    while (str && *str) {
        int g = zt_glyph_index(zt_decode(&str));
        if (prev >= 0) w += zt_kern(fd, prev, g);
        w += fd->glyphs[g * fd->nvar].adv + ls;
        prev = g;
    }
    return w;
}

int ztext_measure(ztext_font_t font, const char *str, int ls)
{
    return (ztext_measure_x256(font, str, ls) + 255) >> 8;
}

static inline uint32_t zt_div255(uint32_t t)
{
    t += 128;
    return (t + (t >> 8)) >> 8;
}

static void zt_blit(ztext_target_t *t, const ztext_fontdata_t *fd, const ztext_glyph_t *g,
                    int x, int y, uint32_t color, const uint8_t *lut)
{
    int x0 = x + g->xoff, y0 = y + g->yoff;
    int w = g->w, h = g->h;
    int sx = 0, sy = 0;
    if (x0 < t->clip_x0) { sx = t->clip_x0 - x0; }
    if (y0 < t->clip_y0) { sy = t->clip_y0 - y0; }
    int ex = x0 + w > t->clip_x1 ? t->clip_x1 - x0 : w;
    int ey = y0 + h > t->clip_y1 ? t->clip_y1 - y0 : h;
    if (sx >= ex || sy >= ey) return;
    uint32_t ca = color >> 24;
    uint32_t sr = (color >> 16) & 0xFF, sg = (color >> 8) & 0xFF, sb = color & 0xFF;
    const uint8_t *src = fd->bitmap + g->off;
    for (int j = sy; j < ey; j++) {
        uint32_t *dp = t->px + (size_t)(y0 + j) * t->stride_px + x0;
        const uint8_t *sp = src + j * w;
        for (int i = sx; i < ex; i++) {
            uint32_t a = sp[i];
            if (!a) continue;
            a = lut[a];
            if (ca != 255) a = zt_div255(a * ca);
            if (!a) continue;
            uint32_t d = dp[i];
            if (a == 255) { dp[i] = 0xFF000000u | (color & 0xFFFFFF); continue; }
            uint32_t dr = (d >> 16) & 0xFF, dg = (d >> 8) & 0xFF, db = d & 0xFF;
            dr = (sr * a + dr * (255 - a) + 127) / 255;
            dg = (sg * a + dg * (255 - a) + 127) / 255;
            db = (sb * a + db * (255 - a) + 127) / 255;
            dp[i] = 0xFF000000u | dr << 16 | dg << 8 | db;
        }
    }
}

int ztext_draw_x256(ztext_target_t *t, ztext_font_t font, int x256, int baseline_y,
                    const char *str, uint32_t color, int ls)
{
    const ztext_fontdata_t *fd = zt_font(font);
    uint32_t lum = (((color >> 16) & 0xFF) * 54 + ((color >> 8) & 0xFF) * 183 + (color & 0xFF) * 19) >> 8;
    const uint8_t *lut = lum >= 128 ? ztext_lut_light : ztext_lut_dark;
    int pen = x256, prev = -1;
    int visible_y = baseline_y - fd->ascent - 2 < t->clip_y1 && baseline_y + fd->descent + 2 > t->clip_y0;
    while (str && *str) {
        int g = zt_glyph_index(zt_decode(&str));
        if (prev >= 0) pen += zt_kern(fd, prev, g);
        if (visible_y) {
            int xi, v;
            if (fd->nvar == 1) {
                xi = (pen + 128) >> 8; v = 0;
            } else {
                int q = ((pen & 255) * fd->nvar + 128) >> 8;
                xi = pen >> 8;
                if (q >= fd->nvar) { q = 0; xi++; }
                v = q;
            }
            const ztext_glyph_t *gl = &fd->glyphs[g * fd->nvar + v];
            if (gl->w && xi < t->clip_x1 + 256)
                zt_blit(t, fd, gl, xi, baseline_y, color, lut);
        }
        pen += fd->glyphs[g * fd->nvar].adv + ls;
        prev = g;
    }
    return pen - x256;
}

int ztext_draw(ztext_target_t *t, ztext_font_t font, int x, int baseline_y,
               const char *str, uint32_t color, int ls)
{
    return (ztext_draw_x256(t, font, x * 256, baseline_y, str, color, ls) + 255) >> 8;
}

int ztext_draw_ellipsized(ztext_target_t *t, ztext_font_t font, int x, int baseline_y,
                          const char *str, uint32_t color, int ls, int max_width)
{
    if (!str) return 0;
    if (max_width <= 0) return 0;
    int full = ztext_measure_x256(font, str, ls);
    if (full <= max_width * 256) return ztext_draw(t, font, x, baseline_y, str, color, ls);

    const ztext_fontdata_t *fd = zt_font(font);
    int ell = fd->glyphs[96 * fd->nvar].adv + ls;
    int budget = max_width * 256 - ell;
    if (budget < 0) return 0;
    int w = 0, prev = -1;
    const char *s = str, *end = str;
    while (*s) {
        const char *next = s;
        int g = zt_glyph_index(zt_decode(&next));
        int nw = w + (prev >= 0 ? zt_kern(fd, prev, g) : 0) + fd->glyphs[g * fd->nvar].adv + ls;
        if (nw > budget) break;
        w = nw; prev = g; s = next; end = s;
    }
    char buf[256];
    int n = (int)(end - str);
    if (n > (int)sizeof buf - 4) n = (int)sizeof buf - 4;
    for (int i = 0; i < n; i++) buf[i] = str[i];
    /* U+2026 */
    buf[n] = (char)0xE2; buf[n + 1] = (char)0x80; buf[n + 2] = (char)0xA6; buf[n + 3] = 0;
    return ztext_draw(t, font, x, baseline_y, buf, color, ls);
}

int ztext_ascent(ztext_font_t f) { return zt_font(f)->ascent; }
int ztext_descent(ztext_font_t f) { return zt_font(f)->descent; }
int ztext_line_height(ztext_font_t f) { return zt_font(f)->line_h; }
int ztext_font_px(ztext_font_t f) { return zt_font(f)->px; }
