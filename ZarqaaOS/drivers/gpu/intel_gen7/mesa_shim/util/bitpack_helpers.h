/*
 * Minimal Mesa bitpack shim for the generated GFX7 packer.
 * Only the three helpers used by gen70_pack_min.h are provided.
 */
#ifndef ZARQAA_MESA_SHIM_BITPACK_HELPERS_H
#define ZARQAA_MESA_SHIM_BITPACK_HELPERS_H

#include <stdint.h>
#include <stdbool.h>

#define util_bitpack_validate_value(x) ((void)0)

static inline uint32_t util_bitpack_uint(uint32_t v, unsigned start, unsigned end)
{
    uint32_t mask;
    if (start == 0 && end == 31) mask = 0xFFFFFFFFu;
    else mask = ((1u << (end - start + 1u)) - 1u) << start;
    return (v << start) & mask;
}

static inline uint32_t util_bitpack_uint_nonzero(uint32_t v, unsigned start, unsigned end)
{
    return util_bitpack_uint(v, start, end);
}

static inline uint32_t util_bitpack_sint(int32_t v, unsigned start, unsigned end)
{
    return util_bitpack_uint((uint32_t)v, start, end);
}

static inline uint32_t util_bitpack_float(float v)
{
    union { float f; uint32_t u; } bits = { v };
    return bits.u;
}

static inline uint32_t util_bitpack_ufixed(float v, unsigned start,
                                           unsigned end, unsigned frac)
{
    (void)frac;
    return util_bitpack_uint((uint32_t)(v * (float)(1u << frac)), start, end);
}

static inline uint32_t util_bitpack_sfixed(float v, unsigned start,
                                           unsigned end, unsigned frac)
{
    (void)frac;
    return util_bitpack_uint((uint32_t)(int32_t)(v * (float)(1u << frac)),
                             start, end);
}

static inline uint32_t util_bitpack_ones(unsigned start, unsigned end)
{
    unsigned n = end - start + 1u;
    uint32_t v = n >= 32u ? 0xFFFFFFFFu : ((1u << n) - 1u);
    return util_bitpack_uint(v, start, end);
}

#endif
