/*
 * ZarqaaOS — Intel Gen7 (Ivy Bridge) RCS command emission.
 *
 * Port of the Gen7 RCS paths from the pinned Linux sources:
 *   - gen7_emit_flush_rcs / gen7_stall_cs / gen7_emit_breadcrumb_rcs
 *     (drivers/gpu/drm/i915/gt/gen6_engine_cs.c)
 *   - __gen6_emit_bb_start and MI_* / PIPE_CONTROL_* constants
 *     (drivers/gpu/drm/i915/gt/intel_gpu_commands.h)
 *
 * Dependency-free so it can be unit-tested on the host. The caller owns the
 * ring space; these helpers only write command dwords and return the count.
 */
#ifndef ZARQAA_INTEL_GEN7_RING_H
#define ZARQAA_INTEL_GEN7_RING_H

#include <stdint.h>

/* intel_gpu_commands.h */
#define GEN7_INSTR_MI_CLIENT      0x0u
#define GEN7_MI_INSTR(op, flags)  (((GEN7_INSTR_MI_CLIENT) << 29) | ((op) << 23) | (flags))
#define GEN7_MI_NOOP              0x00000000u
#define GEN7_MI_USER_INTERRUPT    GEN7_MI_INSTR(0x02, 0)
#define GEN7_MI_BATCH_BUFFER_START GEN7_MI_INSTR(0x31, 0)
#define GEN7_MI_BATCH_NON_SECURE_I965 (1u << 8)
#define GEN7_MI_BATCH_BUFFER_END  GEN7_MI_INSTR(0x0a, 0)
#define GEN7_MI_LOAD_REGISTER_IMM(n) ((0x22u << 23) | (2u * (n) - 1u))

#define GEN7_GFX_OP_PIPE_CONTROL(len) \
    ((0x3u << 29) | (0x3u << 27) | (0x2u << 24) | ((len) - 2u))

/* PIPE_CONTROL flags (DW1). */
#define GEN7_PIPE_CONTROL_CS_STALL                 (1u << 20)
#define GEN7_PIPE_CONTROL_STALL_AT_SCOREBOARD      (1u << 1)
#define GEN7_PIPE_CONTROL_DEPTH_CACHE_FLUSH        (1u << 0)
#define GEN7_PIPE_CONTROL_STATE_CACHE_INVALIDATE   (1u << 2)
#define GEN7_PIPE_CONTROL_CONST_CACHE_INVALIDATE   (1u << 3)
#define GEN7_PIPE_CONTROL_VF_CACHE_INVALIDATE      (1u << 4)
#define GEN7_PIPE_CONTROL_DC_FLUSH_ENABLE          (1u << 5)
#define GEN7_PIPE_CONTROL_FLUSH_ENABLE             (1u << 7)
#define GEN7_PIPE_CONTROL_TEXTURE_CACHE_INVALIDATE (1u << 10)
#define GEN7_PIPE_CONTROL_INSTRUCTION_CACHE_INVALIDATE (1u << 11)
#define GEN7_PIPE_CONTROL_RENDER_TARGET_CACHE_FLUSH (1u << 12)
#define GEN7_PIPE_CONTROL_QW_WRITE                 (1u << 14)
#define GEN7_PIPE_CONTROL_MEDIA_STATE_CLEAR        (1u << 16)
#define GEN7_PIPE_CONTROL_TLB_INVALIDATE           (1u << 18)
#define GEN7_PIPE_CONTROL_GLOBAL_GTT_IVB           (1u << 24)

/* EMIT_FLUSH / EMIT_INVALIDATE from intel_engine.h. */
#define GEN7_EMIT_FLUSH       0x1u
#define GEN7_EMIT_INVALIDATE  0x2u

