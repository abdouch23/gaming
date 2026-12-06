#ifndef ZARQAA_INTEL_GEN7_H
#define ZARQAA_INTEL_GEN7_H

#include "zarqaa/types.h"

/* Native Ivy Bridge (Gen7) render-engine bring-up.
 *
 * Opt-in for now: compile with -DZARQAA_INTEL_GEN7=1 to call it from
 * intel_gma_init() after the proven 2D BLT path is up. It only runs on
 * 8086:0162 / 8086:0166; every other device is left untouched. */
bool intel_gen7_init(void);
bool intel_gen7_is_active(void);

/* GGTT offset of the RCS ring, or 0 when inactive. */
uint32_t intel_gen7_ring_gtt(void);

/* Submit one batch (GGTT address): flush/invalidate, BB start, seqno write
 * and user interrupt. The batch must end with MI_BATCH_BUFFER_END. No fence
 * wait yet. Returns false when the ring is not active. */
bool intel_gen7_submit_batch(uint32_t batch_gtt);
uint32_t intel_gen7_last_seqno(void);

/* Poll the seqno written by the breadcrumb PIPE_CONTROL. timeout_ms=0 means
 * no wait. Returns false on timeout. */
bool intel_gen7_wait_seqno(uint32_t seqno, uint32_t timeout_ms);
bool intel_gen7_submit_batch_sync(uint32_t batch_gtt, uint32_t timeout_ms);

/* Build and submit the Gen7 residual render-context clear batch (gt=1 or 2).
 * Explicit on purpose: run it only after the RCS ring is known-good. */
bool intel_gen7_renderclear(unsigned int gt, uint32_t timeout_ms);

/* Hardware bring-up diagnostics: logs PCI ID/MMIO, initialises the RCS ring,
 * reads back CTL/HEAD/TAIL, and optionally runs the clear batch. */
bool intel_gen7_selftest(bool run_clear);

/* Read-only Haswell probe: force wake + RCS CTL read, no ring writes. */
bool intel_gen7_probe(void);
bool intel_gen7_selftest_probe(void);

/* Full RCS init (if needed) plus one real MI_BATCH_BUFFER_END submission and
 * seqno fence. This exercises GPU command execution, not 3D state. */
bool intel_gen7_test_batch(void);
bool intel_gen7_selftest_batch(void);

/* First 3D-pipeline slice: PIPELINE_SELECT(3D) + batch end + seqno fence. */
bool intel_gen7_test_3d_select(void);
bool intel_gen7_selftest_3d_select(void);

/* Stage B: 3D select + clipped drawing rectangle (no render target/shaders). */
bool intel_gen7_test_3d_rect(void);
bool intel_gen7_selftest_3d_rect(void);

/* Render-target foundation: 256x256 BGRA surface + SURFACE_STATE + 3D rect. */
bool intel_gen7_test_3d_target(void);
bool intel_gen7_selftest_3d_target(void);

/* Upload the assembled VS/PS into GGTT and submit a pipeline-select batch. */
bool intel_gen7_test_3d_shaders(void);
bool intel_gen7_selftest_3d_shaders(void);

/* 3D state batch: STATE_BASE_ADDRESS + 3DSTATE_VS/PS + binding pointer. */
bool intel_gen7_test_3d_state(void);
bool intel_gen7_selftest_3d_state(void);
bool intel_gen7_test_3d_state_stage(unsigned stage, bool submit);
bool intel_gen7_selftest_3d_state_stage(unsigned stage, bool submit);

/* Full 3D triangle: complete Gen7 pipeline state (pass-through VS + white PS),
 * one 3DPRIMITIVE TRILIST, then read back the 256x256 target and log how many
 * white pixels the GPU produced. `present` also blits the target to the
 * desktop at (0,0). Manual only: never called from boot. */
bool intel_gen7_test_3d_triangle(bool present);
bool intel_gen7_selftest_3d_triangle(bool present);

/* Rotating triangle demo: 96 presented frames (one full turn) driven by the
 * fixed-point sine table in gen7_3d_state.c. Manual only. */
bool intel_gen7_test_3d_spin(void);
bool intel_gen7_selftest_3d_spin(void);

#endif /* ZARQAA_INTEL_GEN7_H */
