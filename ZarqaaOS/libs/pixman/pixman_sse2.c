/*
 * SPDX-License-Identifier: MIT
 *
 * Pixman SSE2 Accelerated Compositing Engine
 *
 * Optimized SIMD blending processing 4 pixels (16 bytes) per instruction.
 */

#include "pixman.h"
#include <emmintrin.h>

extern void pixman_composite_src_8888_8888_scalar(uint32_t *dst, const uint32_t *src, int count);
extern void pixman_composite_over_8888_8888_scalar(uint32_t *dst, const uint32_t *src, int count);
extern void pixman_composite_over_n_8888_scalar(uint32_t *dst, uint32_t solid, int count);
extern void pixman_fill_scalar(uint32_t *dst, int count, uint32_t val);

bool pixman_has_sse2(void) {
    // In x86_64 ABI, SSE2 is mandatory and always present on every CPU
    return true;
}

void pixman_composite_src_8888_8888_sse2(uint32_t *dst, const uint32_t *src, int count) {
    int i = 0;
    // Process 4 pixels (16 bytes) at a time
    for (; i <= count - 4; i += 4) {
        __m128i v = _mm_loadu_si128((const __m128i *)(src + i));
        _mm_storeu_si128((__m128i *)(dst + i), v);
    }
    // Tail
    if (i < count) {
        pixman_composite_src_8888_8888_scalar(dst + i, src + i, count - i);
    }
}

void pixman_fill_sse2(uint32_t *dst, int count, uint32_t val) {
    int i = 0;
    __m128i v_val = _mm_set1_epi32((int)val);
    for (; i <= count - 4; i += 4) {
        _mm_storeu_si128((__m128i *)(dst + i), v_val);
    }
    // Tail
    if (i < count) {
        pixman_fill_scalar(dst + i, count - i, val);
    }
}

/*
 * SSE2 Blending Core: blends 4 pixels with destination.
 * dest = src + dest * (255 - src.alpha) / 255
 */
static inline __m128i blend_4_pixels(__m128i v_src, __m128i v_dst, __m128i v_zero, __m128i v_255, __m128i v_128) {
    // Unpack 8-bit components into 16-bit lanes
    __m128i s_lo = _mm_unpacklo_epi8(v_src, v_zero);
    __m128i s_hi = _mm_unpackhi_epi8(v_src, v_zero);
    __m128i d_lo = _mm_unpacklo_epi8(v_dst, v_zero);
    __m128i d_hi = _mm_unpackhi_epi8(v_dst, v_zero);

    // Extract alpha for each pixel across 4 color channels
    // Word 3 in each 4-word pixel is Alpha
    __m128i a_lo = _mm_shufflehi_epi16(_mm_shufflelo_epi16(s_lo, 0xFF), 0xFF);
    __m128i a_hi = _mm_shufflehi_epi16(_mm_shufflelo_epi16(s_hi, 0xFF), 0xFF);

    __m128i inv_a_lo = _mm_sub_epi16(v_255, a_lo);
    __m128i inv_a_hi = _mm_sub_epi16(v_255, a_hi);

    // d = (d * (255 - sa) + 128) >> 8
    __m128i d_scaled_lo = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(d_lo, inv_a_lo), v_128), 8);
    __m128i d_scaled_hi = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(d_hi, inv_a_hi), v_128), 8);

    // Add source
    __m128i res_lo = _mm_adds_epu16(s_lo, d_scaled_lo);
    __m128i res_hi = _mm_adds_epu16(s_hi, d_scaled_hi);

    // Pack 16-bit lanes back to 8-bit with unsigned saturation
    return _mm_packus_epi16(res_lo, res_hi);
}

void pixman_composite_over_8888_8888_sse2(uint32_t *dst, const uint32_t *src, int count) {
    int i = 0;
    __m128i v_zero = _mm_setzero_si128();
    __m128i v_255  = _mm_set1_epi16(255);
    __m128i v_128  = _mm_set1_epi16(128);

    for (; i <= count - 4; i += 4) {
        __m128i v_src = _mm_loadu_si128((const __m128i *)(src + i));
        __m128i v_dst = _mm_loadu_si128((const __m128i *)(dst + i));
        __m128i v_res = blend_4_pixels(v_src, v_dst, v_zero, v_255, v_128);
        _mm_storeu_si128((__m128i *)(dst + i), v_res);
    }

    if (i < count) {
        pixman_composite_over_8888_8888_scalar(dst + i, src + i, count - i);
    }
}

void pixman_composite_over_n_8888_sse2(uint32_t *dst, uint32_t solid, int count) {
    uint32_t sa = (solid >> 24) & 0xFF;
    if (sa == 0) return;
    if (sa == 255) {
        pixman_fill_sse2(dst, count, solid);
        return;
    }

    int i = 0;
    __m128i v_src  = _mm_set1_epi32((int)solid);
    __m128i v_zero = _mm_setzero_si128();
    __m128i v_255  = _mm_set1_epi16(255);
    __m128i v_128  = _mm_set1_epi16(128);

    for (; i <= count - 4; i += 4) {
        __m128i v_dst = _mm_loadu_si128((const __m128i *)(dst + i));
        __m128i v_res = blend_4_pixels(v_src, v_dst, v_zero, v_255, v_128);
        _mm_storeu_si128((__m128i *)(dst + i), v_res);
    }

    if (i < count) {
        pixman_composite_over_n_8888_scalar(dst + i, solid, count - i);
    }
}
