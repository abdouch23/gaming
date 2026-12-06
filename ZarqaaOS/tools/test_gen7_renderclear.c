/* Host unit test for the Gen7 render-clear batch layout.
 *
 *   clang -O1 -std=gnu11 -I drivers/gpu/intel_gen7 \
 *         tools/test_gen7_renderclear.c -o build/test_gen7_clear
 *   ./build/test_gen7_clear
 */
#include <stdio.h>
#include "gen7_renderclear.h"
#include "intel_gen7_ring.h"

static uint32_t batch[GEN7_CLEAR_BATCH_DWORDS];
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

static int contains(uint32_t n, uint32_t value)
{
    for (uint32_t i = 0; i < n; ++i)
        if (batch[i] == value) return 1;
    return 0;
}

int main(void)
{
    uint32_t n = gen7_build_renderclear_batch(batch, 0x10000000u, 2);

    check("gt2.len", n, 1244u);
    check("first.flush", batch[0], 0x7A000002u);
    check("lri", contains(n, 0x11000003u), 1u);
    check("pipeline.media", contains(n, 0x69040001u), 1u);
    check("state.base", contains(n, 0x61010008u), 1u);
    check("batch.end", batch[n - 1], 0x05000000u);
    check("kernel.first", batch[0x3000u / 4u], 0x00000001u);
    check("surface.state", batch[0x3340u / 4u], 0x23000100u);
    check("idesc.kernel", batch[0x3380u / 4u], 0x00003000u);
    check("idesc.binding", batch[0x3380u / 4u + 3u], 0x00000361u);

    n = gen7_build_renderclear_batch(batch, 0x10000000u, 1);
    check("gt1.len", n, 416u);

    if (failures) {
        printf("Gen7 renderclear: %d FAILED\n", failures);
        return 1;
    }
    printf("Gen7 renderclear: PASS\n");
    return 0;
}