/* gen7_stall_cs: 4 dwords. */
static inline int gen7_emit_stall_cs(uint32_t *cs)
{
    cs[0] = GEN7_GFX_OP_PIPE_CONTROL(4);
    cs[1] = GEN7_PIPE_CONTROL_CS_STALL | GEN7_PIPE_CONTROL_STALL_AT_SCOREBOARD;
    cs[2] = 0;
    cs[3] = 0;
    return 4;
}

/*
 * gen7_emit_flush_rcs: optional preceding stall (required before a state-cache
 * invalidate), then one PIPE_CONTROL. `scratch_gtt` is a GPU address of a
 * writable scratch dword; the post-sync write targets it.
 */
static inline int gen7_emit_flush_rcs(uint32_t *cs, uint32_t mode,
                                      uint32_t scratch_gtt)
{
    int n = 0;
    uint32_t flags = GEN7_PIPE_CONTROL_CS_STALL |
                     GEN7_PIPE_CONTROL_QW_WRITE |
                     GEN7_PIPE_CONTROL_GLOBAL_GTT_IVB;

    if (mode & GEN7_EMIT_FLUSH) {
        flags |= GEN7_PIPE_CONTROL_RENDER_TARGET_CACHE_FLUSH |
                 GEN7_PIPE_CONTROL_DEPTH_CACHE_FLUSH |
                 GEN7_PIPE_CONTROL_DC_FLUSH_ENABLE |
                 GEN7_PIPE_CONTROL_FLUSH_ENABLE;
    }
    if (mode & GEN7_EMIT_INVALIDATE) {
        flags |= GEN7_PIPE_CONTROL_TLB_INVALIDATE |
                 GEN7_PIPE_CONTROL_INSTRUCTION_CACHE_INVALIDATE |
                 GEN7_PIPE_CONTROL_TEXTURE_CACHE_INVALIDATE |
                 GEN7_PIPE_CONTROL_VF_CACHE_INVALIDATE |
                 GEN7_PIPE_CONTROL_CONST_CACHE_INVALIDATE |
                 GEN7_PIPE_CONTROL_STATE_CACHE_INVALIDATE |
                 GEN7_PIPE_CONTROL_MEDIA_STATE_CLEAR;
        n += gen7_emit_stall_cs(cs + n);
    }

    cs[n + 0] = GEN7_GFX_OP_PIPE_CONTROL(4);
    cs[n + 1] = flags;
    cs[n + 2] = scratch_gtt;
    cs[n + 3] = 0;
    return n + 4;
}

/* __gen6_emit_bb_start: MI_BATCH_BUFFER_START + GGTT address. */
static inline int gen7_emit_bb_start(uint32_t *cs, uint32_t batch_gtt)
{
    cs[0] = GEN7_MI_BATCH_BUFFER_START | GEN7_MI_BATCH_NON_SECURE_I965;
    cs[1] = batch_gtt;
    return 2;
}

/* gen7_emit_breadcrumb_rcs: PIPE_CONTROL seqno write + user interrupt. */
static inline int gen7_emit_breadcrumb_rcs(uint32_t *cs, uint32_t seqno_gtt,
                                           uint32_t seqno)
{
    cs[0] = GEN7_GFX_OP_PIPE_CONTROL(4);
    cs[1] = GEN7_PIPE_CONTROL_RENDER_TARGET_CACHE_FLUSH |
            GEN7_PIPE_CONTROL_DEPTH_CACHE_FLUSH |
            GEN7_PIPE_CONTROL_DC_FLUSH_ENABLE |
            GEN7_PIPE_CONTROL_FLUSH_ENABLE |
            GEN7_PIPE_CONTROL_QW_WRITE |
            GEN7_PIPE_CONTROL_GLOBAL_GTT_IVB |
            GEN7_PIPE_CONTROL_CS_STALL;
    cs[2] = seqno_gtt;
    cs[3] = seqno;
    cs[4] = GEN7_MI_USER_INTERRUPT;
    cs[5] = GEN7_MI_NOOP;
    return 6;
}

#endif /* ZARQAA_INTEL_GEN7_RING_H */
