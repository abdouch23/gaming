/*
 * Zarqaa OS 0.1 - Font Header
 * Creator: Abdelhak Chabbi
 */

#ifndef DRIVERS_FONT_H
#define DRIVERS_FONT_H

#include "zarqaa/types.h"

#define FONT_WIDTH  8
#define FONT_HEIGHT 16

const uint8_t *font_get_glyph(char c);
void font_build_glyph_aa_cache(void);
const uint8_t *font_get_glyph_alpha_row(char c, int y);
void fb_draw_string_aa_clipped(int x, int y, const char *s, color_t fg, const rect_t *clip);
/* Pixel width of `s` in the UI font (what fb_draw_string_transparent draws). */
int fb_text_width(const char *s);
/* Copy `s` into `out`, cut to fit `max_px` with a trailing "..." when needed. */
void fb_text_fit(const char *s, int max_px, char *out, int out_size);

/* Unified enhanced glyph renderer: AA + gamma-correct blend + optional bold/italic */
void font_draw_glyph(int x, int y, char c, color_t fg, int zoom, bool bold, bool italic);
color_t font_blend_pixels(color_t fg, color_t bg, uint8_t alpha);

#endif /* DRIVERS_FONT_H */
