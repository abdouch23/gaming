/* Host unit test for the Gen7 RCS command emitters.
 *
 *   clang -std=gnu11 -I drivers/gpu/intel_gen7 \
 *         tools/test_intel_gen7_ring.c -o build/test_gen7_ring
 *   ./build/test_gen7_ring
 */
#include <stdio.h>
#include "intel_gen7_ring.h"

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
    uint32_t cs[32];

    int n = gen7_emit_stall_cs(cs);
    check("stall.len", (unsigned)n, 4);
    check("stall.op", cs[0], 0x7A000002u);
    check("stall.flags", cs[1], 0x00100002u);

    n = gen7_emit_flush_rcs(cs, GEN7_EMIT_FLUSH | GEN7_EMIT_INVALIDATE, 0x20000000u);
    check("flush.inval.len", (unsigned)n, 8);
    check("flush.inval.stall", cs[0], 0x7A000002u);
    check("flush.inval.stallflags", cs[1], 0x00100002u);
    check("flush.inval.op", cs[4], 0x7A000002u);
    check("flush.inval.flags", cs[5], 0x01155CBDu);
    check("flush.inval.addr", cs[6], 0x20000000u);
    check("flush.inval.data", cs[7], 0u);

    n = gen7_emit_flush_rcs(cs, GEN7_EMIT_FLUSH, 0x20000000u);
    check("flush.len", (unsigned)n, 4);
    check("flush.flags", cs[1], 0x011050A1u);

    n = gen7_emit_bb_start(cs, 0x12345000u);
    check("bb.len", (unsigned)n, 2);
    check("bb.op", cs[0], 0x18800100u);
    check("bb.addr", cs[1], 0x12345000u);

    n = gen7_emit_breadcrumb_rcs(cs, 0x20000000u, 7u);
    check("bc.len", (unsigned)n, 6);
    check("bc.op", cs[0], 0x7A000002u);
    check("bc.flags", cs[1], 0x011050A1u);
    check("bc.addr", cs[2], 0x20000000u);
    check("bc.seqno", cs[3], 7u);
    check("bc.irq", cs[4], 0x01000000u);
    check("bc.noop", cs[5], 0u);

    if (failures) {
        printf("Gen7 ring: %d FAILED\n", failures);
        return 1;
    }
    printf("Gen7 ring: PASS\n");
    return 0;
}
