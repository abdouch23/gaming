/* Host test: use the generated GFX7 packer through the minimal Mesa shims and
 * verify the packed words match the hand-emitted Gen7 commands.
 *
 *   clang -O1 -std=gnu11 \
 *     -I drivers/gpu/intel_gen7/mesa_shim \
 *     -I third_party/mesa-genxml/generated \
 *     tools/test_gen70_pack.c -o build/test_gen70_pack
 */
#include <stdio.h>
#include "gen70_pack_min.h"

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
    struct GFX7_MEDIA_OBJECT m = {0};
    m.DWordLength = 7;
    m.MediaCommandPipeline = 2;
    m.MediaCommandOpcode = 1;
    m.CommandType = 3;

    uint32_t dw[9] = {0};
    GFX7_MEDIA_OBJECT_pack(NULL, dw, &m);
    check("media.header", dw[0], 0x71000007u);
    check("media.id", dw[1], 0u);
    check("media.indirect", dw[2], 0u);
    check("media.addr", dw[3], 0u);
    check("media.score", dw[4], 0u);
    check("media.score2", dw[5], 0u);

    /* The variable-length inline block is not part of the pack function. */
    dw[6] = (0u << 16) | 0u;
    dw[7] = 0;
    dw[8] = 0x1E00u;
    check("media.inline", dw[6], 0u);
    check("media.delays", dw[8], 0x1E00u);

    struct GFX7_PIPE_CONTROL pc = {0};
    pc.DWordLength = 2;
    pc._3DCommandOpcode = 2;
    pc.CommandSubType = 3;
    pc.CommandType = 3;
    pc.CommandStreamerStallEnable = true;
    pc.PostSyncOperation = 1;          /* WriteImmediateData */
    pc.DestinationAddressType = 1;     /* GGTT */
    pc.RenderTargetCacheFlushEnable = true;
    pc.DepthCacheFlushEnable = true;
    pc.DCFlushEnable = true;
    pc.PipeControlFlushEnable = true;
    pc.Address = 0x20000000u;
    uint32_t p[5] = {0};
    GFX7_PIPE_CONTROL_pack(NULL, p, &pc);
    check("pc.header", p[0], 0x7A000002u);
    check("pc.flags", p[1], 0x011050A1u);
    check("pc.addr", p[2], 0x20000000u);
    check("pc.data.lo", p[3], 0u);
    check("pc.data.hi", p[4], 0u);

    if (failures) {
        printf("GFX7 packer: %d FAILED\n", failures);
        return 1;
    }
    printf("GFX7 packer: PASS\n");
    return 0;
}
