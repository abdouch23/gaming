/*
 * SPDX-License-Identifier: MIT
 *
 * Pixman Composite Dispatch Engine
 */

#include "pixman.h"
#include "pixman_shim.h"

extern void pixman_composite_src_8888_8888_sse2(uint32_t *dst, const uint32_t *src, int count);
extern void pixman_composite_over_8888_8888_sse2(uint32_t *dst, const uint32_t *src, int count);
extern void pixman_composite_over_n_8888_sse2(uint32_t *dst, uint32_t solid, int count);
extern void pixman_fill_sse2(uint32_t *dst, int count, uint32_t val);

extern void pixman_composite_src_8888_8888_scalar(uint32_t *dst, const uint32_t *src, int count);
extern void pixman_composite_over_8888_8888_scalar(uint32_t *dst, const uint32_t *src, int count);
extern void pixman_composite_over_n_8888_scalar(uint32_t *dst, uint32_t solid, int count);
extern void pixman_fill_scalar(uint32_t *dst, int count, uint32_t val);

bool pixman_fill(uint32_t *bits,
                 int       stride_words,
                 int       x,
                 int       y,
                 int       width,
                 int       height,
                 uint32_t  color) {
    if (!bits || width <= 0 || height <= 0) return false;

    for (int row = 0; row < height; row++) {
        uint32_t *line = bits + (y + row) * stride_words + x;
        pixman_fill_sse2(line, width, color);
    }
    return true;
}

bool pixman_blt(uint32_t *src_bits,
                uint32_t *dst_bits,
                int       src_stride_words,
                int       dst_stride_words,
                int       src_x,
                int       src_y,
                int       dest_x,
                int       dest_y,
                int       width,
                int       height) {
    if (!src_bits || !dst_bits || width <= 0 || height <= 0) return false;

    for (int row = 0; row < height; row++) {
        const uint32_t *s = src_bits + (src_y + row) * src_stride_words + src_x;
        uint32_t *d = dst_bits + (dest_y + row) * dst_stride_words + dest_x;
        pixman_composite_src_8888_8888_sse2(d, s, width);
    }
    return true;
}

void pixman_image_composite(pixman_op_t      op,
                            pixman_image_t *src,
                            pixman_image_t *mask,
                            pixman_image_t *dest,
                            int16_t         src_x,
                            int16_t         src_y,
                            int16_t         mask_x,
                            int16_t         mask_y,
                            int16_t         dest_x,
                            int16_t         dest_y,
                            uint16_t        width,
                            uint16_t        height) {
    (void)mask;
    (void)mask_x;
    (void)mask_y;

    if (!src || !dest || width == 0 || height == 0) return;
    if (dest->type != 0 || !dest->bits) return; // dest must be a bits image

    int sx = src_x;
    int sy = src_y;
    int dx = dest_x;
    int dy = dest_y;
    int w  = width;
    int h  = height;

    // Dest clipping
    if (dx < 0) {
        w += dx;
        sx -= dx;
        dx = 0;
    }
    if (dy < 0) {
        h += dy;
        sy -= dy;
        dy = 0;
    }
    if (dx + w > dest->width) {
        w = dest->width - dx;
    }
    if (dy + h > dest->height) {
        h = dest->height - dy;
    }
    if (w <= 0 || h <= 0) return;

    // Custom clip rectangle on dest
    if (dest->has_clip) {
        if (dx < dest->clip.x1) {
            int diff = dest->clip.x1 - dx;
            w -= diff;
            sx += diff;
            dx = dest->clip.x1;
        }
        if (dy < dest->clip.y1) {
            int diff = dest->clip.y1 - dy;
            h -= diff;
            sy += diff;
            dy = dest->clip.y1;
        }
        if (dx + w > dest->clip.x2) {
            w = dest->clip.x2 - dx;
        }
        if (dy + h > dest->clip.y2) {
            h = dest->clip.y2 - dy;
        }
        if (w <= 0 || h <= 0) return;
    }

    // Source is Solid Fill
    if (src->type == 1) {
        uint32_t color = src->solid_color;
        if (op == PIXMAN_OP_SRC) {
            for (int r = 0; r < h; r++) {
                uint32_t *d_line = dest->bits + (dy + r) * dest->stride + dx;
                pixman_fill_sse2(d_line, w, color);
            }
        } else if (op == PIXMAN_OP_OVER) {
            for (int r = 0; r < h; r++) {
                uint32_t *d_line = dest->bits + (dy + r) * dest->stride + dx;
                pixman_composite_over_n_8888_sse2(d_line, color, w);
            }
        }
        return;
    }

    // Source is Bits image
    if (src->type == 0 && src->bits) {
        // Source clipping
        if (sx < 0) {
            w += sx;
            dx -= sx;
            sx = 0;
        }
        if (sy < 0) {
            h += sy;
            dy -= sy;
            sy = 0;
        }
        if (sx + w > src->width) {
            w = src->width - sx;
        }
        if (sy + h > src->height) {
            h = src->height - sy;
        }
        if (w <= 0 || h <= 0) return;

        if (op == PIXMAN_OP_SRC) {
            for (int r = 0; r < h; r++) {
                const uint32_t *s_line = src->bits + (sy + r) * src->stride + sx;
                uint32_t *d_line = dest->bits + (dy + r) * dest->stride + dx;
                pixman_composite_src_8888_8888_sse2(d_line, s_line, w);
            }
        } else if (op == PIXMAN_OP_OVER) {
            for (int r = 0; r < h; r++) {
                const uint32_t *s_line = src->bits + (sy + r) * src->stride + sx;
                uint32_t *d_line = dest->bits + (dy + r) * dest->stride + dx;
                pixman_composite_over_8888_8888_sse2(d_line, s_line, w);
            }
        }
    }
}
