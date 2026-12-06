/*
 * ZarqaaOS — Intel Gen7 (Ivy Bridge) GT workaround application.
 *
 * Faithful port of the Ivy Bridge entries from Linux
 * `intel_workarounds.c` (`ivb_gt_workarounds_init`, pinned 8e5ca834ee39).
 * These are *GT-level* workarounds applied once at init. Context workarounds
 * (`gen7_ctx_workarounds_init`) belong to the ring/context bring-up, not here.
 *
 * NOTE: this header is a scaffold and is not yet compiled into the kernel. The
 * MMIO read/write hooks below must be wired to the GMA/GEN7 MMIO BAR before the
 * apply function is called.
 */
#ifndef ZARQAA_INTEL_GEN7_WA_H
#define ZARQAA_INTEL_GEN7_WA_H

#include "intel_gen7_regs.h"

/* MMIO accessors provided by the driver (mapped BAR + fence). */
uint32_t intel_gen7_mmio_read32(uint32_t offset);
void     intel_gen7_mmio_write32(uint32_t offset, uint32_t value);

static inline void wa_write(i915_reg_t r, uint32_t v)
    { intel_gen7_mmio_write32(r.reg, v); }

static inline void wa_write_clr(i915_reg_t r, uint32_t clr)
    { intel_gen7_mmio_write32(r.reg, intel_gen7_mmio_read32(r.reg) & ~clr); }

static inline void wa_masked_en(i915_reg_t r, uint32_t mask)
    { intel_gen7_mmio_write32(r.reg, REG_MASKED_FIELD_ENABLE(mask)); }

static inline void wa_masked_dis(i915_reg_t r, uint32_t mask)
    { intel_gen7_mmio_write32(r.reg, REG_MASKED_FIELD_DISABLE(mask)); }

static inline void wa_masked_field_set(i915_reg_t r, uint32_t mask, uint32_t val)
    { intel_gen7_mmio_write32(r.reg, REG_MASKED_FIELD(mask, val)); }

/*
 * Ivy Bridge GT workarounds (ivb_gt_workarounds_init). Register offsets and
 * masks are the verbatim values from intel_gt_regs.h.
 */
static inline void intel_gen7_ivb_gt_workarounds(void)
{
    /* WaDisableRHWOOptimizationForRenderHang:ivb */
    wa_masked_dis(GEN7_COMMON_SLICE_CHICKEN1, GEN7_CSC1_RHWO_OPT_DISABLE_IN_RCC);

    /* WaApplyL3ControlAndL3ChickenMode:ivb */
    wa_write(GEN7_L3CNTLREG1, GEN7_WA_FOR_GEN7_L3_CONTROL);
    wa_write(GEN7_L3_CHICKEN_MODE_REGISTER, GEN7_WA_L3_CHICKEN_MODE);

    /* WaForceL3Serialization:ivb */
    wa_write_clr(GEN7_L3SQCREG4, L3SQ_URB_READ_CAM_MATCH_DISABLE);
}

/*
 * Haswell GT workarounds (hsw_gt_workarounds_init). Applied only after the
 * Haswell force-wake ACK is set; these registers live in the GT power well.
 */
static inline void intel_gen7_hsw_gt_workarounds(void)
{
    /* L3 caching of data atomics doesn't work -- disable it. */
    wa_write(HSW_SCRATCH1, HSW_SCRATCH1_L3_DATA_ATOMICS_DISABLE);

    /* Disable L3 global atomics (BSpec; register existence was uncertain in
     * the pinned i915 source, but the masked write is the documented value). */
    wa_masked_en(HSW_ROW_CHICKEN3,
                 HSW_ROW_CHICKEN3_L3_GLOBAL_ATOMICS_DISABLE);
}

#endif /* ZARQAA_INTEL_GEN7_WA_H */
