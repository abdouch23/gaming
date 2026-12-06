/*
 * ZarqaaOS — Intel Gen7 (Ivy Bridge) register definitions.
 *
 * Faithful adaptation of Linux `i915_reg_defs.h` + `include/drm/intel/reg_bits.h`
 * (both MIT) for the ZarqaaOS port. Register *offsets* and *masks* below are the
 * verbatim values from `third_party/linux-i915/upstream/intel_gt_regs.h`, pinned
 * at commit 8e5ca834ee396006ec90fb3b9e404bdb5e3357d7.
 */
#ifndef ZARQAA_INTEL_GEN7_REGS_H
#define ZARQAA_INTEL_GEN7_REGS_H

#include "zarqaa/types.h"

/* ── i915 register abstraction (i915_reg_defs.h) ───────────────────── */
typedef struct { uint32_t reg; } i915_reg_t;
typedef struct { uint32_t reg; } i915_mcr_reg_t;

#define _MMIO(r)          ((const i915_reg_t){ .reg = (r) })
#define MCR_REG(offset)   ((const i915_mcr_reg_t){ .reg = (offset) })
#define INVALID_MMIO_REG  _MMIO(0)

#define i915_mmio_reg_offset(r) \
    _Generic((r), i915_reg_t: (r).reg, i915_mcr_reg_t: (r).reg)
#define i915_mmio_reg_equal(a, b)  (i915_mmio_reg_offset(a) == i915_mmio_reg_offset(b))
#define i915_mmio_reg_valid(r)     (!i915_mmio_reg_equal(r, INVALID_MMIO_REG))

/* ── Bitfield helpers (reg_bits.h) ──────────────────────────────────── */
#define REG_GENMASK(high, low)  ((((uint32_t)~0u) << (low)) & (((uint32_t)~0u) >> (31 - (high))))
#define REG_BIT(n)              (1u << (n))

#define REG_FIELD_GET(mask, val) \
    ((uint32_t)(((val) & (mask)) >> __builtin_ctzl(mask)))
#define REG_FIELD_PREP(mask, val) \
    ((uint32_t)(((typeof(mask))(val) << __builtin_ctzl(mask)) & (mask)))

/* Masked write (bits 31:16 = mask, 15:0 = value), as used by
 * wa_masked_en/dis/field_set. */
#define REG_MASKED_FIELD(mask, value)  (((mask) << 16) | ((value) & 0xffff))
#define REG_MASKED_FIELD_ENABLE(a)     REG_MASKED_FIELD((a), (a))
#define REG_MASKED_FIELD_DISABLE(a)    REG_MASKED_FIELD((a), 0)

/* ── Gen7 GT register offsets (intel_gt_regs.h) ─────────────────────── */
#define CACHE_MODE_0_GEN7             _MMIO(0x7000)   /* IVB+ */
#define GEN7_GT_MODE                  _MMIO(0x7008)
#define GEN7_COMMON_SLICE_CHICKEN1    _MMIO(0x7010)
#define GEN7_L3CNTLREG1               _MMIO(0xb01c)
#define GEN7_L3_CHICKEN_MODE_REGISTER _MMIO(0xb030)
#define GEN7_L3SQCREG4                _MMIO(0xb034)
#define GEN7_L3SQCREG1                _MMIO(0xb010)

/* ── Haswell (Gen7.5) GT registers / force wake ──────────────────────── */
#define HSW_FORCEWAKE_MT              _MMIO(0xa188)
#define HSW_FORCEWAKE_ACK             _MMIO(0x130044)
#define HSW_GT_THREAD_STATUS          _MMIO(0x13805c)
#define HSW_SCRATCH1                  _MMIO(0xb038)
#define HSW_ROW_CHICKEN3              _MMIO(0xe49c)
#define HSW_FORCEWAKE_KERNEL          0x00000001u
#define HSW_GT_THREAD_CORE_MASK       0x00000007u
#define HSW_SCRATCH1_L3_DATA_ATOMICS_DISABLE  (1u << 27)
#define HSW_ROW_CHICKEN3_L3_GLOBAL_ATOMICS_DISABLE (1u << 6)

/* ── Gen7 GT register bit masks (intel_gt_regs.h) ───────────────────── */
#define RC_OP_FLUSH_ENABLE                          (1u << 0)
#define GEN7_CSC1_RHWO_OPT_DISABLE_IN_RCC           (1u << 10)
#define GEN7_SBE_SS_CACHE_DISPATCH_PORT_SHARING_DISABLE (1u << 4)
#define L3SQ_URB_READ_CAM_MATCH_DISABLE             (1u << 27)

/* L3 magic values applied on Ivy Bridge (ivb_gt_workarounds_init). */
#define GEN7_WA_FOR_GEN7_L3_CONTROL  0x3C47FF8Cu
#define GEN7_WA_L3_CHICKEN_MODE      0x20000000u

#endif /* ZARQAA_INTEL_GEN7_REGS_H */
