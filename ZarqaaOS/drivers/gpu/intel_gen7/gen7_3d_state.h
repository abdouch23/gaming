#ifndef ZARQAA_GEN7_3D_STATE_H
#define ZARQAA_GEN7_3D_STATE_H

#include <stdint.h>

/* Build a 3D state batch: PIPELINE_SELECT(3D), STATE_BASE_ADDRESS,
 * 3DSTATE_VS, 3DSTATE_PS, binding-table pointer and drawing rectangle.
 * No primitive is submitted; this validates the shader/binding state path.
 * Returns the number of dwords written. */
uint32_t gen7_build_3d_state(uint32_t *cs, uint32_t vs_gtt, uint32_t ps_gtt,
                             uint32_t state_gtt);

/* Staged builder: 0=SBA, 1=+VS, 2=+PS/binding, 3=+drawing rectangle. */
uint32_t gen7_build_3d_state_stage(uint32_t *cs, uint32_t vs_gtt,
                                   uint32_t ps_gtt, uint32_t state_gtt,
                                   unsigned stage);

/* Fill the 4 KiB GPU state page with everything the triangle pipeline needs:
 * the render-target SURFACE_STATE, PS binding table, blend/CC/SF-clip state,
 * a sampler slot and the default 3-vertex buffer. Clears the whole page. */
void gen7_fill_3d_state(uint32_t *state, uint32_t target_gtt,
                        uint32_t target_pitch, uint32_t target_w,
                        uint32_t target_h, int hsw);

/* Build the complete Gen7 3D batch (all pipeline state + vertex buffer +
 * 3DPRIMITIVE TRILIST). References `state_gtt` (the page filled above) and
 * `ps_gtt` (the white PS kernel). Returns the number of dwords written. */
uint32_t gen7_build_3d_triangle(uint32_t *cs, uint32_t state_gtt,
                                uint32_t ps_gtt, uint32_t target_w,
                                uint32_t target_h, int hsw);

/* Rewrite the triangle vertex buffer inside `state` for animation frame
 * `frame`: the three vertices rotate around (128,128) at radius 80. Uses a
 * fixed-point sine table (no FPU in the kernel). Steps are 3.75 degrees, so a
 * full turn takes 96 frames. */
void gen7_spin_vertices(uint32_t *state, uint32_t frame);

#endif /* ZARQAA_GEN7_3D_STATE_H */
