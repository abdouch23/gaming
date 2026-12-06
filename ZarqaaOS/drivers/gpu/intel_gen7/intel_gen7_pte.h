/*
 * ZarqaaOS — Intel Gen7 (Ivy Bridge) GGTT PTE encoding.
 *
 * Port of `ivb_pte_encode` / `gen6_pte_decode` from the pinned Linux
 * `drivers/gpu/drm/i915/gt/intel_ggtt.c` (MIT), with the masks from
 * `intel_gtt.h` (MIT). Kept dependency-free so it can be unit-tested on the
 * host without kernel headers.
 */
#ifndef ZARQAA_INTEL_GEN7_PTE_H
#define ZARQAA_INTEL_GEN7_PTE_H

#include <stdint.h>

#define GEN7_GTT_PAGE_SHIFT  12
#define GEN7_GTT_PAGE_SIZE   (1u << GEN7_GTT_PAGE_SHIFT)
#define GEN7_GTT_PAGE_MASK   (~((uint64_t)GEN7_GTT_PAGE_SIZE - 1u))

/* intel_gtt.h: Gen6/Gen7 32-bit PTE flags. */
#define GEN6_PTE_VALID         (1u << 0)
#define GEN6_PTE_UNCACHED      (1u << 1)
#define GEN6_PTE_CACHE_LLC     (2u << 1)
#define GEN7_PTE_CACHE_L3_LLC  (3u << 1)

/* intel_gtt.h: place physical-address bits 35:32 into PTE bits 11:8. */
static inline uint32_t gen7_gtt_addr_encode(uint64_t addr)
{
    return (uint32_t)(addr | ((addr >> 28) & 0xff0ull));
}

typedef enum {
    GEN7_CACHE_NONE = 0,
    GEN7_CACHE_LLC,
    GEN7_CACHE_L3_LLC,
} gen7_cache_t;

/* ivb_pte_encode(): page-aligned address + cache level + valid. */
static inline uint32_t gen7_pte_encode(uint64_t addr, gen7_cache_t cache)
{
    uint32_t pte = gen7_gtt_addr_encode(addr & (uint64_t)GEN7_GTT_PAGE_MASK) |
                   GEN6_PTE_VALID;

    switch (cache) {
    case GEN7_CACHE_L3_LLC:
        pte |= GEN7_PTE_CACHE_L3_LLC;
        break;
    case GEN7_CACHE_LLC:
        pte |= GEN6_PTE_CACHE_LLC;
        break;
    case GEN7_CACHE_NONE:
    default:
        pte |= GEN6_PTE_UNCACHED;
        break;
    }
    return pte;
}

/* gen6_pte_decode(): inverse for the 32-bit Gen6/Gen7 PTE format. */
static inline uint64_t gen7_pte_decode(uint32_t pte)
{
    return ((uint64_t)(pte & 0xff0u) << 28) | (uint64_t)(pte & ~0xfffu);
}

static inline int gen7_pte_is_present(uint32_t pte)
{
    return (pte & GEN6_PTE_VALID) != 0;
}

/* Haswell (Gen7.5) PTE: address bits 34:32 go to PTE bits 10:8; cached uses
 * WB/LLC age-3 (0x4), uncached uses only the valid bit. */
#define HSW_WB_LLC_AGE3  0x4u

static inline uint32_t hsw_gtt_addr_encode(uint64_t addr)
{
    return (uint32_t)(addr | ((addr >> 28) & 0x7f0ull));
}

static inline uint32_t hsw_pte_encode(uint64_t addr, int cached)
{
    uint32_t pte = hsw_gtt_addr_encode(addr & (uint64_t)GEN7_GTT_PAGE_MASK) |
                   GEN6_PTE_VALID;
    if (cached) pte |= HSW_WB_LLC_AGE3;
    return pte;
}

#endif /* ZARQAA_INTEL_GEN7_PTE_H */
