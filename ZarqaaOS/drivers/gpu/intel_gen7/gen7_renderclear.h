/*
 * ZarqaaOS — Intel Gen7 (Ivy Bridge) residual render-context clear.
 *
 * Port of `gen7_setup_clear_gpr_bb` / `emit_batch` from the pinned Linux
 * `drivers/gpu/drm/i915/gt/gen7_renderclear.c` (MIT). The batch is built in a
 * caller-provided, GGTT-mapped buffer; it is NOT submitted automatically.
 */
#ifndef ZARQAA_GEN7_RENDERCLEAR_H
#define ZARQAA_GEN7_RENDERCLEAR_H

#include <stdint.h>

/* bv.size for Ivy Bridge GT2: state_start + 4K + surface. */
#define GEN7_CLEAR_BATCH_BYTES (81920u)
#define GEN7_CLEAR_BATCH_DWORDS (GEN7_CLEAR_BATCH_BYTES / 4u)

/* Build the batch at `batch` (must be GEN7_CLEAR_BATCH_DWORDS uint32_t),
 * targeted at GGTT address `batch_gtt`. `gt` is 1 or 2. Returns the number of
 * command dwords written, or 0 on invalid input/overflow. */
uint32_t gen7_build_renderclear_batch(uint32_t *batch, uint32_t batch_gtt,
                                      unsigned int gt);

#endif /* ZARQAA_GEN7_RENDERCLEAR_H */
