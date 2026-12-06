/*
 * Minimal Mesa genX helper shim for the generated GFX7 packer (kernel side).
 * Addresses are plain GGTT offsets here, so combine == addr + delta.
 */
#ifndef ZARQAA_MESA_SHIM_GENX_HELPERS_H
#define ZARQAA_MESA_SHIM_GENX_HELPERS_H

#include <stdint.h>
#include <stddef.h>

typedef struct { int unused; } __gen_user_data;
typedef uint64_t __gen_address_type;

#ifndef ASSERTED
#define ASSERTED
#endif
#ifndef CONST
#define CONST const
#endif

#define __gen_validate_value(x) ((void)0)
#define __gen_combine_address(data, loc, addr, delta) \
    ((uint64_t)(uintptr_t)(addr) + (uint64_t)(delta))

/* Matches upstream Mesa genX_helpers.h: a field value is already in its final
 * dword position, so __gen_offset is an identity (upstream only asserts that
 * no bits outside the field are set). */
static inline uint64_t __gen_offset(uint64_t v, uint32_t start, uint32_t end)
{
    (void)start; (void)end;
    return v;
}

static inline uint64_t __gen_offset_nonzero(uint64_t v, uint32_t start, uint32_t end)
{
    return __gen_offset(v, start, end);
}

/* __gen_combine_address() is address + delta in this kernel port (no
 * relocations). The result is the full byte address; hardware address fields
 * keep the address bits in place, so do not shift it down. Truncate to the
 * field width only when the field does not reach bit 31. */
static inline uint64_t __gen_address(__gen_user_data *data, void *location,
                                     __gen_address_type address, uint32_t delta,
                                     uint32_t start, uint32_t end)
{
    (void)data; (void)location; (void)start;
    uint64_t v = (uint64_t)address + (uint64_t)delta;
    if (end >= 63u) return v;
    uint64_t mask = (1ull << (end + 1u)) - 1ull;
    return v & mask;
}

#endif
