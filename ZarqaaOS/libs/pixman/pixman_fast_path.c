/*
 * SPDX-License-Identifier: MIT
 *
 * Pixman Scalar Fast Paths (Fallback Implementation)
 */

#include "pixman.h"
#include "pixman_shim.h"

static inline uint32_t over_pixel(uint32_t s, uint32_t d) {
    uint32_t sa = (s >> 24) & 0xFF;
    if (sa == 255) return s;
    if (sa == 0) return d;

    uint32_t inv_sa = 255 - sa;
    uint32_t sr = (s >> 16) & 0xFF;
    uint32_t sg = (s >> 8) & 0xFF;
    uint32_t sb = s & 0xFF;

    uint32_t da = (d >> 24) & 0xFF;
    uint32_t dr = (d >> 16) & 0xFF;
    uint32_t dg = (d >> 8) & 0xFF;
    uint32_t db = d & 0xFF;

    uint32_t out_r = sr + ((dr * inv_sa + 127) / 255);
    uint32_t out_g = sg + ((dg * inv_sa + 127) / 255);
    uint32_t out_b = sb + ((db * inv_sa + 127) / 255);
    uint32_t out_a = sa + ((da * inv_sa + 127) / 255);

    if (out_r > 255) out_r = 255;
    if (out_g > 255) out_g = 255;
    if (out_b > 255) out_b = 255;
    if (out_a > 255) out_a = 255;

    return (out_a << 24) | (out_r << 16) | (out_g << 8) | out_b;
}

void pixman_composite_src_8888_8888_scalar(uint32_t *dst, const uint32_t *src, int count) {
    memcpy(dst, src, count * sizeof(uint32_t));
}

void pixman_composite_over_8888_8888_scalar(uint32_t *dst, const uint32_t *src, int count) {
    for (int i = 0; i < count; i++) {
        dst[i] = over_pixel(src[i], dst[i]);
    }
}

void pixman_composite_over_n_8888_scalar(uint32_t *dst, uint32_t solid, int count) {
    uint32_t sa = (solid >> 24) & 0xFF;
    if (sa == 0) return;
    if (sa == 255) {
        for (int i = 0; i < count; i++) dst[i] = solid;
        return;
    }
    for (int i = 0; i < count; i++) {
        dst[i] = over_pixel(solid, dst[i]);
    }
}

void pixman_fill_scalar(uint32_t *dst, int count, uint32_t val) {
    for (int i = 0; i < count; i++) {
        dst[i] = val;
    }
}
