/* ztext - multi-size, multi-weight anti-aliased text (Inter, baked atlases).
 * Freestanding C11. Glyph data lives in include/gui/ztext_fonts.h (generated
 * by tools/ztext_bake/bake.py); all positions use 24.8 fixed point. */
#ifndef ZTEXT_H
#define ZTEXT_H

#include <stdint.h>

typedef enum {
    ZTEXT_11_REGULAR = 0,
    ZTEXT_12_REGULAR,
    ZTEXT_13_REGULAR,
    ZTEXT_13_SEMIBOLD,
    ZTEXT_13_BOLD,
    ZTEXT_16_REGULAR,
    ZTEXT_24_BOLD,
    ZTEXT_48_LIGHT,   /* hero headline */
    ZTEXT_72_LIGHT,   /* lock clock: digits, ':', 'A','P','M', space, '.', '-', '/' only */
    ZTEXT_FONT_COUNT
} ztext_font_t;

/* 32-bit XRGB target. Layout of the first four fields matches zsr_surface_t
 * except stride is in pixels; use ztext_target_init() to convert. Clip is
 * [clip_x0,clip_x1) x [clip_y0,clip_y1). */
typedef struct {
    uint32_t *px;
    int w, h, stride_px;
    int clip_x0, clip_y0, clip_x1, clip_y1;
} ztext_target_t;

/* pitch_bytes as in zsr_surface_t.pitch; clip is reset to the whole surface. */
static inline void ztext_target_init(ztext_target_t *t, uint32_t *pixels,
                                     int width, int height, int pitch_bytes)
{
    t->px = pixels; t->w = width; t->h = height; t->stride_px = pitch_bytes / 4;
    t->clip_x0 = 0; t->clip_y0 = 0; t->clip_x1 = width; t->clip_y1 = height;
}

/* Strings are UTF-8. Supported: ASCII 32..126, U+00B7 (·), U+2026 (…);
 * anything else draws as '?'. letter_spacing is in 1/256 px, added after
 * every glyph (CSS semantics, trailing spacing included in measure). */
#define ZTEXT_LS(px_x1000) (((px_x1000) * 256) / 1000)   /* .10em @13px: ZTEXT_LS(1300) */

/* Width in 1/256 px and in whole px (rounded up). */
int ztext_measure_x256(ztext_font_t font, const char *str, int letter_spacing);
int ztext_measure(ztext_font_t font, const char *str, int letter_spacing);

/* x is integer px; use ztext_draw_x256 for subpixel placement (x in 1/256 px).
 * Returns advance width in 1/256 px. color_argb: straight alpha; dst is opaque. */
int ztext_draw_x256(ztext_target_t *t, ztext_font_t font, int x256, int baseline_y,
                    const char *str, uint32_t color_argb, int letter_spacing);
int ztext_draw(ztext_target_t *t, ztext_font_t font, int x, int baseline_y,
               const char *str, uint32_t color_argb, int letter_spacing);

/* Draws str, replacing the tail with "…" if wider than max_width px.
 * Returns drawn width in px. */
int ztext_draw_ellipsized(ztext_target_t *t, ztext_font_t font, int x, int baseline_y,
                          const char *str, uint32_t color_argb, int letter_spacing,
                          int max_width);

int ztext_ascent(ztext_font_t font);      /* px above baseline */
int ztext_descent(ztext_font_t font);     /* px below baseline (positive) */
int ztext_line_height(ztext_font_t font); /* ascent + descent + line gap */
int ztext_font_px(ztext_font_t font);

#endif
