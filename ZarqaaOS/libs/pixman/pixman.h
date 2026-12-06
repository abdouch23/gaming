/*
 * SPDX-License-Identifier: MIT
 *
 * Pixman 2D Graphics Library - Freestanding Port for ZarqaaOS
 * Copyright 1987, 1998  The Open Group
 * Copyright 1987, 1998  Digital Equipment Corporation
 * Copyright 1999, 2004, 2008  Keith Packard
 * Copyright 2004, 2005, 2007, 2008  Red Hat, Inc.
 * Copyright 2008  Sun Microsystems, Inc.
 */

#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ── Pixman Pixel Formats ── */
typedef enum {
    PIXMAN_a8r8g8b8 = 0x20028888,
    PIXMAN_x8r8g8b8 = 0x20020888,
    PIXMAN_a8b8g8r8 = 0x20038888,
    PIXMAN_x8b8g8r8 = 0x20030888,
    PIXMAN_b8g8r8a8 = 0x20048888,
    PIXMAN_b8g8r8x8 = 0x20040888,
    PIXMAN_r5g6b5   = 0x10020565,
    PIXMAN_a8       = 0x08048000,
    PIXMAN_null     = 0
} pixman_format_code_t;

/* ── Compositing Operators ── */
typedef enum {
    PIXMAN_OP_CLEAR         = 0,
    PIXMAN_OP_SRC           = 1,
    PIXMAN_OP_DST           = 2,
    PIXMAN_OP_OVER          = 3,
    PIXMAN_OP_OVER_REVERSE  = 4,
    PIXMAN_OP_IN            = 5,
    PIXMAN_OP_IN_REVERSE    = 6,
    PIXMAN_OP_OUT           = 7,
    PIXMAN_OP_OUT_REVERSE   = 8,
    PIXMAN_OP_ATOP          = 9,
    PIXMAN_OP_ATOP_REVERSE  = 10,
    PIXMAN_OP_XOR           = 11,
    PIXMAN_OP_ADD           = 12,
    PIXMAN_OP_SATURATE      = 13
} pixman_op_t;

/* ── Types ── */
typedef int32_t pixman_fixed_t;

typedef struct {
    uint16_t red;
    uint16_t green;
    uint16_t blue;
    uint16_t alpha;
} pixman_color_t;

typedef struct {
    int32_t x1, y1, x2, y2;
} pixman_box32_t;

typedef struct {
    int32_t x, y;
    uint32_t width, height;
} pixman_rectangle32_t;

typedef struct pixman_image pixman_image_t;

struct pixman_image {
    int type; // 0 = bits, 1 = solid
    uint32_t *bits;
    int width;
    int height;
    int stride; // stride in uint32_t words (pitch / 4)
    pixman_format_code_t format;
    uint32_t solid_color;
    int ref_count;
    pixman_box32_t clip;
    bool has_clip;
};

/* ── Image Lifecycle ── */
pixman_image_t *pixman_image_create_bits(pixman_format_code_t format,
                                         int width,
                                         int height,
                                         uint32_t *bits,
                                         int rowstride_bytes);

pixman_image_t *pixman_image_create_solid_fill(const pixman_color_t *color);
pixman_image_t *pixman_image_create_solid_argb(uint32_t argb);

pixman_image_t *pixman_image_ref(pixman_image_t *image);
bool            pixman_image_unref(pixman_image_t *image);

void pixman_image_set_clip_rect(pixman_image_t *image, int x, int y, int width, int height);
void pixman_image_clear_clip(pixman_image_t *image);

/* ── Core Compositing Operations ── */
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
                            uint16_t        height);

/* High-speed rectangular blit & fill shortcuts */
bool pixman_blt(uint32_t *src_bits,
                uint32_t *dst_bits,
                int       src_stride_words,
                int       dst_stride_words,
                int       src_x,
                int       src_y,
                int       dest_x,
                int       dest_y,
                int       width,
                int       height);

bool pixman_fill(uint32_t *bits,
                 int       stride_words,
                 int       x,
                 int       y,
                 int       width,
                 int       height,
                 uint32_t  color);

/* ── Direct Scanline SIMD Fast Paths ── */
void pixman_composite_src_8888_8888_sse2(uint32_t *dst, const uint32_t *src, int count);
void pixman_composite_over_8888_8888_sse2(uint32_t *dst, const uint32_t *src, int count);
void pixman_composite_over_n_8888_sse2(uint32_t *dst, uint32_t solid, int count);
void pixman_fill_sse2(uint32_t *dst, int count, uint32_t val);

/* ── SSE2 Fast-Path Check ── */
bool pixman_has_sse2(void);

#ifdef __cplusplus
}
#endif
