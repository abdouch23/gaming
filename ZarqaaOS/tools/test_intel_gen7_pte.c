/* Host-side unit test for the Gen7 GGTT PTE encoding.
 *
 * Build/run (host clang):
 *   clang -std=gnu11 -I drivers/gpu/intel_gen7 \
 *         tools/test_intel_gen7_pte.c -o build/test_gen7_pte
 *   ./build/test_gen7_pte
 */
#include <stdio.h>
#include "intel_gen7_pte.h"

static int failures;

static void check(const char *name, unsigned got, unsigned want)
{
    if (got == want) {
        printf("PASS %s = 0x%08x\n", name, got);
    } else {
        printf("FAIL %s: got 0x%08x want 0x%08x\n", name, got, want);
        failures++;
    }
}

int main(void)
{
    /* ivb_pte_encode: GEN6_PTE_VALID | cache bits (bits 2:1). */
    check("none",  gen7_pte_encode(0x10000000u, GEN7_CACHE_NONE),     0x10000003u);
    check("llc",   gen7_pte_encode(0x10000000u, GEN7_CACHE_LLC),      0x10000005u);
    check("l3llc", gen7_pte_encode(0x10000000u, GEN7_CACHE_L3_LLC),   0x10000007u);

    /* Low 12 address bits are flags, never address. */
    check("aligned", gen7_pte_encode(0x12345fffu, GEN7_CACHE_NONE),   0x12345003u);

    /* gen6_pte_decode is the inverse for low-4G pages. */
    check("decode", gen7_pte_decode(gen7_pte_encode(0x10000000u, GEN7_CACHE_LLC)),
          0x10000000u);
    check("present", (unsigned)gen7_pte_is_present(
          gen7_pte_encode(0x10000000u, GEN7_CACHE_NONE)), 1u);
    check("not present", (unsigned)gen7_pte_is_present(0), 0u);

    /* 36-bit address extension: bits 35:32 move into PTE bits 11:8. */
    check("addr36", gen7_pte_encode(0x100000000ull, GEN7_CACHE_NONE), 0x00000013u);
    check("decode36", (unsigned)(gen7_pte_decode(0x13u) >> 32), 1u);

    /* Haswell Gen7.5: uncached is valid-only; cached adds WB/LLC age-3. */
    check("hsw.none", hsw_pte_encode(0x10000000u, 0), 0x10000001u);
    check("hsw.cached", hsw_pte_encode(0x10000000u, 1), 0x10000005u);
    check("hsw.addr36", hsw_pte_encode(0x100000000ull, 0), 0x00000011u);

    if (failures) {
        printf("Gen7 PTE: %d FAILED\n", failures);
        return 1;
    }
    printf("Gen7 PTE: PASS\n");
    return 0;
}
