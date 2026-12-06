/* Host-side dumper for the Gen7 3D state batch. Compiled freestanding to wasm
 * and read from Node, so no GPU or PE execution is involved. */
#include <stdint.h>
#include "gen7_3d_state.h"

static uint32_t batch[512];

int build(void)
{
    return (int)gen7_build_3d_state(batch, 0x7800000u, 0x7C00000u, 0x7400000u);
}

uint32_t *buffer(void)
{
    return batch;
}
