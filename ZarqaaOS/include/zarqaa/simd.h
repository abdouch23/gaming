#pragma once
/*
 * Tiny SSE2 helpers for solid fills and opaque copies. The kernel is built
 * with -msse2; vector accesses are explicitly unaligned (aligned(1)) so they
 * work on framebuffer rows and window buffers with arbitrary alignment.
 */
#include "zarqaa/types.h"

typedef uint32_t zsr_v4u32 __attribute__((vector_size(16), aligned(1)));

static inline void zsr_memfill32(uint32_t *dst, int count, uint32_t value)
{
    int i = 0;
    if (count >= 4) {
        zsr_v4u32 v = { value, value, value, value };
        for (; i + 4 <= count; i += 4)
            *(zsr_v4u32 *)(dst + i) = v;
    }
    for (; i < count; ++i) dst[i] = value;
}

static inline void zsr_memcopy32(uint32_t *dst, const uint32_t *src, int count)
{
    int i = 0;
    if (count >= 4) {
        for (; i + 4 <= count; i += 4)
            *(zsr_v4u32 *)(dst + i) = *(const zsr_v4u32 *)(src + i);
    }
    for (; i < count; ++i) dst[i] = src[i];
}
